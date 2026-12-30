/* Runs MECP's freetext/tests.json, then tests the vectors don't reach.
 * Compiles as gnu99 and as gnu++11, at every MECP_CONVENTIONS level, with
 * and without the encoder. */
#include "mecp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Widest fields first, so the struct has no padding. */
typedef struct {
  const char *title;
  const char *input;
  size_t input_length;
  size_t code_count;
  const char *codes;         /* space-joined */
  size_t raw_code_count;     /* codes in the input, before any cut */
  size_t raw_freetext_bytes; /* freetext in the input, before any cut */
  const char *tail;
  const char *codes_only_tail; /* the tail at MECP_CODES_ONLY */
  const char *app_designator;
  const char *language;
  const char *callsign;
  const char *reference;
  const char *canonical; /* NULL: the case has none */
  mecp_severity_t severity;
  int32_t lat_e6;
  int32_t lon_e6;
  int hour;
  int minute;
  int32_t pax;
  int32_t duration;
  bool valid;
  bool has_gps;
  bool has_timestamp;
  bool transmittable; /* canonical is at most 200 bytes, without U+FEFF */
} vector_t;

#include "vectors.h"

/* strcpy() bounded by the array's size, which sizeof can only see here. */
#define COPY_INTO(array, offset, text)                                       \
  (void)snprintf((array) + (offset), sizeof(array) - (offset), "%s", (text))

/* C++ rejects {0} for a struct whose first member is an enum; C99 rejects {}. */
#ifdef __cplusplus
#define ZERO_INITIALIZER \
  {                      \
  }
#else
#define ZERO_INITIALIZER { 0 }
#endif

#define DECODES(level) (MECP_CONVENTIONS >= (level))

static int failures = 0;

static void fail(const char *title, const char *what) {
  printf("FAIL %s: %s\n", title, what);
  failures++;
}

#define CHECK(condition, title, what)        \
  do {                                       \
    if (!(condition)) fail((title), (what)); \
  } while (0)

static bool codes_match(const mecp_message_t *message, const char *joined) {
  for (size_t index = 0; index < message->code_count; index++, joined += 4)
    if (strncmp(message->codes[index], joined, 3) != 0) return false;
  return true;
}

static bool is_prefix(const char *prefix, const char *text) {
  return strncmp(prefix, text, strlen(prefix)) == 0;
}

/* The last convention, in decode order, that the case decodes. */
static int last_convention(const vector_t *vector) {
  if (vector->duration) return MECP_ALL_CONVENTIONS;
  if (vector->pax) return MECP_THROUGH_PAX;
  if (vector->reference[0]) return MECP_THROUGH_REFERENCE;
  if (vector->callsign[0]) return MECP_THROUGH_CALLSIGN;
  if (vector->language[0]) return MECP_THROUGH_LANGUAGE;
  if (vector->has_timestamp) return MECP_THROUGH_TIMESTAMP;
  if (vector->has_gps) return MECP_THROUGH_GPS;
  if (vector->app_designator[0]) return MECP_THROUGH_APP_DESIGNATOR;
  return MECP_CODES_ONLY;
}

/* The tail this build decodes, or NULL when the vectors don't give it: a
 * convention past MECP_CONVENTIONS stays in the tail, where earlier ones
 * have claimed what they decode. */
static const char *expected_tail(const vector_t *vector) {
  if (last_convention(vector) <= MECP_CONVENTIONS) return vector->tail;
  if (MECP_CONVENTIONS == MECP_CODES_ONLY) return vector->codes_only_tail;
  return NULL;
}

