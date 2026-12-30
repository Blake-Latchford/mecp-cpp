/*
 * MECP (Mesh Emergency Communication Protocol) encoder and decoder.
 * https://github.com/mecp-org/MECP
 *
 * C++11. No heap, no global state, no stdio, no exceptions. Text is UTF-8,
 * passed as a pointer and a byte length; output strings are NUL-terminated.
 * An invalid UTF-8 sequence decodes as U+FFFD (§6.1 Decoders).
 */
#ifndef MECP_H
#define MECP_H

#include <array>
#include <stddef.h>
#include <stdint.h>
#include <type_traits>

/* How many conventions a build decodes, in the §6.1 rule 5 order. §6.1 lets
 * a decoder stop early as long as it applies every convention before the
 * last one it decodes, so each level decodes a prefix of that order and
 * leaves later conventions in the tail. Lower levels leave out code and
 * fields of mecp::Message, so every file of a build must see the same value,
 * for example -DMECP_CONVENTIONS=MECP_THROUGH_GPS in build_flags: nothing
 * catches a file that sees another level than the library. The levels
 * start at 1 because #if reads a misspelled name as 0, which is then refused. */
#define MECP_CODES_ONLY             1
#define MECP_THROUGH_APP_DESIGNATOR 2
#define MECP_THROUGH_GPS            3
#define MECP_THROUGH_TIMESTAMP      4
#define MECP_THROUGH_LANGUAGE       5
#define MECP_THROUGH_CALLSIGN       6
#define MECP_THROUGH_REFERENCE      7
#define MECP_THROUGH_PAX            8
#define MECP_ALL_CONVENTIONS        9
#ifndef MECP_CONVENTIONS
#define MECP_CONVENTIONS MECP_ALL_CONVENTIONS
#endif
#if MECP_CONVENTIONS < MECP_CODES_ONLY || MECP_CONVENTIONS > MECP_ALL_CONVENTIONS
#error "MECP_CONVENTIONS must be one of MECP_CODES_ONLY to MECP_ALL_CONVENTIONS, spelled as in mecp.h"
#endif

/* 0 leaves out mecp::encode(), for a build that only receives. */
#ifndef MECP_ENCODER
#define MECP_ENCODER 1
#endif

namespace mecp {

constexpr char protocol_version[] = "1.6.1";

/* The most UTF-8 bytes a conforming message may have (§6.1 Wire). */
constexpr size_t max_bytes = 200;

/* A decoded message stores this many codes and bytes of freetext, enough for
 * any message of max_bytes. A longer input still decodes (§6.1 Decoders),
 * with `truncated` set. */
/* After "MECP/0/", codes of 3 bytes, each but the first after a space. */
constexpr size_t code_capacity = (max_bytes - (sizeof("MECP/0/") - 1) + 1) / 4;
/* After the shortest prefix of a message with freetext. */
constexpr size_t freetext_capacity = max_bytes - (sizeof("MECP/0/M01 ") - 1);

constexpr size_t app_designator_max = 32;
constexpr size_t callsign_max = 12;

enum class Severity : uint8_t { mayday = 0, urgent = 1, safety = 2, routine = 3 };

/* Builder's position and time arguments, as distinct types so the two
 * halves of either can't be passed in the wrong order. */
struct Latitude {
  explicit Latitude(int32_t microdegrees) : value(microdegrees) {}
  int32_t value;
};
struct Longitude {
  explicit Longitude(int32_t microdegrees) : value(microdegrees) {}
  int32_t value;
};
struct Hour {
  explicit Hour(int hour) : value(hour) {}
  int value;
};
struct Minute {
  explicit Minute(int minute) : value(minute) {}
  int value;
};

#if MECP_ENCODER
enum class EncodeResult : uint8_t {
  encoded = 0,
  too_long,            /* over the buffer or max_bytes */
  forbidden_character, /* a line break, U+FEFF or non-space whitespace */
  /* A field outside its encoding pattern (§6.1), or one that would not
   * decode as given: an app designator without a U code, a duration
   * without R03. The first such field in canonical order is reported. */
  invalid_severity,
  invalid_codes, /* none, more than code_capacity, or one not [A-Z][0-9]{2} */
  invalid_app_designator,
  invalid_gps,
  invalid_timestamp,
  invalid_language,
  invalid_callsign,
  invalid_reference,
  invalid_pax,
  invalid_duration
};
#endif

class MessageWriter;
#if MECP_ENCODER
class Builder;
#endif

/* A decoded message: decode() fills it, and a Builder made from it encodes
 * it again. Absent strings are "", absent numbers 0. It holds no pointers,
 * so it copies like any struct. Each convention's getters and storage are
 * left out below its MECP_CONVENTIONS level. */
class Message {
public:
  Severity severity() const { return severity_; }
  size_t code_count() const { return code_count_; }
  /* In message order, e.g. "M01"; index below code_count(). */
  const char *code(size_t index) const { return codes_[index].data(); }
  bool has_code(const char *wanted) const;
  bool is_drill() const { return has_code("D01") || has_code("D02"); }
  bool is_beacon() const { return has_code("B01"); }
  bool is_beacon_ack() const { return has_code("B02"); }
  bool is_beacon_cancel() const { return has_code("B03"); }

