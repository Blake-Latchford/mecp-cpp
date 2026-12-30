/* Runs MECP's freetext/tests.json, then tests the vectors don't reach.
 * Compiles at every MECP_CONVENTIONS level, with and without the encoder. */
#include "mecp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

using mecp::Message;
using mecp::Severity;

/* Widest fields first, so the struct has no padding. */
struct Vector {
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
  const char *canonical; /* nullptr: the case has none */
  int32_t lat_e6;
  int32_t lon_e6;
  int hour;
  int minute;
  int32_t pax;
  int32_t duration;
  Severity severity;
  bool valid;
  bool has_gps;
  bool has_timestamp;
  bool transmittable; /* canonical is at most 200 bytes, without U+FEFF */
};

#include "vectors.h"

#define DECODES(level) (MECP_CONVENTIONS >= (level))

namespace {

int failures = 0;

void check(bool condition, const char *title, const char *what) {
  if (condition) return;
  printf("FAIL %s: %s\n", title, what);
  failures++;
}

/* strcpy() bounded by the array's size. */
template <size_t size> void copy_into(char (&array)[size], size_t offset, const char *text) {
  (void)snprintf(array + offset, size - offset, "%s", text);
}

bool codes_match(const Message &message, const char *joined) {
  for (size_t index = 0; index < message.code_count(); index++, joined += 4)
    if (strncmp(message.code(index), joined, 3) != 0) return false;
  return true;
}

bool is_prefix(const char *prefix, const char *text) {
  return strncmp(prefix, text, strlen(prefix)) == 0;
}

/* The last convention, in decode order, that the case decodes. */
int last_convention(const Vector &vector) {
  if (vector.duration) return MECP_ALL_CONVENTIONS;
  if (vector.pax) return MECP_THROUGH_PAX;
  if (vector.reference[0]) return MECP_THROUGH_REFERENCE;
  if (vector.callsign[0]) return MECP_THROUGH_CALLSIGN;
  if (vector.language[0]) return MECP_THROUGH_LANGUAGE;
  if (vector.has_timestamp) return MECP_THROUGH_TIMESTAMP;
  if (vector.has_gps) return MECP_THROUGH_GPS;
  if (vector.app_designator[0]) return MECP_THROUGH_APP_DESIGNATOR;
  return MECP_CODES_ONLY;
}

/* The tail this build decodes, or nullptr when the vectors don't give it: a
 * convention past MECP_CONVENTIONS stays in the tail, where earlier ones
 * have claimed what they decode. */
const char *expected_tail(const Vector &vector) {
  if (last_convention(vector) <= MECP_CONVENTIONS) return vector.tail;
  if (MECP_CONVENTIONS == MECP_CODES_ONLY) return vector.codes_only_tail;
  return nullptr;
}

void check_decode(const Vector &vector) {
  Message message;
  bool decoded = mecp::decode(vector.input, vector.input_length, message);
  bool truncated =
      vector.raw_code_count > mecp::code_capacity || vector.raw_freetext_bytes > mecp::freetext_capacity;
  size_t stored_codes = vector.code_count < mecp::code_capacity ? vector.code_count : mecp::code_capacity;
  const char *tail = expected_tail(vector);

  check(mecp::is_message(vector.input, vector.input_length) == vector.valid, vector.title, "is_message");
  if (!vector.valid) {
    check(!decoded, vector.title, "decoded an invalid message");
    return;
  }
  if (!decoded) {
    check(false, vector.title, "not decoded");
    return;
  }
  check(message.severity() == vector.severity, vector.title, "severity");
  check(message.code_count() == stored_codes && codes_match(message, vector.codes), vector.title, "codes");
  check(message.truncated() == truncated, vector.title, "truncated");
  check(!tail || (truncated ? is_prefix(message.tail(), tail) : strcmp(message.tail(), tail) == 0),
        vector.title, "tail");
#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
  check(strcmp(message.app_designator(), vector.app_designator) == 0, vector.title, "app designator");
#endif
#if DECODES(MECP_THROUGH_GPS)
  check(message.has_gps() == vector.has_gps &&
            (!vector.has_gps || (message.lat_e6() == vector.lat_e6 && message.lon_e6() == vector.lon_e6)),
        vector.title, "gps");
#endif
#if DECODES(MECP_THROUGH_TIMESTAMP)
  check(message.has_timestamp() == vector.has_timestamp &&
            (!vector.has_timestamp || (message.hour() == vector.hour && message.minute() == vector.minute)),
        vector.title, "timestamp");
#endif
#if DECODES(MECP_THROUGH_LANGUAGE)
  check(strcmp(message.language(), vector.language) == 0, vector.title, "language");
#endif
#if DECODES(MECP_THROUGH_CALLSIGN)
  check(strcmp(message.callsign(), vector.callsign) == 0, vector.title, "callsign");
#endif
#if DECODES(MECP_THROUGH_REFERENCE)
  check(strcmp(message.reference(), vector.reference) == 0, vector.title, "reference");
#endif
#if DECODES(MECP_THROUGH_PAX)
  check(message.pax() == vector.pax, vector.title, "pax");
#endif
#if DECODES(MECP_ALL_CONVENTIONS)
  check(message.duration() == vector.duration, vector.title, "duration");
#endif
}

Message decoded(const char *text) {
  Message message;
  check(mecp::decode(text, strlen(text), message), text, "not decoded");
  return message;
}

#if MECP_ENCODER
using mecp::Builder;
using mecp::EncodeResult;

int compare_codes(const void *left, const void *right) {
  return memcmp(left, right, 4);
}

/* The codes of `message`, in canonical order. */
void sorted_codes(const Message &message, char (&codes)[mecp::code_capacity][4]) {
  for (size_t index = 0; index < message.code_count(); index++)
    memcpy(codes[index], message.code(index), 4);
  qsort(codes, message.code_count(), sizeof codes[0], compare_codes);
}

/* Every field this build has, the tail, and the codes in any order. */
bool same_message(const Message &left, const Message &right) {
  char left_codes[mecp::code_capacity][4] = {};
  char right_codes[mecp::code_capacity][4] = {};
  bool same = false;
  sorted_codes(left, left_codes);
  sorted_codes(right, right_codes);
  same = left.severity() == right.severity() && left.code_count() == right.code_count() &&
         memcmp(left_codes, right_codes, sizeof left_codes) == 0 && strcmp(left.tail(), right.tail()) == 0;
#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
  same = same && strcmp(left.app_designator(), right.app_designator()) == 0;
#endif
#if DECODES(MECP_THROUGH_GPS)
  same = same && left.has_gps() == right.has_gps() && left.lat_e6() == right.lat_e6() &&
         left.lon_e6() == right.lon_e6();
#endif
#if DECODES(MECP_THROUGH_TIMESTAMP)
  same = same && left.has_timestamp() == right.has_timestamp() && left.hour() == right.hour() &&
         left.minute() == right.minute();
#endif
#if DECODES(MECP_THROUGH_LANGUAGE)
  same = same && strcmp(left.language(), right.language()) == 0;
#endif
#if DECODES(MECP_THROUGH_CALLSIGN)
  same = same && strcmp(left.callsign(), right.callsign()) == 0;
#endif
#if DECODES(MECP_THROUGH_REFERENCE)
  same = same && strcmp(left.reference(), right.reference()) == 0;
#endif
#if DECODES(MECP_THROUGH_PAX)
  same = same && left.pax() == right.pax();
#endif
#if DECODES(MECP_ALL_CONVENTIONS)
  same = same && left.duration() == right.duration();
#endif
  return same;
}

void check_encoded(const Vector &vector, const Builder &builder, const char *what) {
  char buffer[mecp::max_bytes + 1] = {};
  EncodeResult result = mecp::encode(builder, buffer, sizeof buffer);
  if (vector.transmittable)
    check(result == EncodeResult::encoded && strcmp(buffer, vector.canonical) == 0, vector.title, what);
  else
    check(result != EncodeResult::encoded && buffer[0] == '\0', vector.title, what);
}

/* The encoder's input: the case's message and expected conventions. */
bool encoder_input(const Vector &vector, Builder &builder) {
  const char *code = vector.codes;
  bool fits = true;
  if (vector.code_count > mecp::code_capacity) return false;
  builder = Builder();
  builder.set_severity(vector.severity);
  for (size_t index = 0; index < vector.code_count; index++, code += 4) {
    char three[4] = {};
    memcpy(three, code, 3);
    builder.add_code(three);
  }
#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
  fits = fits && builder.set_app_designator(vector.app_designator);
#endif
#if DECODES(MECP_THROUGH_GPS)
  if (vector.has_gps) builder.set_gps(mecp::Latitude(vector.lat_e6), mecp::Longitude(vector.lon_e6));
#endif
#if DECODES(MECP_THROUGH_TIMESTAMP)
  if (vector.has_timestamp) builder.set_timestamp(mecp::Hour(vector.hour), mecp::Minute(vector.minute));
#endif
#if DECODES(MECP_THROUGH_LANGUAGE)
  fits = fits && builder.set_language(vector.language);
#endif
#if DECODES(MECP_THROUGH_CALLSIGN)
  fits = fits && builder.set_callsign(vector.callsign);
#endif
#if DECODES(MECP_THROUGH_REFERENCE)
  fits = fits && builder.set_reference(vector.reference);
#endif
#if DECODES(MECP_THROUGH_PAX)
  builder.set_pax(vector.pax);
#endif
#if DECODES(MECP_ALL_CONVENTIONS)
  builder.set_duration(vector.duration);
#endif
  return fits && builder.set_tail(vector.tail);
}

/* With a convention past this build's level, the canonical form differs, so
 * the encoded message must decode back to the same message instead. */
void check_round_trip(const Vector &vector, const Message &message) {
  char buffer[mecp::max_bytes + 1] = {};
  Message again;
  if (mecp::encode(Builder(message), buffer, sizeof buffer) != EncodeResult::encoded) return;
  check(mecp::decode(buffer, strlen(buffer), again) && same_message(message, again), vector.title,
        "round trip");
}

void check_encode(const Vector &vector) {
  Message message;
  Builder builder;
  if (!vector.canonical) return;
  if (last_convention(vector) > MECP_CONVENTIONS) {
    if (mecp::decode(vector.input, vector.input_length, message) && !message.truncated())
      check_round_trip(vector, message);
    return;
  }
  if (encoder_input(vector, builder)) check_encoded(vector, builder, "encode");
  if (mecp::decode(vector.input, vector.input_length, message))
    check_encoded(vector, Builder(message), "re-encode");
}

Builder message_with(Severity severity, const char *code) {
  Builder builder;
  builder.set_severity(severity);
  builder.add_code(code);
  return builder;
}

void check_encode_result(const char *title, const Builder &builder, EncodeResult expected,
                         const char *expected_text) {
  char buffer[mecp::max_bytes + 1] = {};
  EncodeResult result = mecp::encode(builder, buffer, sizeof buffer);
  check(result == expected, title, "result");
  check(strcmp(buffer, expected_text) == 0, title, "message");
}

void test_buffer_sizes() {
  Builder builder = message_with(Severity::routine, "T05");
  char buffer[400] = {};
  char tail[200] = {};

  check(mecp::encode(builder, buffer, 11) == EncodeResult::encoded && strcmp(buffer, "MECP/3/T05") == 0,
        "buffer: room for the message and its NUL", "result");
  check(mecp::encode(builder, buffer, 10) == EncodeResult::too_long && buffer[0] == '\0',
        "buffer: no room for the NUL", "result");
  check(mecp::encode(builder, buffer, 0) == EncodeResult::too_long, "buffer: size 0", "result");

  memset(tail, 'x', 189);
  builder.set_tail(tail);
  check(mecp::encode(builder, buffer, sizeof buffer) == EncodeResult::encoded && strlen(buffer) == 200,
        "buffer: a larger buffer still stops at 200 bytes", "200 bytes");
  tail[189] = 'x';
  builder.set_tail(tail);
  check(mecp::encode(builder, buffer, sizeof buffer) == EncodeResult::too_long && buffer[0] == '\0',
        "buffer: a larger buffer still stops at 200 bytes", "201 bytes");
}

void test_refusals() {
  /* Valid C++: an enum with a fixed underlying type holds any value of it. */
  Builder builder =
      message_with(static_cast<Severity>(4), "T05"); // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange)
  check_encode_result("refuse: severity 4", builder, EncodeResult::invalid_severity, "");
  builder = message_with(Severity::routine, "t05");
  check_encode_result("refuse: lowercase code", builder, EncodeResult::invalid_codes, "");
  builder = Builder();
  check_encode_result("refuse: no codes", builder, EncodeResult::invalid_codes, "");
#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
  builder = message_with(Severity::routine, "T05");
  builder.set_app_designator("rem");
  check_encode_result("refuse: an app designator without a U code", builder,
                      EncodeResult::invalid_app_designator, "");
  builder = message_with(Severity::routine, "U01");
  builder.set_app_designator("Rem");
  check_encode_result("refuse: an app designator outside its encoding pattern", builder,
                      EncodeResult::invalid_app_designator, "");
#endif
#if DECODES(MECP_THROUGH_GPS)
  builder = message_with(Severity::routine, "T05");
  builder.set_gps(mecp::Latitude(95000000), mecp::Longitude(0));
  check_encode_result("refuse: a latitude out of range", builder, EncodeResult::invalid_gps, "");
#endif
#if DECODES(MECP_THROUGH_TIMESTAMP)
  builder = message_with(Severity::routine, "T05");
  builder.set_timestamp(mecp::Hour(24), mecp::Minute(0));
  check_encode_result("refuse: hour 24", builder, EncodeResult::invalid_timestamp, "");
#endif
#if DECODES(MECP_THROUGH_LANGUAGE)
  builder = message_with(Severity::routine, "T05");
  builder.set_language("EN");
  check_encode_result("refuse: a language outside its encoding pattern", builder,
                      EncodeResult::invalid_language, "");
#endif
#if DECODES(MECP_THROUGH_CALLSIGN)
  builder = message_with(Severity::routine, "T05");
  builder.set_callsign("ABCDEFGHIJKLM");
  check_encode_result("refuse: a callsign over 12 characters", builder, EncodeResult::invalid_callsign, "");
  builder = message_with(Severity::routine, "T05");
  builder.set_language("EN");
  builder.set_callsign("ABCDEFGHIJKLM");
  check_encode_result("refuse: the first invalid field in canonical order", builder,
                      EncodeResult::invalid_language, "");
#endif
#if DECODES(MECP_THROUGH_REFERENCE)
  builder = message_with(Severity::routine, "T05");
  builder.set_reference("-hut");
  check_encode_result("refuse: a reference outside its encoding pattern", builder,
                      EncodeResult::invalid_reference, "");
#endif
#if DECODES(MECP_THROUGH_PAX)
  builder = message_with(Severity::routine, "T05");
  builder.set_pax(-1);
  check_encode_result("refuse: a negative person count", builder, EncodeResult::invalid_pax, "");
#endif
#if DECODES(MECP_ALL_CONVENTIONS)
  builder = message_with(Severity::routine, "T05");
  builder.set_duration(45);
  check_encode_result("refuse: a duration without R03", builder, EncodeResult::invalid_duration, "");
#endif
  builder = message_with(Severity::routine, "T05");
  builder.set_tail("a\nb");
  check_encode_result("refuse: a line break", builder, EncodeResult::forbidden_character, "");
  builder = message_with(Severity::routine, "T05");
  builder.set_tail("a\357\273\277b");
  check_encode_result("refuse: U+FEFF", builder, EncodeResult::forbidden_character, "");
  builder = message_with(Severity::routine, "T05");
  builder.set_tail("a\302\240b");
  check_encode_result("refuse: a no-break space", builder, EncodeResult::forbidden_character, "");
}

void test_encode() {
  Builder builder = message_with(Severity::urgent, "S01");
  builder.set_tail("bring  5pax");
#if DECODES(MECP_THROUGH_PAX)
  check_encode_result("encode: a convention in the tail", builder, EncodeResult::encoded,
                      "MECP/1/S01 5pax bring");
#else
  check_encode_result("encode: a later convention stays in the tail", builder, EncodeResult::encoded,
                      "MECP/1/S01 bring 5pax");
#endif
#if DECODES(MECP_ALL_CONVENTIONS)
  builder = message_with(Severity::safety, "R03");
  builder.set_duration(2 * 1440);
  check_encode_result("encode: whole days", builder, EncodeResult::encoded, "MECP/2/R03 2d");
  builder.set_duration(90);
  check_encode_result("encode: hours and minutes", builder, EncodeResult::encoded, "MECP/2/R03 1h30min");
#endif
#if DECODES(MECP_THROUGH_GPS)
  builder = message_with(Severity::mayday, "P05");
  builder.set_gps(mecp::Latitude(-500000), mecp::Longitude(0));
  check_encode_result("encode: a negative coordinate under 1", builder, EncodeResult::encoded,
                      "MECP/0/P05 -0.5,0.0");
#endif
}

void test_add_code() {
  Builder builder;
  check(!builder.add_code("M1") && !builder.add_code("M011"), "add_code: not three characters", "result");
  check_encode_result("add_code: a refused code isn't added", builder, EncodeResult::invalid_codes, "");
  for (size_t added = 0; added < mecp::code_capacity; added++)
    builder.add_code("M01");
  check(!builder.add_code("M02"), "add_code: full", "result");
}

void test_setters() {
  Builder builder = message_with(Severity::routine, "T05");
  char tail[mecp::freetext_capacity + 6] = {};
  check(builder.set_tail("help"), "setters: tail", "result");
  check_encode_result("setters: tail", builder, EncodeResult::encoded, "MECP/3/T05 help");
#if DECODES(MECP_THROUGH_REFERENCE)
  check(builder.set_language("en") && builder.set_reference("hut"), "setters: two more", "result");
  check(builder.set_language("de-at"), "setters: replace a field", "result");
  check_encode_result("setters: replacing one field keeps the others", builder, EncodeResult::encoded,
                      "MECP/3/T05 @de-at #hut help");
  check(builder.set_language(""), "setters: clear a field", "result");
  check_encode_result("setters: clear a field", builder, EncodeResult::encoded, "MECP/3/T05 #hut help");
  /* With "de-at" still stored, a full tail would no longer fit beside "hut". */
  memset(tail, 'x', mecp::freetext_capacity);
  check(builder.set_tail(tail), "setters: clearing a field frees its bytes", "result");
  memset(tail, 0, sizeof tail);
  builder.set_tail("help");
#endif
  /* Longer than the shared buffer. */
  memset(tail, 'x', mecp::freetext_capacity + 5);
  check(!builder.set_tail(tail), "setters: one that doesn't fit", "result");
  check_encode_result("setters: one that doesn't fit leaves the field unchanged", builder,
                      EncodeResult::encoded,
#if DECODES(MECP_THROUGH_REFERENCE)
                      "MECP/3/T05 #hut help");
#else
                      "MECP/3/T05 help");
#endif
  tail[mecp::freetext_capacity] = '\0';
  check(builder.set_tail(tail), "setters: a full tail fits", "result");
}