static void check_decode(const vector_t *vector) {
  mecp_message_t message = ZERO_INITIALIZER;
  bool decoded = mecp_decode(vector->input, vector->input_length, &message);
  bool truncated =
      vector->raw_code_count > MECP_CODE_CAPACITY || vector->raw_freetext_bytes > MECP_FREETEXT_CAPACITY;
  size_t stored_codes = vector->code_count < MECP_CODE_CAPACITY ? vector->code_count : MECP_CODE_CAPACITY;
  const char *tail = expected_tail(vector);

  CHECK(mecp_is_message(vector->input, vector->input_length) == vector->valid, vector->title, "is_message");
  if (!vector->valid) {
    CHECK(!decoded, vector->title, "decoded an invalid message");
    return;
  }
  if (!decoded) {
    fail(vector->title, "not decoded");
    return;
  }
  CHECK(message.severity == vector->severity, vector->title, "severity");
  CHECK(message.code_count == stored_codes && codes_match(&message, vector->codes), vector->title, "codes");
  CHECK(message.truncated == truncated, vector->title, "truncated");
  CHECK(!tail || (truncated ? is_prefix(mecp_tail(&message), tail) : strcmp(mecp_tail(&message), tail) == 0),
        vector->title, "tail");
#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
  CHECK(strcmp(mecp_app_designator(&message), vector->app_designator) == 0, vector->title, "app designator");
#endif
#if DECODES(MECP_THROUGH_GPS)
  CHECK(message.has_gps == vector->has_gps &&
            (!vector->has_gps || (message.lat_e6 == vector->lat_e6 && message.lon_e6 == vector->lon_e6)),
        vector->title, "gps");
#endif
#if DECODES(MECP_THROUGH_TIMESTAMP)
  CHECK(message.has_timestamp == vector->has_timestamp &&
            (!vector->has_timestamp || (message.hour == vector->hour && message.minute == vector->minute)),
        vector->title, "timestamp");
#endif
#if DECODES(MECP_THROUGH_LANGUAGE)
  CHECK(strcmp(mecp_language(&message), vector->language) == 0, vector->title, "language");
#endif
#if DECODES(MECP_THROUGH_CALLSIGN)
  CHECK(strcmp(mecp_callsign(&message), vector->callsign) == 0, vector->title, "callsign");
#endif
#if DECODES(MECP_THROUGH_REFERENCE)
  CHECK(strcmp(mecp_reference(&message), vector->reference) == 0, vector->title, "reference");
#endif
#if DECODES(MECP_THROUGH_PAX)
  CHECK(message.pax == vector->pax, vector->title, "pax");
#endif
#if DECODES(MECP_ALL_CONVENTIONS)
  CHECK(message.duration == vector->duration, vector->title, "duration");
#endif
}

static mecp_message_t decoded(const char *text) {
  mecp_message_t message = ZERO_INITIALIZER;
  CHECK(mecp_decode(text, strlen(text), &message), text, "not decoded");
  return message;
}

#if MECP_ENCODER
static int compare_codes(const void *left, const void *right) {
  return memcmp(left, right, 4);
}

/* The codes of `message`, in canonical order. */
static void sorted_codes(const mecp_message_t *message, char codes[MECP_CODE_CAPACITY][4]) {
  memcpy(codes, message->codes, sizeof message->codes);
  qsort(codes, message->code_count, sizeof codes[0], compare_codes);
}

/* Every field this build has, the tail, and the codes in any order. */
static bool same_message(const mecp_message_t *left, const mecp_message_t *right) {
  char left_codes[MECP_CODE_CAPACITY][4] = { { 0 } };
  char right_codes[MECP_CODE_CAPACITY][4] = { { 0 } };
  bool same = false;
  sorted_codes(left, left_codes);
  sorted_codes(right, right_codes);
  same = left->severity == right->severity && left->code_count == right->code_count &&
         memcmp(left_codes, right_codes, sizeof left_codes) == 0 &&
         strcmp(mecp_tail(left), mecp_tail(right)) == 0;
#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
  same = same && strcmp(mecp_app_designator(left), mecp_app_designator(right)) == 0;
#endif
#if DECODES(MECP_THROUGH_GPS)
  same = same && left->has_gps == right->has_gps && left->lat_e6 == right->lat_e6 &&
         left->lon_e6 == right->lon_e6;
#endif
#if DECODES(MECP_THROUGH_TIMESTAMP)
  same = same && left->has_timestamp == right->has_timestamp && left->hour == right->hour &&
         left->minute == right->minute;
#endif
#if DECODES(MECP_THROUGH_LANGUAGE)
  same = same && strcmp(mecp_language(left), mecp_language(right)) == 0;
#endif
#if DECODES(MECP_THROUGH_CALLSIGN)
  same = same && strcmp(mecp_callsign(left), mecp_callsign(right)) == 0;
#endif
#if DECODES(MECP_THROUGH_REFERENCE)
  same = same && strcmp(mecp_reference(left), mecp_reference(right)) == 0;
#endif
#if DECODES(MECP_THROUGH_PAX)
  same = same && left->pax == right->pax;
#endif
#if DECODES(MECP_ALL_CONVENTIONS)
  same = same && left->duration == right->duration;
#endif
  return same;
}

