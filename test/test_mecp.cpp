/* Runs MECP's freetext/tests.json, then tests the vectors don't reach.
 * Compiles at every MECP_CONVENTIONS level, with and without the encoder. */
#include "mecp.h"

#include <limits>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <type_traits>

using mecp::Message;
using mecp::Severity;

/* Widest fields first, so the struct has no padding. */
struct Vector {
  const char *title;
  const char *input;
  size_t code_count;
  const char *codes;         /* space-joined */
  size_t raw_code_count;     /* codes in the input, before any cut */
  size_t freetext_start;     /* byte offset of the freetext in the input */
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

void code_text(mecp::Code code, char (&text)[4]) {
  text[0] = code.category;
  text[1] = static_cast<char>('0' + code.number / 10);
  text[2] = static_cast<char>('0' + code.number % 10);
  text[3] = '\0';
}

bool codes_match(const Message &message, const char *joined) {
  char text[4] = {};
  for (size_t index = 0; index < message.code_count(); index++, joined += 4) {
    code_text(message.code(index), text);
    if (strncmp(text, joined, 3) != 0) return false;
  }
  return true;
}

bool is_prefix(const char *prefix, const char *text) {
  return strncmp(prefix, text, strlen(prefix)) == 0;
}

/* The lowest level that decodes every convention the case decodes. */
int level_needed(const Vector &vector) {
  if (vector.duration || vector.pax || vector.reference[0] || vector.callsign[0] || vector.language[0] ||
      vector.has_timestamp)
    return MECP_ALL_CONVENTIONS;
  if (vector.has_gps || vector.app_designator[0]) return MECP_THROUGH_GPS;
  return MECP_CODES_ONLY;
}

/* The tail this build decodes, or nullptr when the vectors don't give it: a
 * convention past MECP_CONVENTIONS stays in the tail, where earlier ones
 * have claimed what they decode. */
const char *expected_tail(const Vector &vector) {
  if (level_needed(vector) <= MECP_CONVENTIONS) return vector.tail;
  if (MECP_CONVENTIONS == MECP_CODES_ONLY) return vector.codes_only_tail;
  return nullptr;
}

#if DECODES(MECP_THROUGH_GPS)
using mecp::Convention;
using mecp::Span;

constexpr Convention conventions[] = {
  Convention::app_designator, Convention::gps,
#if DECODES(MECP_ALL_CONVENTIONS)
  Convention::timestamp,      Convention::language, Convention::callsign,
  Convention::reference,      Convention::pax,      Convention::duration,
#endif
};

bool is_span(Span span, size_t start, size_t length) {
  return span.start == start && span.length == length;
}

bool in_token(const Message &message, size_t position) {
  for (Convention convention : conventions) {
    Span span = message.token(convention);
    if (position >= span.start && position < span.start + span.length) return true;
  }
  return false;
}

/* The byte length of the §6.6 rule 3 whitespace character at text, or 0. */
size_t whitespace_length(const char *text) {
  const unsigned char *bytes = reinterpret_cast<const unsigned char *>(text);
  if (bytes[0] == '\t' || bytes[0] == ' ') return 1;
  if (bytes[0] == 0xC2 && bytes[1] == 0xA0) return 2;
  if ((bytes[0] == 0xE1 && bytes[1] == 0x9A && bytes[2] == 0x80) ||
      (bytes[0] == 0xE2 && bytes[1] == 0x80 && (bytes[2] <= 0x8A || bytes[2] == 0xAF)) ||
      (bytes[0] == 0xE2 && bytes[1] == 0x81 && bytes[2] == 0x9F) ||
      (bytes[0] == 0xE3 && bytes[1] == 0x80 && bytes[2] == 0x80))
    return 3;
  return 0;
}

bool expected_token(const Vector &vector, Convention convention) {
  switch (convention) {
  case Convention::app_designator:
    return vector.app_designator[0] != '\0';
  case Convention::gps:
    return vector.has_gps;
#if DECODES(MECP_ALL_CONVENTIONS)
  case Convention::timestamp:
    return vector.has_timestamp;
  case Convention::language:
    return vector.language[0] != '\0';
  case Convention::callsign:
    return vector.callsign[0] != '\0';
  case Convention::reference:
    return vector.reference[0] != '\0';
  case Convention::pax:
    return vector.pax != 0;
  case Convention::duration:
    return vector.duration != 0;
#endif
  default:
    return false;
  }
}

/* Removing every token from the freetext and then applying §6.6 rule 3
 * gives the tail. */
void check_tokens(const Vector &vector, const Message &message) {
  const char *freetext_end = vector.input + vector.freetext_start + vector.raw_freetext_bytes;
  char tail[mecp::freetext_capacity + 1] = {};
  size_t written = 0;
  bool pending_space = false;

  for (Convention convention : conventions)
    check((message.token(convention).length != 0) == expected_token(vector, convention), vector.title,
          "token present");
  for (const char *cursor = vector.input + vector.freetext_start; cursor < freetext_end;) {
    size_t space = whitespace_length(cursor);
    if (in_token(message, static_cast<size_t>(cursor - vector.input))) {
      cursor++;
    } else if (space) {
      pending_space = written > 0;
      cursor += space;
    } else {
      if (pending_space) tail[written++] = ' ';
      pending_space = false;
      tail[written++] = *cursor++;
    }
  }
  check(strcmp(tail, message.tail()) == 0, vector.title, "tail from the tokens");
}
#endif

void check_decoded(const Vector &vector, bool decoded, const Message &message) {
  bool truncated =
      vector.raw_code_count > mecp::code_capacity || vector.raw_freetext_bytes > mecp::freetext_capacity;
  size_t stored_codes = vector.code_count < mecp::code_capacity ? vector.code_count : mecp::code_capacity;
  const char *tail = expected_tail(vector);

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
#if DECODES(MECP_THROUGH_GPS)
  check(strcmp(message.app_designator(), vector.app_designator) == 0, vector.title, "app designator");
  check(message.has_gps() == vector.has_gps &&
            (!vector.has_gps || (message.lat_e6() == vector.lat_e6 && message.lon_e6() == vector.lon_e6)),
        vector.title, "gps");
#endif
#if DECODES(MECP_ALL_CONVENTIONS)
  check(message.has_timestamp() == vector.has_timestamp &&
            (!vector.has_timestamp ||
             message.timestamp() == std::chrono::hours(vector.hour) + std::chrono::minutes(vector.minute)),
        vector.title, "timestamp");
  check(strcmp(message.language(), vector.language) == 0, vector.title, "language");
  check(strcmp(message.callsign(), vector.callsign) == 0, vector.title, "callsign");
  check(strcmp(message.reference(), vector.reference) == 0, vector.title, "reference");
  check(message.pax() == vector.pax, vector.title, "pax");
  check(message.duration() == std::chrono::minutes(vector.duration), vector.title, "duration");
#endif
#if DECODES(MECP_THROUGH_GPS)
  if (!truncated) check_tokens(vector, message);
#endif
}

void check_decode(const Vector &vector) {
  size_t length = strlen(vector.input);
  /* Exactly length bytes, so the sanitizer catches a read past the end. */
  char *unterminated = new char[length];
  Message message;

  memcpy(unterminated, vector.input, length);
  check(mecp::is_message(vector.input) == vector.valid, vector.title, "is_message");
  check(mecp::is_message(unterminated, length) == vector.valid, vector.title, "is_message with a length");
  check_decoded(vector, Message::decode(vector.input, message), message);
  check_decoded(vector, Message::decode(unterminated, length, message), message);
  delete[] unterminated;
}

Message decoded(const char *text) {
  Message message;
  check(Message::decode(text, message), text, "not decoded");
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
    code_text(message.code(index), codes[index]);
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
#if DECODES(MECP_THROUGH_GPS)
  same = same && strcmp(left.app_designator(), right.app_designator()) == 0;
  same = same && left.has_gps() == right.has_gps() && left.lat_e6() == right.lat_e6() &&
         left.lon_e6() == right.lon_e6();
#endif
#if DECODES(MECP_ALL_CONVENTIONS)
  same = same && left.has_timestamp() == right.has_timestamp() && left.timestamp() == right.timestamp();
  same = same && strcmp(left.language(), right.language()) == 0;
  same = same && strcmp(left.callsign(), right.callsign()) == 0;
  same = same && strcmp(left.reference(), right.reference()) == 0;
  same = same && left.pax() == right.pax();
  same = same && left.duration() == right.duration();
#endif
  return same;
}

void check_encoded(const Vector &vector, const Builder &builder, const char *what) {
  char buffer[mecp::max_bytes + 1] = {};
  EncodeResult result = builder.encode(buffer, sizeof buffer);
  if (vector.transmittable)
    check(result == EncodeResult::encoded && strcmp(buffer, vector.canonical) == 0, vector.title, what);
  else
    check(result != EncodeResult::encoded && buffer[0] == '\0', vector.title, what);
}

/* The encoder's input: the case's message and expected conventions. */
void encoder_input(const Vector &vector, Builder &builder) {
  const char *code = vector.codes;
  builder = Builder();
  builder.set_severity(vector.severity);
  for (size_t index = 0; index < vector.code_count; index++, code += 4) {
    char three[4] = {};
    memcpy(three, code, 3);
    builder.add_code(three);
  }
#if DECODES(MECP_THROUGH_GPS)
  builder.set_app_designator(vector.app_designator);
  if (vector.has_gps)
    builder.set_gps(mecp::Latitude::from_microdegrees(vector.lat_e6),
                    mecp::Longitude::from_microdegrees(vector.lon_e6));
#endif
#if DECODES(MECP_ALL_CONVENTIONS)
  if (vector.has_timestamp)
    builder.set_timestamp(std::chrono::hours(vector.hour) + std::chrono::minutes(vector.minute));
  builder.set_language(vector.language);
  builder.set_callsign(vector.callsign);
  builder.set_reference(vector.reference);
  builder.set_pax(vector.pax);
  builder.set_duration(std::chrono::minutes(vector.duration));
#endif
  builder.set_tail(vector.tail);
}

/* With a convention past this build's level, the canonical form differs, so
 * the encoded message must decode back to the same message instead. */
void check_round_trip(const Vector &vector, const Message &message) {
  char buffer[mecp::max_bytes + 1] = {};
  Message again;
  if (Builder(message).encode(buffer, sizeof buffer) != EncodeResult::encoded) return;
  check(Message::decode(buffer, again) && same_message(message, again), vector.title, "round trip");
}

void check_encode(const Vector &vector) {
  Message message;
  Builder builder;
  if (!vector.canonical) return;
  if (level_needed(vector) > MECP_CONVENTIONS) {
    if (Message::decode(vector.input, message) && !message.truncated()) check_round_trip(vector, message);
    return;
  }
  encoder_input(vector, builder);
  check_encoded(vector, builder, "encode");
  if (Message::decode(vector.input, message)) check_encoded(vector, Builder(message), "re-encode");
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
  EncodeResult result = builder.encode(buffer, sizeof buffer);
  check(result == expected, title, "result");
  check(strcmp(buffer, expected_text) == 0, title, "message");
}

void test_buffer_sizes() {
  Builder builder = message_with(Severity::routine, "T05");
  char buffer[400] = {};
  char tail[200] = {};

  check(builder.encode(buffer, 11) == EncodeResult::encoded && strcmp(buffer, "MECP/3/T05") == 0,
        "buffer: room for the message and its NUL", "result");
  check(builder.encode(buffer, 10) == EncodeResult::too_long && buffer[0] == '\0',
        "buffer: no room for the NUL", "result");
  check(builder.encode(buffer, 0) == EncodeResult::too_long, "buffer: size 0", "result");

  memset(tail, 'x', 189);
  builder.set_tail(tail);
  check(builder.encode(buffer, sizeof buffer) == EncodeResult::encoded && strlen(buffer) == 200,
        "buffer: a larger buffer still stops at 200 bytes", "200 bytes");
  tail[189] = 'x';
  builder.set_tail(tail);
  check(builder.encode(buffer, sizeof buffer) == EncodeResult::too_long && buffer[0] == '\0',
        "buffer: a larger buffer still stops at 200 bytes", "201 bytes");
}

void test_refusals() {
  /* Valid C++: an enum with a fixed underlying type holds any value of it. */
  Builder builder =
      message_with(static_cast<Severity>(4), "T05"); // NOLINT(clang-analyzer-optin.core.EnumCastOutOfRange)
  check_encode_result("refuse: severity 4", builder, EncodeResult::invalid_severity, "");
  builder = Builder();
  builder.add_code("T05");
  check_encode_result("refuse: no severity", builder, EncodeResult::invalid_severity, "");
  builder = message_with(Severity::routine, "t05");
  check_encode_result("refuse: lowercase code", builder, EncodeResult::invalid_codes, "");
  builder = Builder();
  builder.set_severity(Severity::routine);
  check_encode_result("refuse: no codes", builder, EncodeResult::invalid_codes, "");
#if DECODES(MECP_THROUGH_GPS)
  builder = message_with(Severity::routine, "T05");
  builder.set_app_designator("rem");
  check_encode_result("refuse: an app designator without a U code", builder,
                      EncodeResult::invalid_app_designator, "");
  builder = message_with(Severity::routine, "U01");
  builder.set_app_designator("Rem");
  check_encode_result("refuse: an app designator outside its encoding pattern", builder,
                      EncodeResult::invalid_app_designator, "");
  builder = message_with(Severity::routine, "T05");
  builder.set_gps(mecp::Latitude::from_microdegrees(95000000), mecp::Longitude::from_microdegrees(0));
  check_encode_result("refuse: a latitude out of range", builder, EncodeResult::invalid_gps, "");
  builder.set_gps(mecp::Latitude::from_degrees(0),
                  mecp::Longitude::from_degrees(std::numeric_limits<double>::quiet_NaN()));
  check_encode_result("refuse: a NaN longitude", builder, EncodeResult::invalid_gps, "");
#endif
#if DECODES(MECP_ALL_CONVENTIONS)
  builder = message_with(Severity::routine, "T05");
  builder.set_timestamp(std::chrono::hours(24));
  check_encode_result("refuse: hour 24", builder, EncodeResult::invalid_timestamp, "");
  builder.set_timestamp(std::chrono::minutes(-1));
  check_encode_result("refuse: a time before midnight", builder, EncodeResult::invalid_timestamp, "");
  builder = message_with(Severity::routine, "T05");
  builder.set_language("DE_at");
  check_encode_result("set_language folds as decode does", builder, EncodeResult::encoded,
                      "MECP/3/T05 @de-at");
  builder = message_with(Severity::routine, "T05");
  builder.set_language("english");
  check_encode_result("refuse: a language outside its encoding pattern", builder,
                      EncodeResult::invalid_language, "");
  builder = message_with(Severity::routine, "T05");
  builder.set_callsign("ab1cd");
  check_encode_result("set_callsign folds as decode does", builder, EncodeResult::encoded,
                      "MECP/3/T05 ~AB1CD");
  builder = message_with(Severity::routine, "T05");
  builder.set_callsign("ABCDEFGHIJKLM");
  check_encode_result("refuse: a callsign over 12 characters", builder, EncodeResult::invalid_callsign, "");
  builder = message_with(Severity::routine, "T05");
  builder.set_language("english");
  builder.set_callsign("ABCDEFGHIJKLM");
  check_encode_result("refuse: the first invalid field in canonical order", builder,
                      EncodeResult::invalid_language, "");
  builder = message_with(Severity::routine, "T05");
  builder.set_reference("Base_-Camp");
  check_encode_result("set_reference folds as decode does", builder, EncodeResult::encoded,
                      "MECP/3/T05 #base-camp");
  builder = message_with(Severity::routine, "T05");
  builder.set_reference("-hut");
  check_encode_result("refuse: a reference outside its encoding pattern", builder,
                      EncodeResult::invalid_reference, "");
  builder = message_with(Severity::routine, "T05");
  builder.set_pax(-1);
  check_encode_result("refuse: a negative person count", builder, EncodeResult::invalid_pax, "");
  builder = message_with(Severity::routine, "T05");
  builder.set_duration(std::chrono::minutes(45));
  check_encode_result("refuse: a duration without R03", builder, EncodeResult::invalid_duration, "");
  builder = message_with(Severity::routine, "R03");
  builder.set_duration(std::chrono::minutes(4294967296 + 45));
  check_encode_result("refuse: a duration past int32", builder, EncodeResult::invalid_duration, "");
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
  check_encode_result("encode: the tail as given", builder, EncodeResult::encoded, "MECP/1/S01 bring  5pax");
#if DECODES(MECP_THROUGH_GPS)
  builder = message_with(Severity::routine, "T01");
  builder.set_tail("at 48.1,20.2");
  check_encode_result("encode: a coordinate stays in the tail", builder, EncodeResult::encoded,
                      "MECP/3/T01 at 48.1,20.2");
#endif
#if DECODES(MECP_ALL_CONVENTIONS)
  builder = message_with(Severity::routine, "R03");
  builder.set_tail("5 people");
  check_encode_result("encode: a duration stays in the tail", builder, EncodeResult::encoded,
                      "MECP/3/R03 5 people");
#endif
  builder = message_with(Severity::routine, "T01");
  builder.set_tail("I75 blocked");
  check_encode_result("encode: a code that starts the tail stays in place", builder, EncodeResult::encoded,
                      "MECP/3/T01 I75 blocked");
  builder = message_with(Severity::routine, "T01");
  builder.add_code("A01");
  builder.set_tail("B52");
  check_encode_result("encode: the given codes are sorted ahead of the tail", builder, EncodeResult::encoded,
                      "MECP/3/A01 T01 B52");
#if DECODES(MECP_ALL_CONVENTIONS)
  builder = message_with(Severity::safety, "R03");
  builder.set_duration(std::chrono::hours(48));
  check_encode_result("encode: whole days", builder, EncodeResult::encoded, "MECP/2/R03 2d");
  builder.set_duration(std::chrono::minutes(90));
  check_encode_result("encode: hours and minutes", builder, EncodeResult::encoded, "MECP/2/R03 1h30min");
#endif
#if DECODES(MECP_THROUGH_GPS)
  builder = message_with(Severity::mayday, "P05");
  builder.set_gps(mecp::Latitude::from_microdegrees(-500000), mecp::Longitude::from_microdegrees(0));
  check_encode_result("encode: a negative coordinate under 1", builder, EncodeResult::encoded,
                      "MECP/0/P05 -0.5,0.0");
#endif
}

void test_add_code() {
  Builder builder = message_with(Severity::routine, "T05");
  builder.add_code("M1");
  check_encode_result("add_code: not three characters", builder, EncodeResult::invalid_codes, "");
  builder = message_with(Severity::routine, "T05");
  builder.add_code("M011");
  check_encode_result("add_code: not three characters", builder, EncodeResult::invalid_codes, "");
  builder = Builder();
  builder.set_severity(Severity::routine);
  for (size_t added = 0; added < mecp::code_capacity; added++)
    builder.add_code("M01");
  char encoded[mecp::max_bytes + 1] = {};
  check(builder.encode(encoded, sizeof encoded) == EncodeResult::encoded, "add_code: full", "fits");
  builder.add_code("M02");
  check_encode_result("add_code: full", builder, EncodeResult::invalid_codes, "");
}

void test_setters() {
  Builder builder = message_with(Severity::routine, "T05");
  char tail[mecp::freetext_capacity + 6] = {};
  builder.set_tail("help");
  check_encode_result("setters: tail", builder, EncodeResult::encoded, "MECP/3/T05 help");
  builder.set_tail(" ");
  check_encode_result("setters: a tail of whitespace clears it", builder, EncodeResult::encoded,
                      "MECP/3/T05");
  builder.set_tail("\302\240 help \t");
  check_encode_result("setters: tail trimmed at both ends", builder, EncodeResult::encoded,
                      "MECP/3/T05 help");
#if DECODES(MECP_ALL_CONVENTIONS)
  builder.set_language("en");
  builder.set_reference("hut");
  builder.set_language("de-at");
  check_encode_result("setters: replacing one field keeps the others", builder, EncodeResult::encoded,
                      "MECP/3/T05 @de-at #hut help");
  builder.set_language("");
  check_encode_result("setters: clear a field", builder, EncodeResult::encoded, "MECP/3/T05 #hut help");
  /* With "de-at" still stored, this tail would no longer fit beside "hut". */
  memset(tail, 'x', 184);
  builder.set_tail(tail);
  char encoded[mecp::max_bytes + 1] = {};
  check(builder.encode(encoded, sizeof encoded) == EncodeResult::encoded &&
            strlen(encoded) == mecp::max_bytes,
        "setters: clearing a field frees its bytes", "result");
  memset(tail, 0, sizeof tail);
#endif
  /* Longer than the shared buffer. */
  builder = message_with(Severity::routine, "T05");
  memset(tail, 'x', mecp::freetext_capacity + 5);
  builder.set_tail(tail);
  check_encode_result("setters: one that doesn't fit", builder, EncodeResult::too_long, "");
  builder.set_tail("help");
  check_encode_result("setters: a later setter keeps the failure", builder, EncodeResult::too_long, "");
}

/* encode() doesn't collapse the tail's whitespace, so the tail must fit as
 * given. */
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
  check_encode_result("encode: whitespace kept", builder, EncodeResult::encoded, "MECP/3/T05 a   b");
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
#if DECODES(MECP_ALL_CONVENTIONS)
  check(decoded("MECP/1/S01 99999999999999999999pax").pax() == 2147483647, "clamp: pax", "pax");
  check(decoded("MECP/1/S01 2147483646pax").pax() == 2147483646, "clamp: just under the bound", "pax");
  check(decoded("MECP/2/R03 99999999999999999999min").duration() == std::chrono::minutes(2147483647),
        "clamp: minutes", "duration");
  check(decoded("MECP/2/R03 2147483647h").duration() == std::chrono::minutes(2147483647), "clamp: hours",
        "duration");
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
  check(message.duration() == std::chrono::minutes(45), "truncate: a code past the capacity still scopes",
        "duration");
#endif
#if MECP_ENCODER
  {
    char buffer[mecp::max_bytes + 1] = {};
    check(Builder(message).encode(buffer, sizeof buffer) == EncodeResult::too_long, "truncate: encode",
          "result");
  }
#endif