/* The message is assembled in the caller's buffer before it is put in
 * canonical form, so it must fit as given. */
void test_draft_must_fit() {
  Builder builder = message_with(Severity::routine, "T05");
  char tail[mecp::freetext_capacity + 2] = {};
  /* One byte over as given; "a b" once collapsed. */
  memset(tail, ' ', mecp::freetext_capacity + 1);
  tail[0] = 'a';
  tail[mecp::freetext_capacity] = 'b';
  builder.set_tail(tail);
  check_encode_result("encode: collapsing whitespace would make it fit", builder, EncodeResult::too_long, "");
  builder.set_tail("a   b");
  check_encode_result("encode: whitespace collapsed", builder, EncodeResult::encoded, "MECP/3/T05 a b");
}
#endif

void test_gps_range() {
#if DECODES(MECP_THROUGH_GPS)
  check(decoded("MECP/0/M01 90.000,-180.0").has_gps(), "gps range: the limits", "has_gps");
  check(!decoded("MECP/0/M01 90.00000000000000000001,0.0").has_gps(),
        "gps range: just above 90 in digits that round to 90.0 as a double", "has_gps");
  check(!decoded("MECP/0/M01 0.0,-180.00000000000000000001").has_gps(),
        "gps range: just below -180 in digits that round to -180.0 as a double", "has_gps");
  check(decoded("MECP/0/M01 00089.9,-0000179.99").has_gps(), "gps range: leading zeros", "has_gps");
#endif
}