  /* The input had more codes or freetext than this message stores.
   * Conventions are read from the stored freetext only. */
  bool truncated() const { return truncated_; }

  /* The freetext no convention claimed, whitespace runs collapsed to one
   * space and the ends trimmed (§6.6 rule 3). */
  const char *tail() const { return string(StringField::tail); }

private:
  size_t code_count_ = 0;
  std::array<std::array<char, 4>, code_capacity> codes_ = {};
  Severity severity_ = Severity::mayday;
  bool truncated_ = false;

#if MECP_CONVENTIONS >= MECP_THROUGH_APP_DESIGNATOR
public:
  /* With a U code. */
  const char *app_designator() const { return string(StringField::app_designator); }
#endif

#if MECP_CONVENTIONS >= MECP_THROUGH_GPS
public:
  bool has_gps() const { return has_gps_; }
  /* Microdegrees, rounded half away from zero (§6.6). */
  int32_t lat_e6() const { return lat_e6_; }
  int32_t lon_e6() const { return lon_e6_; }

private:
  int32_t lat_e6_ = 0;
  int32_t lon_e6_ = 0;
  bool has_gps_ = false;
#endif

#if MECP_CONVENTIONS >= MECP_THROUGH_TIMESTAMP
public:
  bool has_timestamp() const { return has_timestamp_; }
  int hour() const { return hour_; }
  int minute() const { return minute_; }

private:
  int hour_ = 0;
  int minute_ = 0;
  bool has_timestamp_ = false;
#endif

#if MECP_CONVENTIONS >= MECP_THROUGH_LANGUAGE
public:
  /* Lowercase, e.g. "de-at". */
  const char *language() const { return string(StringField::language); }
#endif

#if MECP_CONVENTIONS >= MECP_THROUGH_CALLSIGN
public:
  /* Uppercase, at most callsign_max bytes. */
  const char *callsign() const { return string(StringField::callsign); }
#endif

#if MECP_CONVENTIONS >= MECP_THROUGH_REFERENCE
public:
  /* Lowercase, e.g. "base-camp". */
  const char *reference() const { return string(StringField::reference); }
#endif

#if MECP_CONVENTIONS >= MECP_THROUGH_PAX
public:
  /* Clamped at 2147483647. */
  int32_t pax() const { return pax_; }

private:
  int32_t pax_ = 0;
#endif

#if MECP_CONVENTIONS >= MECP_ALL_CONVENTIONS
public:
  /* Minutes, with R03; clamped at 2147483647. */
  int32_t duration() const { return duration_; }

private:
  int32_t duration_ = 0;
#endif

private:
  friend class MessageWriter;
#if MECP_ENCODER
  friend class Builder;
#endif

  /* Every string field has a slot at every level, which costs a few bytes
   * below MECP_THROUGH_REFERENCE. */
  enum class StringField : uint8_t { tail, app_designator, language, callsign, reference, count };
  static constexpr size_t string_field_count = static_cast<size_t>(StringField::count);