static void check_encoded(const vector_t *vector, const mecp_message_t *message, const char *what) {
  char buffer[MECP_MAX_BYTES + 1] = { 0 };
  mecp_encode_result_t result = mecp_encode(message, buffer, sizeof buffer);
  if (vector->transmittable)
    CHECK(result == MECP_ENCODED && strcmp(buffer, vector->canonical) == 0, vector->title, what);
  else
    CHECK(result != MECP_ENCODED && buffer[0] == '\0', vector->title, what);
}

/* The encoder's input: the case's message and expected conventions. */
static bool encoder_input(const vector_t *vector, mecp_message_t *message) {
  const char *code = vector->codes;
  bool fits = true;
  if (vector->code_count > MECP_CODE_CAPACITY) return false;
  memset(message, 0, sizeof *message);
  message->severity = vector->severity;
  for (message->code_count = 0; message->code_count < vector->code_count; message->code_count++, code += 4)
    memcpy(message->codes[message->code_count], code, 3);
#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
  fits = fits && mecp_set_app_designator(message, vector->app_designator);
#endif
#if DECODES(MECP_THROUGH_GPS)
  message->has_gps = vector->has_gps;
  message->lat_e6 = vector->lat_e6;
  message->lon_e6 = vector->lon_e6;
#endif
#if DECODES(MECP_THROUGH_TIMESTAMP)
  message->has_timestamp = vector->has_timestamp;
  message->hour = vector->hour;
  message->minute = vector->minute;
#endif
#if DECODES(MECP_THROUGH_LANGUAGE)
  fits = fits && mecp_set_language(message, vector->language);
#endif
#if DECODES(MECP_THROUGH_CALLSIGN)
  fits = fits && mecp_set_callsign(message, vector->callsign);
#endif
#if DECODES(MECP_THROUGH_REFERENCE)
  fits = fits && mecp_set_reference(message, vector->reference);
#endif
#if DECODES(MECP_THROUGH_PAX)
  message->pax = vector->pax;
#endif
#if DECODES(MECP_ALL_CONVENTIONS)
  message->duration = vector->duration;
#endif
  return fits && mecp_set_tail(message, vector->tail);
}

/* With a convention past this build's level, the canonical form differs, so
 * the encoded message must decode back to the same message instead. */
static void check_round_trip(const vector_t *vector, const mecp_message_t *message) {
  char buffer[MECP_MAX_BYTES + 1] = { 0 };
  mecp_message_t again = ZERO_INITIALIZER;
  if (mecp_encode(message, buffer, sizeof buffer) != MECP_ENCODED) return;
  CHECK(mecp_decode(buffer, strlen(buffer), &again) && same_message(message, &again), vector->title,
        "round trip");
}

static void check_encode(const vector_t *vector) {
  mecp_message_t message = ZERO_INITIALIZER;
  if (!vector->canonical) return;
  if (last_convention(vector) > MECP_CONVENTIONS) {
    if (mecp_decode(vector->input, vector->input_length, &message) && !message.truncated)
      check_round_trip(vector, &message);
    return;
  }
  if (encoder_input(vector, &message)) check_encoded(vector, &message, "encode");
  if (mecp_decode(vector->input, vector->input_length, &message))
    check_encoded(vector, &message, "re-encode");
}

static mecp_message_t message_with(mecp_severity_t severity, const char *code) {
  mecp_message_t message = ZERO_INITIALIZER;
  message.severity = severity;
  message.code_count = 1;
  memcpy(message.codes[0], code, 3);
  return message;
}

static void check_encode_result(const char *title, const mecp_message_t *message,
                                mecp_encode_result_t expected, const char *expected_text) {
  char buffer[MECP_MAX_BYTES + 1] = { 0 };
  mecp_encode_result_t result = mecp_encode(message, buffer, sizeof buffer);
  CHECK(result == expected, title, "result");
  CHECK(strcmp(buffer, expected_text) == 0, title, "message");
}

static void test_buffer_sizes(void) {
  mecp_message_t message = message_with(MECP_ROUTINE, "T05");
  char buffer[400] = { 0 };
  char tail[200] = { 0 };

  CHECK(mecp_encode(&message, buffer, 11) == MECP_ENCODED && strcmp(buffer, "MECP/3/T05") == 0,
        "buffer: room for the message and its NUL", "result");
  CHECK(mecp_encode(&message, buffer, 10) == MECP_TOO_LONG && buffer[0] == '\0',
        "buffer: no room for the NUL", "result");
  CHECK(mecp_encode(&message, buffer, 0) == MECP_TOO_LONG, "buffer: size 0", "result");

  memset(tail, 'x', 189);
  mecp_set_tail(&message, tail);
  CHECK(mecp_encode(&message, buffer, sizeof buffer) == MECP_ENCODED && strlen(buffer) == 200,
        "buffer: a larger buffer still stops at 200 bytes", "200 bytes");
  tail[189] = 'x';
  mecp_set_tail(&message, tail);
  CHECK(mecp_encode(&message, buffer, sizeof buffer) == MECP_TOO_LONG && buffer[0] == '\0',
        "buffer: a larger buffer still stops at 200 bytes", "201 bytes");
}