void test_clamping() {
#if DECODES(MECP_THROUGH_PAX)
  check(decoded("MECP/1/S01 99999999999999999999pax").pax() == 2147483647, "clamp: pax", "pax");
  check(decoded("MECP/1/S01 2147483646pax").pax() == 2147483646, "clamp: just under the bound", "pax");
#endif
#if DECODES(MECP_ALL_CONVENTIONS)
  check(decoded("MECP/2/R03 99999999999999999999min").duration() == 2147483647, "clamp: minutes", "duration");
  check(decoded("MECP/2/R03 2147483647h").duration() == 2147483647, "clamp: hours", "duration");
#endif
}

void test_truncation() {
  char text[600] = "MECP/1/S01";
  Message message;

  for (size_t added = 0; added < mecp::code_capacity + 2; added++)
    copy_into(text, strlen(text), " M01");
  copy_into(text, strlen(text), " R03 45min");
  message = decoded(text);
  check(message.code_count() == mecp::code_capacity && message.truncated(), "truncate: codes", "codes");
#if DECODES(MECP_ALL_CONVENTIONS)
  check(message.duration() == 45, "truncate: a code past the capacity still scopes", "duration");
#endif
#if MECP_ENCODER
  {
    char buffer[mecp::max_bytes + 1] = {};
    check(mecp::encode(Builder(message), buffer, sizeof buffer) == EncodeResult::too_long, "truncate: encode",
          "result");
  }
#endif

  /* The stored freetext ends in "4pax", but the input goes on. */
  copy_into(text, 0, "MECP/1/S01 ");
  memset(text + 11, 'y', mecp::freetext_capacity - 5);
  copy_into(text, 11 + mecp::freetext_capacity - 5, " 4paxy");
  message = decoded(text);
#if DECODES(MECP_THROUGH_PAX)
  check(message.truncated() && message.pax() == 0, "truncate: the cut is not the end of the text", "pax");
#endif
  check(strlen(message.tail()) == mecp::freetext_capacity, "truncate: the cut is not the end of the text",
        "tail");

  /* A two-byte character across the cut is left out whole. */
  memset(text + 11, 'y', mecp::freetext_capacity - 1);
  copy_into(text, 11 + mecp::freetext_capacity - 1, "\303\251");
  message = decoded(text);
  check(message.truncated() && strlen(message.tail()) == mecp::freetext_capacity - 1,
        "truncate: at a character boundary", "tail");
}

