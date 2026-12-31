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
#include <chrono>
#include <stddef.h>
#include <stdint.h>
#include <type_traits>

/* How many conventions a build decodes, in the §6.1 rule 5 order. §6.1 lets
 * a decoder stop early as long as it applies every convention before the
 * last one it decodes, so each level decodes a prefix of that order and
 * leaves later conventions in the tail. Lower levels leave out code and
 * fields of mecp::Message, so every file of a build must see the same value,
 * for example -DMECP_CONVENTIONS=MECP_THROUGH_GPS in build_flags. The level
 * is part of the library's symbol names, so a file that sees another level
 * than the library fails to link. The levels start at 1 because #if reads a
 * misspelled name as 0, which is then refused. */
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

/* 0 leaves out mecp::Builder, for a build that only receives. */
#ifndef MECP_ENCODER
#define MECP_ENCODER 1
#endif

#if MECP_CONVENTIONS == MECP_CODES_ONLY
#define MECP_LAYOUT codes_only
#elif MECP_CONVENTIONS == MECP_THROUGH_APP_DESIGNATOR
#define MECP_LAYOUT through_app_designator
#elif MECP_CONVENTIONS == MECP_THROUGH_GPS
#define MECP_LAYOUT through_gps
#elif MECP_CONVENTIONS == MECP_THROUGH_TIMESTAMP
#define MECP_LAYOUT through_timestamp
#elif MECP_CONVENTIONS == MECP_THROUGH_LANGUAGE
#define MECP_LAYOUT through_language
#elif MECP_CONVENTIONS == MECP_THROUGH_CALLSIGN
#define MECP_LAYOUT through_callsign
#elif MECP_CONVENTIONS == MECP_THROUGH_REFERENCE
#define MECP_LAYOUT through_reference
#elif MECP_CONVENTIONS == MECP_THROUGH_PAX
#define MECP_LAYOUT through_pax
#else
#define MECP_LAYOUT all_conventions
#endif