static void test_refusals(void) {
  mecp_message_t message = ZERO_INITIALIZER;
#ifndef __cplusplus /* in C++, severity 4 is outside the enum's range */
  message =
      message_with((mecp_severity_t)4, "T05"); /* NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange) */
  check_encode_result("refuse: severity 4", &message, MECP_INVALID_FIELD, "");
#endif
  message = message_with(MECP_ROUTINE, "t05");
  check_encode_result("refuse: lowercase code", &message, MECP_INVALID_FIELD, "");
  message = message_with(MECP_ROUTINE, "T05");
  message.code_count = 0;
  check_encode_result("refuse: no codes", &message, MECP_INVALID_FIELD, "");
#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
  message = message_with(MECP_ROUTINE, "T05");
  mecp_set_app_designator(&message, "rem");
  check_encode_result("refuse: an app designator without a U code", &message, MECP_INVALID_FIELD, "");
#endif
#if DECODES(MECP_THROUGH_GPS)
  message = message_with(MECP_ROUTINE, "T05");
  message.has_gps = true;
  message.lat_e6 = 95000000;
  check_encode_result("refuse: a latitude out of range", &message, MECP_INVALID_FIELD, "");
#endif
#if DECODES(MECP_THROUGH_TIMESTAMP)
  message = message_with(MECP_ROUTINE, "T05");
  message.has_timestamp = true;
  message.hour = 24;
  check_encode_result("refuse: hour 24", &message, MECP_INVALID_FIELD, "");
#endif
#if DECODES(MECP_THROUGH_LANGUAGE)
  message = message_with(MECP_ROUTINE, "T05");
  mecp_set_language(&message, "EN");
  check_encode_result("refuse: a language outside its encoding pattern", &message, MECP_INVALID_FIELD, "");
#endif
#if DECODES(MECP_THROUGH_CALLSIGN)
  message = message_with(MECP_ROUTINE, "T05");
  mecp_set_callsign(&message, "ABCDEFGHIJKLM");
  check_encode_result("refuse: a callsign over 12 characters", &message, MECP_INVALID_FIELD, "");
#endif
#if DECODES(MECP_ALL_CONVENTIONS)
  message = message_with(MECP_ROUTINE, "T05");
  message.duration = 45;
  check_encode_result("refuse: a duration without R03", &message, MECP_INVALID_FIELD, "");
#endif
  message = message_with(MECP_ROUTINE, "T05");
  mecp_set_tail(&message, "a\nb");
  check_encode_result("refuse: a line break", &message, MECP_FORBIDDEN_CHARACTER, "");
  message = message_with(MECP_ROUTINE, "T05");
  mecp_set_tail(&message, "a\357\273\277b");
  check_encode_result("refuse: U+FEFF", &message, MECP_FORBIDDEN_CHARACTER, "");
  message = message_with(MECP_ROUTINE, "T05");
  mecp_set_tail(&message, "a\302\240b");
  check_encode_result("refuse: a no-break space", &message, MECP_FORBIDDEN_CHARACTER, "");
  message = message_with(MECP_ROUTINE, "T05");
  memset(message.text + 1, 'x', sizeof message.text - 1);
  message.tail_offset = 1;
  check_encode_result("refuse: a string offset with no NUL after it", &message, MECP_INVALID_FIELD, "");
  message = message_with(MECP_ROUTINE, "T05");
  message.text[0] = 'x';
  check_encode_result("refuse: text[0] that isn't the empty string", &message, MECP_INVALID_FIELD, "");
}

