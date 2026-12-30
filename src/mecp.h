/*
 * MECP (Mesh Emergency Communication Protocol) encoder and decoder.
 * https://github.com/mecp-org/MECP
 *
 * C99, usable from C++. No heap, no global state, no stdio. Text is UTF-8,
 * passed as a pointer and a byte length; output strings are NUL-terminated.
 * An invalid UTF-8 sequence decodes as U+FFFD (§6.1 Decoders).
 */
#ifndef MECP_H
#define MECP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MECP_PROTOCOL_VERSION "1.6.1"

/* The most UTF-8 bytes a conforming message may have (§6.1 Wire). */
#define MECP_MAX_BYTES        200

/* How many codes, and how many bytes of freetext, a decoded message stores.
 * The defaults hold any 200-byte message. A longer input still decodes
 * (§6.1 Decoders), with `truncated` set. Override both at compile time to
 * trade RAM for headroom, each as a plain number: it becomes part of the
 * function names below. */
#ifndef MECP_CODE_CAPACITY
#define MECP_CODE_CAPACITY 48
#endif
#ifndef MECP_FREETEXT_CAPACITY
#define MECP_FREETEXT_CAPACITY MECP_MAX_BYTES
#endif

/* How many conventions a build decodes, in the §6.1 rule 5 order. §6.1 lets
 * a decoder stop early as long as it applies every convention before the
 * last one it decodes, so each level decodes a prefix of that order and
 * leaves later conventions in the tail. Lower levels leave out code and
 * fields of mecp_message_t, so every file of a build must see the same value,
 * for example -DMECP_CONVENTIONS=MECP_THROUGH_GPS in build_flags. A file that
 * sees another level or capacity than the library fails to link. The levels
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

/* 0 leaves out mecp_encode(), for a build that only receives. */
#ifndef MECP_ENCODER
#define MECP_ENCODER 1
#endif

/* The functions that take mecp_message_t are linked under names that carry
 * its layout, such as mecp_decode_9conventions_48codes_200freetext, so code
 * built with a different layout than the library can't call them. */
#define MECP_PASTE_NAME(name, level, code_capacity, freetext_capacity)             \
  name##_##level##conventions_##code_capacity##codes_##freetext_capacity##freetext
#define MECP_EXPAND_NAME(name, level, code_capacity, freetext_capacity) \
  MECP_PASTE_NAME(name, level, code_capacity, freetext_capacity)
#define MECP_LAYOUT_NAME(name)                                                         \
  MECP_EXPAND_NAME(name, MECP_CONVENTIONS, MECP_CODE_CAPACITY, MECP_FREETEXT_CAPACITY)
#define mecp_decode             MECP_LAYOUT_NAME(mecp_decode)
#define mecp_encode             MECP_LAYOUT_NAME(mecp_encode)
#define mecp_has_code           MECP_LAYOUT_NAME(mecp_has_code)
#define mecp_set_app_designator MECP_LAYOUT_NAME(mecp_set_app_designator)
#define mecp_set_language       MECP_LAYOUT_NAME(mecp_set_language)
#define mecp_set_callsign       MECP_LAYOUT_NAME(mecp_set_callsign)
#define mecp_set_reference      MECP_LAYOUT_NAME(mecp_set_reference)
#define mecp_set_tail           MECP_LAYOUT_NAME(mecp_set_tail)

#define MECP_APP_DESIGNATOR_MAX 32
#define MECP_CALLSIGN_MAX       12

typedef enum { MECP_MAYDAY = 0, MECP_URGENT = 1, MECP_SAFETY = 2, MECP_ROUTINE = 3 } mecp_severity_t;

#if MECP_CONVENTIONS >= MECP_THROUGH_REFERENCE
#define MECP_STRING_FIELDS 5
#elif MECP_CONVENTIONS >= MECP_THROUGH_CALLSIGN
#define MECP_STRING_FIELDS 4
#elif MECP_CONVENTIONS >= MECP_THROUGH_LANGUAGE
#define MECP_STRING_FIELDS 3
#elif MECP_CONVENTIONS >= MECP_THROUGH_APP_DESIGNATOR
#define MECP_STRING_FIELDS 2
#else
#define MECP_STRING_FIELDS 1
#endif

/* The string fields share one buffer, sized for MECP_FREETEXT_CAPACITY
 * bytes of text, a NUL after each string, and the empty string at offset 0.
 * A decoded message always fits, because its strings come from different
 * parts of the same freetext. */
#define MECP_TEXT_SIZE (MECP_FREETEXT_CAPACITY + 1 + MECP_STRING_FIELDS)
#if MECP_TEXT_SIZE <= 255
typedef uint8_t mecp_text_offset_t;
#else
typedef uint16_t mecp_text_offset_t;
#endif

/* A decoded message, or the fields of one to encode. Absent strings are "",
 * absent numbers 0, so a zeroed struct is an empty message. It holds no
 * pointers, so it copies like any struct. Read and write the string fields
 * with the functions below, not through their offsets. */