void test_invalid_utf8() {
  char text[300] = "MECP/3/T05 ";
  Message message = decoded("MECP/3/T05 a\377b");

  check(strcmp(message.tail(), "a\357\277\275b") == 0, "invalid UTF-8: read as U+FFFD", "tail");
  message = decoded("MECP/3/T05 a\300\200b");
  check(strcmp(message.tail(), "a\357\277\275\357\277\275b") == 0, "invalid UTF-8: an overlong sequence",
        "tail");
#if MECP_ENCODER
  {
    char buffer[mecp::max_bytes + 1] = {};
    Builder builder = message_with(Severity::routine, "T05");
    builder.set_tail("a\377");
    check(mecp::encode(builder, buffer, sizeof buffer) == EncodeResult::encoded &&
              strcmp(buffer, "MECP/3/T05 a\357\277\275") == 0,
          "invalid UTF-8: never sent", "message");
  }
#endif

  /* The whole freetext is stored, but U+FFFD for its last byte doesn't fit. */
  memset(text + 11, 'x', mecp::freetext_capacity - 1);
  copy_into(text, 11 + mecp::freetext_capacity - 1, "\377");
  message = decoded(text);
  check(message.truncated() && strlen(message.tail()) == mecp::freetext_capacity - 1,
        "invalid UTF-8: U+FFFD that doesn't fit", "tail");
}