  /* The stored freetext ends in "4pax", but the input goes on. */
  copy_into(text, 0, "MECP/1/S01 ");
  memset(text + 11, 'y', mecp::freetext_capacity - 5);
  copy_into(text, 11 + mecp::freetext_capacity - 5, " 4paxy");
  message = decoded(text);
#if DECODES(MECP_ALL_CONVENTIONS)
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
    check(builder.encode(buffer, sizeof buffer) == EncodeResult::encoded &&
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

/* A bare number names no unit. */
static_assert(!std::is_constructible<mecp::Latitude, int>::value, "Latitude(int)");
static_assert(!std::is_constructible<mecp::Longitude, double>::value, "Longitude(double)");

void test_coordinates() {
  check(mecp::Latitude::from_degrees(48.652).in_microdegrees() == 48652000, "coordinates: degrees",
        "latitude");
  check(mecp::Longitude::from_degrees(-20.1305).in_microdegrees() == -20130500,
        "coordinates: negative degrees", "longitude");
  check(mecp::Latitude::from_degrees(48).in_microdegrees() == 48000000, "coordinates: whole degrees",
        "latitude");
  check(mecp::Latitude::from_microdegrees(48652000).in_microdegrees() == 48652000, "coordinates: int",
        "latitude");
  check(mecp::Latitude::from_microdegrees(48652000L).in_microdegrees() == 48652000, "coordinates: long",
        "latitude");
  check(mecp::Longitude::from_microdegrees(180000000).in_microdegrees() == 180000000 &&
            mecp::Longitude::from_microdegrees(-180000000).in_microdegrees() == -180000000,
        "coordinates: the limits in microdegrees", "longitude");
  check(mecp::Longitude::from_microdegrees(180000001).in_microdegrees() == INT32_MAX &&
            mecp::Longitude::from_microdegrees(INT32_MIN).in_microdegrees() == INT32_MAX,
        "coordinates: past 180 degrees in microdegrees", "longitude");
  check(mecp::Latitude::from_microdegrees(90000000).in_microdegrees() == 90000000 &&
            mecp::Latitude::from_microdegrees(-90000001).in_microdegrees() == INT32_MAX,
        "coordinates: latitude's limit in microdegrees", "latitude");
  check(mecp::Longitude::from_degrees(180.0).in_microdegrees() == 180000000 &&
            mecp::Longitude::from_degrees(-180.0).in_microdegrees() == -180000000,
        "coordinates: the limits in degrees", "longitude");
  check(mecp::Longitude::from_degrees(180.001).in_microdegrees() == INT32_MAX,
        "coordinates: past 180 degrees", "longitude");
  check(mecp::Latitude::from_degrees(90.0).in_microdegrees() == 90000000 &&
            mecp::Latitude::from_degrees(90.001).in_microdegrees() == INT32_MAX,
        "coordinates: latitude's limit is 90 degrees", "latitude");
  check(mecp::Latitude::from_degrees(1e300).in_microdegrees() == INT32_MAX,
        "coordinates: past int32_t in degrees", "latitude");
  check(mecp::Longitude::from_degrees(std::numeric_limits<double>::quiet_NaN()).in_microdegrees() ==
            INT32_MAX,
        "coordinates: NaN", "longitude");
}

void test_helpers() {
  Message message = decoded("MECP/0/B01 B02 B03");
  check(message.is_beacon() && message.is_beacon_ack() && message.is_beacon_cancel(), "helpers", "beacon");
  check(!message.is_drill(), "helpers", "not a drill");
  message = decoded("MECP/0/M01 D02");
  check(message.is_drill() && !message.is_beacon(), "helpers", "D02 is a drill");
  check(mecp::is_message("MECP/0/M01\r\n"), "helpers", "is_message");
  check(!mecp::is_message("SOS! help"), "helpers", "is_message on plain text");
  check(!Message::decode("SOS! help", message) && message.severity() == Severity::none, "helpers",
        "no severity after a refused decode");
  check(Message::decode("MECP/0/M01 help me", 15, message) && strcmp(message.tail(), "help") == 0, "helpers",
        "decode stops at the length");
  check(Message::decode("MECP/0/M01 help\0\0\0", 18, message) && strcmp(message.tail(), "help") == 0,
        "helpers", "decode stops at a NUL before the length");
  check(mecp::is_message("MECP/0/M01\0\0", 12) && !mecp::is_message("MECP/0/M01 D01", 9), "helpers",
        "is_message with a length");
  check(strcmp(mecp::protocol_version, "1.6.1") == 0, "helpers", "version");
}

void test_code_index() {
  Message message = decoded("MECP/3/T05");
  for (size_t index : { message.code_count(), mecp::code_capacity, SIZE_MAX })
    check(message.code(index).category == '\0' && message.code(index).number == 0, "code index",
          "past code_count()");
}

#if DECODES(MECP_THROUGH_GPS)
void test_tokens() {
  Message message = decoded("MECP/0/M01 help");
  check(is_span(message.token(Convention::gps), 0, 0), "tokens: absent", "gps");
  message = decoded("MECP/0/M01 a\343\200\20048.1,2.2");
  check(is_span(message.token(Convention::gps), 15, 8), "tokens: byte offsets", "gps");
  message = decoded("MECP/0/M01\t\t M02  48.1,2.2");
  check(is_span(message.token(Convention::gps), 18, 8), "tokens: whitespace between codes", "gps");
#if DECODES(MECP_ALL_CONVENTIONS)
  message = decoded("MECP/1/S01 #hut2,4pax");
  check(is_span(message.token(Convention::reference), 11, 5) &&
            is_span(message.token(Convention::pax), 17, 4),
        "tokens: without the boundary between them", "reference and pax");
  message = decoded("MECP/2/R03 U04 rem 45min");
  check(is_span(message.token(Convention::app_designator), 15, 3) &&
            is_span(message.token(Convention::duration), 19, 5),
        "tokens: duration after the app designator", "app designator and duration");
  message = decoded("MECP/3/R03 eta 45min");
  check(is_span(message.token(Convention::duration), 11, 9), "tokens: eta is part of the token", "duration");
  char text[300] = "MECP/1/S01 2pax ";
  memset(text + strlen(text), 'a', sizeof text - strlen(text) - 6);
  memcpy(text + sizeof text - 6, " 3pax", 6);
  message = decoded(text);
  check(message.truncated() && is_span(message.token(Convention::pax), 11, 4), "tokens: truncated", "pax");
#endif
}
#endif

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
  test_coordinates();
  test_code_index();
#if DECODES(MECP_THROUGH_GPS)
  test_tokens();
#endif
  printf("conventions %d, encoder %d: %zu vectors and the tests they don't reach: %d failures\n",
         MECP_CONVENTIONS, MECP_ENCODER, sizeof vectors / sizeof vectors[0], failures);
  return failures != 0;
}