  /* The string fields share one buffer, sized for freetext_capacity
   * bytes of text, a NUL after each string, and the empty string at offset
   * 0. A decoded message always fits, because its strings come from
   * different parts of the same freetext. */
  static constexpr size_t text_size = freetext_capacity + 1u + string_field_count;
  using TextOffset = std::conditional<text_size <= 255, uint8_t, uint16_t>::type;

  const char *string(StringField field) const {
    return string_buffer_ + string_offsets_[static_cast<size_t>(field)];
  }

  TextOffset string_offsets_[string_field_count] = {};
  TextOffset text_used_ = 0; /* bytes of string_buffer_ after string_buffer_[0] */
  char string_buffer_[text_size] = {};
};

/* Decode `text`. Returns false, leaving `message` empty, when it is not an
 * MECP message. Never rejects a message for its length. */
bool decode(const char *text, size_t length, Message &message);

#if MECP_ENCODER
/* The fields of a message to encode. Builder() is an empty message;
 * Builder(message) starts from a decoded one. A setter stores any value:
 * encode() checks them. */
class Builder {
public:
  Builder() = default;
  explicit Builder(const Message &message) : draft(message) {}

  void set_severity(Severity severity) { draft.severity_ = severity; }
  /* Appends a three-character code. Returns false when the message already
   * holds code_capacity codes or `code` isn't three characters. */
  bool add_code(const char *code);

  /* The string setters copy `text`, which must not point into this
   * Builder. Each returns false, leaving the field unchanged, when the
   * string fields would not fit in the message together; "" clears one. */
  bool set_tail(const char *text);

#if MECP_CONVENTIONS >= MECP_THROUGH_APP_DESIGNATOR
  bool set_app_designator(const char *text);
#endif

#if MECP_CONVENTIONS >= MECP_THROUGH_GPS
  /* Microdegrees: Latitude(lround(lat * 1e6)). */
  void set_gps(Latitude latitude, Longitude longitude) {
    draft.has_gps_ = true;
    draft.lat_e6_ = latitude.value;
    draft.lon_e6_ = longitude.value;
  }
#endif

#if MECP_CONVENTIONS >= MECP_THROUGH_TIMESTAMP
  void set_timestamp(Hour hour, Minute minute) {
    draft.has_timestamp_ = true;
    draft.hour_ = hour.value;
    draft.minute_ = minute.value;
  }
#endif

#if MECP_CONVENTIONS >= MECP_THROUGH_LANGUAGE
  bool set_language(const char *text);
#endif

#if MECP_CONVENTIONS >= MECP_THROUGH_CALLSIGN
  bool set_callsign(const char *text);
#endif

#if MECP_CONVENTIONS >= MECP_THROUGH_REFERENCE
  bool set_reference(const char *text);
#endif

#if MECP_CONVENTIONS >= MECP_THROUGH_PAX
  /* 0 leaves the person count out. */
  void set_pax(int32_t pax) { draft.pax_ = pax; }
#endif

#if MECP_CONVENTIONS >= MECP_ALL_CONVENTIONS
  /* Minutes; 0 leaves the duration out. */
  void set_duration(int32_t minutes) { draft.duration_ = minutes; }
#endif

private:
  friend EncodeResult encode(const Builder &builder, char *buffer, size_t buffer_size);

  Message draft;
};

/* Write the §6.6 canonical form of the built message to `buffer`: codes in
 * ascending order, then the conventions in §6.1 rule 5 order, then the
 * tail. A convention written in the tail is encoded as that convention.
 * Writes at most min(buffer_size - 1, max_bytes) bytes plus a NUL; on
 * failure `buffer` is "". `buffer` also holds the message as given before
 * it is put in canonical form, so a message that only fits once its tail's
 * whitespace is collapsed or its conventions are normalised is refused as
 * too long. A truncated message is refused as too long. The footprint
 * report of each release gives its stack use. */
EncodeResult encode(const Builder &builder, char *buffer, size_t buffer_size);
#endif

/* Whether decode() would return true, without a Message. */
bool is_message(const char *text, size_t length);

} // namespace mecp

#endif /* MECP_H */