static void test_encode(void) {
  mecp_message_t message = message_with(MECP_URGENT, "S01");
  mecp_set_tail(&message, "bring  5pax");
#if DECODES(MECP_THROUGH_PAX)
  check_encode_result("encode: a convention in the tail", &message, MECP_ENCODED, "MECP/1/S01 5pax bring");
#else
  check_encode_result("encode: a later convention stays in the tail", &message, MECP_ENCODED,
                      "MECP/1/S01 bring 5pax");
#endif
#if DECODES(MECP_ALL_CONVENTIONS)
  message = message_with(MECP_SAFETY, "R03");
  message.duration = 2 * 1440;
  check_encode_result("encode: whole days", &message, MECP_ENCODED, "MECP/2/R03 2d");
  message.duration = 90;
  check_encode_result("encode: hours and minutes", &message, MECP_ENCODED, "MECP/2/R03 1h30min");
#endif
#if DECODES(MECP_THROUGH_GPS)
  message = message_with(MECP_MAYDAY, "P05");
  message.has_gps = true;
  message.lat_e6 = -500000;
  message.lon_e6 = 0;
  check_encode_result("encode: a negative coordinate under 1", &message, MECP_ENCODED, "MECP/0/P05 -0.5,0.0");
#endif
}

static void test_setters(void) {
  mecp_message_t message = message_with(MECP_ROUTINE, "T05");
  char tail[MECP_TEXT_SIZE + 1] = { 0 };
  CHECK(mecp_set_tail(&message, "help") && strcmp(mecp_tail(&message), "help") == 0, "setters: tail", "tail");
#if DECODES(MECP_THROUGH_REFERENCE)
  CHECK(mecp_set_language(&message, "en") && mecp_set_reference(&message, "hut"), "setters: two more",
        "result");
  CHECK(mecp_set_language(&message, "de-at"), "setters: replace a field", "result");
  CHECK(strcmp(mecp_language(&message), "de-at") == 0 && strcmp(mecp_reference(&message), "hut") == 0 &&
            strcmp(mecp_tail(&message), "help") == 0,
        "setters: replacing one field keeps the others", "fields");
  CHECK(mecp_set_language(&message, "") && mecp_language(&message)[0] == '\0' && message.text_used == 9,
        "setters: clearing a field frees its bytes", "text_used");
#endif
  memset(tail, 'x', MECP_TEXT_SIZE);
  CHECK(!mecp_set_tail(&message, tail) && strcmp(mecp_tail(&message), "help") == 0,
        "setters: one that doesn't fit leaves the field unchanged", "tail");
  tail[MECP_FREETEXT_CAPACITY] = '\0';
  CHECK(mecp_set_tail(&message, tail) && strlen(mecp_tail(&message)) == MECP_FREETEXT_CAPACITY,
        "setters: a full tail fits", "tail");
}

/* The message is assembled in the caller's buffer before it is put in
 * canonical form, so it must fit as given. */
static void test_draft_must_fit(void) {
  mecp_message_t message = message_with(MECP_ROUTINE, "T05");
  char tail[200] = { 0 };
  memset(tail, ' ', 195);
  tail[0] = 'a';
  tail[195] = 'b';
  mecp_set_tail(&message, tail);
  check_encode_result("encode: collapsing whitespace would make it fit", &message, MECP_TOO_LONG, "");
  mecp_set_tail(&message, "a   b");
  check_encode_result("encode: whitespace collapsed", &message, MECP_ENCODED, "MECP/3/T05 a b");
}
#endif

static void test_gps_range(void) {
#if DECODES(MECP_THROUGH_GPS)
  CHECK(decoded("MECP/0/M01 90.000,-180.0").has_gps, "gps range: the limits", "has_gps");
  CHECK(!decoded("MECP/0/M01 90.00000000000000000001,0.0").has_gps,
        "gps range: just above 90 in digits that round to 90.0 as a double", "has_gps");
  CHECK(!decoded("MECP/0/M01 0.0,-180.00000000000000000001").has_gps,
        "gps range: just below -180 in digits that round to -180.0 as a double", "has_gps");
  CHECK(decoded("MECP/0/M01 00089.9,-0000179.99").has_gps, "gps range: leading zeros", "has_gps");
#endif
}

static void test_clamping(void) {
#if DECODES(MECP_THROUGH_PAX)
  CHECK(decoded("MECP/1/S01 99999999999999999999pax").pax == 2147483647, "clamp: pax", "pax");
  CHECK(decoded("MECP/1/S01 2147483646pax").pax == 2147483646, "clamp: just under the bound", "pax");
#endif
#if DECODES(MECP_ALL_CONVENTIONS)
  CHECK(decoded("MECP/2/R03 99999999999999999999min").duration == 2147483647, "clamp: minutes", "duration");
  CHECK(decoded("MECP/2/R03 2147483647h").duration == 2147483647, "clamp: hours", "duration");
#endif
}