namespace mecp {
inline namespace MECP_LAYOUT {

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

template <int limit_degrees> class Coordinate {
public:
  /* NaN becomes INT32_MAX. */
  static Coordinate degrees(double degrees) {
    return Coordinate(degrees >= -limit_degrees && degrees <= limit_degrees
                          ? static_cast<int32_t>(degrees * 1e6 + (degrees < 0 ? -0.5 : 0.5))
                          : INT32_MAX);
  }
  static Coordinate microdegrees(int32_t microdegrees) {
    return Coordinate(microdegrees >= -limit_microdegrees && microdegrees <= limit_microdegrees ? microdegrees
                                                                                                : INT32_MAX);
  }

  int32_t in_microdegrees() const { return microdegrees_; }

private:
  static constexpr int32_t limit_microdegrees = INT32_C(1000000) * limit_degrees;

  explicit Coordinate(int32_t microdegrees) : microdegrees_(microdegrees) {}

  int32_t microdegrees_;
};

/* Builder's position arguments, as distinct types so the two can't be
 * passed in the wrong order. */
using Latitude = Coordinate<90>;
using Longitude = Coordinate<180>;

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

/* A code, e.g. M01: category 'M', number 1. */
struct Code {
  char category;
  uint8_t number;
};

/* A decoded message: decode() fills it, and a Builder made from it encodes
 * it again. Absent strings are "", absent numbers 0. It holds no pointers,
 * so it copies like any struct. Each convention's getters and storage are
 * left out below its MECP_CONVENTIONS level. */
class Message {
public:
  explicit Message() = default;

  /* Decode `text`, a NUL-terminated string. Returns false, leaving `message`
   * empty, when it is not an MECP message. Never rejects a message for its
   * length. */
  static bool decode(const char *text, Message &message);

  Severity severity() const { return severity_; }
  size_t code_count() const { return code_count_; }
  /* In message order; index below code_count(). */
  Code code(size_t index) const { return codes_[index]; }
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
  uint8_t code_count_ = 0;
  std::array<Code, code_capacity> codes_ = {};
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
  /* The sender's local time of day, as time since midnight. */
  std::chrono::minutes timestamp() const { return std::chrono::minutes(timestamp_); }

private:
  /* Minutes. std::chrono::minutes is 64 bits, which would pad Message. */
  int32_t timestamp_ = 0;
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
  /* With R03; clamped at 2147483647 minutes. */
  std::chrono::minutes duration() const { return std::chrono::minutes(duration_); }

private:
  int32_t duration_ = 0; /* minutes, as timestamp_ */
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

#if MECP_ENCODER
/* The fields of a message to encode. Builder() is an empty message;
 * Builder(message) starts from a decoded one. The setters other than
 * add_code() don't check a value against its encoding pattern; encode()
 * does. A setter that refuses
 * its value leaves the field unchanged, and encode() then fails, however
 * later setters fare. */
class Builder {
public:
  Builder() = default;
  explicit Builder(const Message &message) : draft(message) {}

  void set_severity(Severity severity) { draft.severity_ = severity; }
  /* Appends a code, e.g. "M01". Past code_capacity codes, or with `code`
   * not [A-Z][0-9]{2}, encode() returns invalid_codes. */
  void add_code(const char *code);

  /* The string setters copy `text`, which must not point into this
   * Builder; "" clears a field. When the string fields would not fit in the
   * message together, encode() returns too_long. */
  void set_tail(const char *text);

#if MECP_CONVENTIONS >= MECP_THROUGH_APP_DESIGNATOR
  void set_app_designator(const char *text);
#endif

#if MECP_CONVENTIONS >= MECP_THROUGH_GPS
  void set_gps(Latitude latitude, Longitude longitude) {
    draft.has_gps_ = true;
    draft.lat_e6_ = latitude.in_microdegrees();
    draft.lon_e6_ = longitude.in_microdegrees();
  }
#endif

#if MECP_CONVENTIONS >= MECP_THROUGH_TIMESTAMP
  /* Time since midnight, below 24h. */
  void set_timestamp(std::chrono::minutes since_midnight) {
    draft.has_timestamp_ = true;
    draft.timestamp_ = stored_minutes(since_midnight);
  }
#endif

#if MECP_CONVENTIONS >= MECP_THROUGH_LANGUAGE
  void set_language(const char *text);
#endif

#if MECP_CONVENTIONS >= MECP_THROUGH_CALLSIGN
  void set_callsign(const char *text);
#endif

#if MECP_CONVENTIONS >= MECP_THROUGH_REFERENCE
  void set_reference(const char *text);
#endif

#if MECP_CONVENTIONS >= MECP_THROUGH_PAX
  /* 0 leaves the person count out. */
  void set_pax(int32_t pax) { draft.pax_ = pax; }
#endif

#if MECP_CONVENTIONS >= MECP_ALL_CONVENTIONS
  /* Zero leaves the duration out. */
  void set_duration(std::chrono::minutes duration) { draft.duration_ = stored_minutes(duration); }
#endif

  /* Write the §6.6 canonical form of the built message to `buffer`: codes in
   * ascending order, then the conventions in §6.1 rule 5 order, then the
   * tail. A convention written in the tail is encoded as that convention.
   * Writes at most min(buffer_size - 1, max_bytes) bytes plus a NUL; on
   * failure `buffer` is "". `buffer` also holds the message as given before
   * it is put in canonical form, so a message that only fits once its tail's
   * whitespace is collapsed or its conventions are normalised is refused as
   * too long. A truncated message is refused as too long. The footprint
   * report of each release gives its stack use. */
  EncodeResult encode(char *buffer, size_t buffer_size) const;

private:
  void set_string(Message::StringField field, const char *text);

  /* A value outside int32_t is stored as -1, which encode() refuses. */
  static int32_t stored_minutes(std::chrono::minutes minutes) {
    return minutes.count() >= INT32_MIN && minutes.count() <= INT32_MAX
               ? static_cast<int32_t>(minutes.count())
               : -1;
  }

  Message draft;
  EncodeResult failure = EncodeResult::encoded;
};
#endif

/* Whether Message::decode() would return true, without a Message. */
bool is_message(const char *text);

} // namespace MECP_LAYOUT
} // namespace mecp

#endif /* MECP_H */