void test_helpers() {
  Message message = decoded("MECP/0/B01 B02 B03");
  check(message.is_beacon() && message.is_beacon_ack() && message.is_beacon_cancel(), "helpers", "beacon");
  check(!message.is_drill(), "helpers", "not a drill");
  message = decoded("MECP/0/M01 D02");
  check(message.is_drill() && !message.is_beacon(), "helpers", "D02 is a drill");
  check(mecp::is_message("MECP/0/M01\r\n", 12), "helpers", "is_message");
  check(!mecp::is_message("SOS! help", 9), "helpers", "is_message on plain text");
  check(strcmp(mecp::protocol_version, "1.6.1") == 0, "helpers", "version");
}

} // namespace

int main() {
  for (const Vector &vector : vectors) {
    check_decode(vector);
#if MECP_ENCODER
    check_encode(vector);
#endif
  }
#if MECP_ENCODER
  test_buffer_sizes();
  test_refusals();
  test_encode();
  test_add_code();
  test_setters();
  test_draft_must_fit();
#endif
  test_gps_range();
  test_clamping();
  test_truncation();
  test_invalid_utf8();
  test_helpers();
  printf("conventions %d, encoder %d: %zu vectors and the tests they don't reach: %d failures\n",
         MECP_CONVENTIONS, MECP_ENCODER, sizeof vectors / sizeof vectors[0], failures);
  return failures != 0;
}