typedef struct {
  mecp_severity_t severity;
  size_t code_count;
  char codes[MECP_CODE_CAPACITY][4]; /* in message order, e.g. "M01" */

#if MECP_CONVENTIONS >= MECP_THROUGH_GPS
  /* Microdegrees, rounded half away from zero (§6.6). */
  int32_t lat_e6;
  int32_t lon_e6;
#endif
#if MECP_CONVENTIONS >= MECP_THROUGH_TIMESTAMP
  int hour;
  int minute;
#endif
#if MECP_CONVENTIONS >= MECP_THROUGH_PAX
  int32_t pax; /* clamped at 2147483647 */
#endif
#if MECP_CONVENTIONS >= MECP_ALL_CONVENTIONS
  int32_t duration; /* minutes, with R03; clamped at 2147483647 */
#endif

  /* Decode only: the input had more codes or freetext than this struct
   * stores. Conventions are read from the stored freetext only. */
  bool truncated;
#if MECP_CONVENTIONS >= MECP_THROUGH_GPS
  bool has_gps;
#endif
#if MECP_CONVENTIONS >= MECP_THROUGH_TIMESTAMP
  bool has_timestamp;
#endif

#if MECP_CONVENTIONS >= MECP_THROUGH_APP_DESIGNATOR
  mecp_text_offset_t app_designator_offset;
#endif
#if MECP_CONVENTIONS >= MECP_THROUGH_LANGUAGE
  mecp_text_offset_t language_offset;
#endif
#if MECP_CONVENTIONS >= MECP_THROUGH_CALLSIGN
  mecp_text_offset_t callsign_offset;
#endif
#if MECP_CONVENTIONS >= MECP_THROUGH_REFERENCE
  mecp_text_offset_t reference_offset;
#endif
  mecp_text_offset_t tail_offset;
  mecp_text_offset_t text_used; /* bytes of text after text[0] */
  char text[MECP_TEXT_SIZE];
} mecp_message_t;

/* The string fields, each "" when absent. */
#if MECP_CONVENTIONS >= MECP_THROUGH_APP_DESIGNATOR
/* With a U code. */
static inline const char *mecp_app_designator(const mecp_message_t *message) {
  return message->text + message->app_designator_offset;
}
#endif
#if MECP_CONVENTIONS >= MECP_THROUGH_LANGUAGE
/* Lowercase, e.g. "de-at". */
static inline const char *mecp_language(const mecp_message_t *message) {
  return message->text + message->language_offset;
}
#endif
#if MECP_CONVENTIONS >= MECP_THROUGH_CALLSIGN
/* Uppercase, at most MECP_CALLSIGN_MAX bytes. */
static inline const char *mecp_callsign(const mecp_message_t *message) {
  return message->text + message->callsign_offset;
}
#endif
#if MECP_CONVENTIONS >= MECP_THROUGH_REFERENCE
/* Lowercase, e.g. "base-camp". */
static inline const char *mecp_reference(const mecp_message_t *message) {
  return message->text + message->reference_offset;
}
#endif
/* The freetext no convention claimed, whitespace runs collapsed to one
 * space and the ends trimmed (§6.6 rule 3). */
static inline const char *mecp_tail(const mecp_message_t *message) {
  return message->text + message->tail_offset;
}

#if MECP_ENCODER
/* Set a string field to a copy of `text`, which must not point into
 * `message`. Returns false, leaving the field unchanged, when the strings
 * would not fit in text[] together. */
#if MECP_CONVENTIONS >= MECP_THROUGH_APP_DESIGNATOR
bool mecp_set_app_designator(mecp_message_t *message, const char *text);
#endif
#if MECP_CONVENTIONS >= MECP_THROUGH_LANGUAGE
bool mecp_set_language(mecp_message_t *message, const char *text);
#endif
#if MECP_CONVENTIONS >= MECP_THROUGH_CALLSIGN
bool mecp_set_callsign(mecp_message_t *message, const char *text);
#endif
#if MECP_CONVENTIONS >= MECP_THROUGH_REFERENCE
bool mecp_set_reference(mecp_message_t *message, const char *text);
#endif
bool mecp_set_tail(mecp_message_t *message, const char *text);
#endif

/* Decode `text`. Returns false, leaving `message` zeroed, when it is not an
 * MECP message. Never rejects a message for its length. */
bool mecp_decode(const char *text, size_t length, mecp_message_t *message);

/* Whether mecp_decode() would return true, without the struct. */
bool mecp_is_message(const char *text, size_t length);

#if MECP_ENCODER
typedef enum {
  MECP_ENCODED = 0,
  MECP_TOO_LONG,            /* over the buffer or MECP_MAX_BYTES */
  MECP_FORBIDDEN_CHARACTER, /* a line break, U+FEFF or non-space whitespace */
  MECP_INVALID_FIELD        /* a bad severity or code, a value outside its
                             * encoding pattern, or one that would not
                             * decode as given (a duration without R03) */
} mecp_encode_result_t;

/* Write the §6.6 canonical form of `message` to `buffer`: codes in ascending
 * order, then the conventions in §6.1 rule 5 order, then the tail. A
 * convention written in the tail is encoded as that convention. Writes at
 * most min(buffer_size - 1, MECP_MAX_BYTES) bytes plus a NUL; on failure
 * `buffer` is "". `buffer` also holds the message as given before it is put
 * in canonical form, so a message that only fits once its tail's
 * whitespace is collapsed or its conventions are normalised is refused as
 * too long. The footprint report of each release gives its stack use. */
mecp_encode_result_t mecp_encode(const mecp_message_t *message, char *buffer, size_t buffer_size);
#endif

bool mecp_has_code(const mecp_message_t *message, const char *code);

static inline bool mecp_is_drill(const mecp_message_t *message) {
  return mecp_has_code(message, "D01") || mecp_has_code(message, "D02");
}
static inline bool mecp_is_beacon(const mecp_message_t *message) {
  return mecp_has_code(message, "B01");
}
static inline bool mecp_is_beacon_ack(const mecp_message_t *message) {
  return mecp_has_code(message, "B02");
}
static inline bool mecp_is_beacon_cancel(const mecp_message_t *message) {
  return mecp_has_code(message, "B03");
}

#ifdef __cplusplus
}
#endif

#endif /* MECP_H */