static void test_truncation(void) {
  char text[600] = "MECP/1/S01";
  mecp_message_t message = ZERO_INITIALIZER;

  for (int added = 0; added < MECP_CODE_CAPACITY + 2; added++)
    COPY_INTO(text, strlen(text), " M01");
  COPY_INTO(text, strlen(text), " R03 45min");
  message = decoded(text);
  CHECK(message.code_count == MECP_CODE_CAPACITY && message.truncated, "truncate: codes", "codes");
#if DECODES(MECP_ALL_CONVENTIONS)
  CHECK(message.duration == 45, "truncate: a code past the capacity still scopes", "duration");
#endif
#if MECP_ENCODER
  {
    char buffer[MECP_MAX_BYTES + 1] = { 0 };
    CHECK(mecp_encode(&message, buffer, sizeof buffer) == MECP_TOO_LONG, "truncate: encode", "result");
  }
#endif

  /* 200 stored bytes end in "4pax", but the input goes on. */
  COPY_INTO(text, 0, "MECP/1/S01 ");
  memset(text + 11, 'y', 195);
  COPY_INTO(text, 206, " 4paxy");
  message = decoded(text);
#if DECODES(MECP_THROUGH_PAX)
  CHECK(message.truncated && message.pax == 0, "truncate: the cut is not the end of the text", "pax");
#endif
  CHECK(strlen(mecp_tail(&message)) == 200, "truncate: the cut is not the end of the text", "tail");

  /* A two-byte character across the cut is left out whole. */
  memset(text + 11, 'y', 199);
  COPY_INTO(text, 210, "\303\251");
  message = decoded(text);
  CHECK(message.truncated && strlen(mecp_tail(&message)) == 199, "truncate: at a character boundary", "tail");
}

static void test_invalid_utf8(void) {
  char text[300] = "MECP/3/T05 ";
  mecp_message_t message = decoded("MECP/3/T05 a\377b");

  CHECK(strcmp(mecp_tail(&message), "a\357\277\275b") == 0, "invalid UTF-8: read as U+FFFD", "tail");
  message = decoded("MECP/3/T05 a\300\200b");
  CHECK(strcmp(mecp_tail(&message), "a\357\277\275\357\277\275b") == 0, "invalid UTF-8: an overlong sequence",
        "tail");
#if MECP_ENCODER
  {
    char buffer[MECP_MAX_BYTES + 1] = { 0 };
    message = message_with(MECP_ROUTINE, "T05");
    mecp_set_tail(&message, "a\377");
    CHECK(mecp_encode(&message, buffer, sizeof buffer) == MECP_ENCODED &&
              strcmp(buffer, "MECP/3/T05 a\357\277\275") == 0,
          "invalid UTF-8: never sent", "message");
  }
#endif

  memset(text + 11, 'x', 199);
  COPY_INTO(text, 210, "\377");
  message = decoded(text);
  CHECK(message.truncated && strlen(mecp_tail(&message)) == 199, "invalid UTF-8: U+FFFD that doesn't fit",
        "tail");
}

static void test_helpers(void) {
  mecp_message_t message = decoded("MECP/0/B01 B02 B03");
  CHECK(mecp_is_beacon(&message) && mecp_is_beacon_ack(&message) && mecp_is_beacon_cancel(&message),
        "helpers", "beacon");
  CHECK(!mecp_is_drill(&message), "helpers", "not a drill");
  message = decoded("MECP/0/M01 D02");
  CHECK(mecp_is_drill(&message) && !mecp_is_beacon(&message), "helpers", "D02 is a drill");
  CHECK(mecp_is_message("MECP/0/M01\r\n", 12), "helpers", "is_message");
  CHECK(!mecp_is_message("SOS! help", 9), "helpers", "is_message on plain text");
  CHECK(strcmp(MECP_PROTOCOL_VERSION, "1.6.1") == 0, "helpers", "version");
}

int main(void) {
  size_t count = sizeof vectors / sizeof vectors[0];
  for (size_t index = 0; index < count; index++) {
    check_decode(&vectors[index]);
#if MECP_ENCODER
    check_encode(&vectors[index]);
#endif
  }
#if MECP_ENCODER
  test_buffer_sizes();
  test_refusals();
  test_encode();
  test_setters();
  test_draft_must_fit();
#endif
  test_gps_range();
  test_clamping();
  test_truncation();
  test_invalid_utf8();
  test_helpers();
  printf("conventions %d, encoder %d: %zu vectors and the tests they don't reach: %d failures\n",
         MECP_CONVENTIONS, MECP_ENCODER, count, failures);
  return failures != 0;
}
