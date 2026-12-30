/* MECP encoder and decoder. See mecp.h.
 *
 * C has no regex engine, so each pattern of the MECP v1.6.1
 * freetext/patterns.json is matched by hand. Each matcher returns what the
 * regex would (leftmost-first, backtracking included); where backtracking
 * could change the result, its comment says why it can't or how it is done.
 * Text positions are byte offsets into UTF-8. Section references (§) are to
 * MECP v1.6.1.
 */
#include "mecp.h"

#include <string.h>

#define DECODES(level) (MECP_CONVENTIONS >= (level))

#if DECODES(MECP_THROUGH_TIMESTAMP)
#define INT32_LIMIT 2147483647
#endif

static uint32_t byte_value(char byte) {
  return (unsigned char)byte;
}

static bool is_continuation_byte(char byte) {
  return (byte_value(byte) & 0xC0u) == 0x80u;
}

/* The code point at text (text < end) and its byte length. A byte that doesn't
 * start a valid sequence (truncated, overlong, a surrogate or past U+10FFFF)
 * reads as U+FFFD of length 1. */
static size_t utf8_next(const char *text, const char *end, uint32_t *codepoint) {
  uint32_t lead = byte_value(text[0]);
  size_t available = (size_t)(end - text);
  size_t length = 0;
  uint32_t value = 0;

  if (lead < 0x80) {
    *codepoint = lead;
    return 1;
  }
  if ((lead & 0xE0u) == 0xC0u) {
    length = 2;
    value = lead & 0x1Fu;
  } else if ((lead & 0xF0u) == 0xE0u) {
    length = 3;
    value = lead & 0x0Fu;
  } else if ((lead & 0xF8u) == 0xF0u) {
    length = 4;
    value = lead & 0x07u;
  } else {
    *codepoint = 0xFFFD;
    return 1;
  }
  if (length > available) {
    *codepoint = 0xFFFD;
    return 1;
  }
  for (size_t offset = 1; offset < length; offset++) {
    if (!is_continuation_byte(text[offset])) {
      *codepoint = 0xFFFD;
      return 1;
    }
    value = (value << 6u) | (byte_value(text[offset]) & 0x3Fu);
  }
  if ((length == 2 && value < 0x80) || (length == 3 && value < 0x800) || (length == 4 && value < 0x10000) ||
      (value >= 0xD800 && value <= 0xDFFF) || value > 0x10FFFF) {
    *codepoint = 0xFFFD;
    return 1;
  }
  *codepoint = value;
  return length;
}

/* The start of the code point that ends at end (start < end). */
static const char *utf8_previous(const char *start, const char *end) {
  const char *previous = end - 1;
  uint32_t codepoint = 0;
  for (int steps = 0; steps < 3 && previous > start && is_continuation_byte(*previous); steps++)
    previous--;
  return previous + utf8_next(previous, end, &codepoint) == end ? previous : end - 1;
}

/* §6.6 whitespace. */
static bool is_whitespace(uint32_t codepoint) {
  return codepoint == '\t' || codepoint == ' ' || codepoint == 0xA0 || codepoint == 0x1680 ||
         (codepoint >= 0x2000 && codepoint <= 0x200A) || codepoint == 0x202F || codepoint == 0x205F ||
         codepoint == 0x3000;
}

/* Line breaks, which the message pattern keeps out of the freetext (§6.1 Wire). */
static bool is_line_break(uint32_t codepoint) {
  return codepoint == '\n' || codepoint == '\f' || codepoint == '\r' || codepoint == 0x85 ||
         codepoint == 0x2028 || codepoint == 0x2029;
}

#if MECP_ENCODER
/* Never on the wire: line breaks, U+FEFF and whitespace other than a space
 * (§6.1 Wire, Encoders and rule 8). */
static bool is_forbidden(uint32_t codepoint) {
  return is_line_break(codepoint) || codepoint == 0xFEFF || (is_whitespace(codepoint) && codepoint != ' ');
}

#endif
#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
/* Boundary class B, §6.1 rule 4. */
static const struct {
  uint32_t low;
  uint32_t high;
} boundary[] = {
  { 0x0009, 0x000A }, { 0x000C, 0x000D }, { 0x0020, 0x0022 }, { 0x0027, 0x0029 }, { 0x002C, 0x002C },
  { 0x002E, 0x002E }, { 0x003A, 0x003B }, { 0x003F, 0x003F }, { 0x005B, 0x005B }, { 0x005D, 0x005D },
  { 0x007B, 0x007B }, { 0x007D, 0x007D }, { 0x00A0, 0x00A0 }, { 0x00AB, 0x00AB }, { 0x00BB, 0x00BB },
  { 0x060C, 0x060C }, { 0x061B, 0x061B }, { 0x061F, 0x061F }, { 0x06D4, 0x06D4 }, { 0x1680, 0x1680 },
  { 0x2000, 0x200A }, { 0x2013, 0x2014 }, { 0x2018, 0x201D }, { 0x2026, 0x2026 }, { 0x202F, 0x202F },
  { 0x205F, 0x205F }, { 0x3000, 0x3002 }, { 0x300C, 0x3011 }, { 0xFF01, 0xFF01 }, { 0xFF08, 0xFF09 },
  { 0xFF0C, 0xFF0C }, { 0xFF0E, 0xFF0E }, { 0xFF1A, 0xFF1B }, { 0xFF1F, 0xFF1F },
};

static bool is_boundary(uint32_t codepoint) {
  for (size_t range = 0; range < sizeof boundary / sizeof boundary[0]; range++)
    if (codepoint >= boundary[range].low && codepoint <= boundary[range].high) return true;
  return false;
}

#endif
static bool is_digit(char character) {
  return character >= '0' && character <= '9';
}

static bool is_upper(char character) {
  return character >= 'A' && character <= 'Z';
}

#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
static bool is_lower(char character) {
  return character >= 'a' && character <= 'z';
}

#endif
#if DECODES(MECP_THROUGH_LANGUAGE)
static bool is_alpha(char character) {
  return is_upper(character) || is_lower(character);
}

static bool is_alnum(char character) {
  return is_digit(character) || is_alpha(character);
}

/* ASCII-only case folding (§6.1 rule 5). */
static char to_lower(char character) {
  return is_upper(character) ? (char)(character - 'A' + 'a') : character;
}

#endif
#if DECODES(MECP_THROUGH_CALLSIGN)
static char to_upper(char character) {
  return is_lower(character) ? (char)(character - 'a' + 'A') : character;
}

#endif
static bool is_code(const char *text, const char *end) {
  return end - text >= 3 && is_upper(text[0]) && is_digit(text[1]) && is_digit(text[2]);
}

static const char *skip_whitespace(const char *text, const char *end) {
  uint32_t codepoint = 0;
  size_t length = 0;
  while (text < end && (length = utf8_next(text, end, &codepoint), is_whitespace(codepoint)))
    text += length;
  return text;
}

#if DECODES(MECP_THROUGH_TIMESTAMP)
static int32_t clamp_digits(const char *text, const char *end) {
  int64_t value = 0;
  for (; text < end; text++) {
    value = value * 10 + (*text - '0');
    if (value > INT32_LIMIT) return INT32_LIMIT;
  }
  return (int32_t)value;
}

#endif
#if DECODES(MECP_ALL_CONVENTIONS)
static int32_t clamp(int64_t value) {
  return value > INT32_LIMIT ? INT32_LIMIT : (int32_t)value;
}

#endif
typedef struct {
  const char *codes;
  const char *codes_end;
  const char *freetext; /* NULL when there is none */
  const char *end;
} envelope_t;

/* §6.1 Decoders: remove one trailing line ending, then trailing whitespace,
 * and match the message decode pattern. */
static bool parse_envelope(const char *text, size_t length, envelope_t *envelope) {
  const char *end = text + length;
  const char *cursor = NULL;
  const char *next = NULL;
  const char *before_last = NULL;
  uint32_t codepoint = 0;

  if (length >= 2 && end[-2] == '\r' && end[-1] == '\n')
    end -= 2;
  else if (length >= 1 && (end[-1] == '\n' || end[-1] == '\r'))
    end -= 1;
  while (end > text) {
    const char *previous = utf8_previous(text, end);
    utf8_next(previous, end, &codepoint);
    if (!is_whitespace(codepoint)) break;
    end = previous;
  }
  if (end - text < 10 || memcmp(text, "MECP/", 5) != 0 || text[5] < '0' || text[5] > '3' || text[6] != '/' ||
      !is_code(text + 7, end))
    return false;

  /* The code group's (?:\s+CODE)* is greedy; the freetext must start after
   * whitespace. If the last code taken is followed by anything else, the
   * regex gives that code back and the freetext starts with it. */
  envelope->codes = text + 7;
  cursor = envelope->codes + 3;
  while ((next = skip_whitespace(cursor, end)) > cursor && is_code(next, end)) {
    before_last = cursor;
    cursor = next + 3;
  }
  envelope->end = end;
  next = skip_whitespace(cursor, end);
  if (cursor == end) {
    envelope->codes_end = cursor;
    envelope->freetext = NULL;
    return true;
  }
  if (next > cursor) {
    envelope->codes_end = cursor;
    envelope->freetext = next;
  } else if (before_last) {
    envelope->codes_end = before_last;
    envelope->freetext = cursor - 3;
  } else {
    return false;
  }
  for (cursor = envelope->freetext; cursor < end;) {
    cursor += utf8_next(cursor, end, &codepoint);
    if (is_line_break(codepoint)) return false;
  }
  return true;
}

/* The space after the strings in text[], for a string of up to `length`
 * bytes and its NUL; NULL when it doesn't fit. */
static char *string_space(mecp_message_t *message, size_t length) {
  size_t start = 1u + message->text_used;
  return start + length < MECP_TEXT_SIZE ? message->text + start : NULL;
}

/* Keeps the `length` bytes written at string_space() as the string at *offset. */
static void keep_string(mecp_message_t *message, mecp_text_offset_t *offset, size_t length) {
  size_t start = 1u + message->text_used;
  if (length == 0) return;
  message->text[start + length] = '\0';
  *offset = (mecp_text_offset_t)start;
  message->text_used = (mecp_text_offset_t)(message->text_used + length + 1);
}

typedef struct {
  const char *text;
  size_t length;
  bool ends_text; /* false: the freetext was cut, so its end is not `$` */
  bool claimed[MECP_FREETEXT_CAPACITY];
} freetext_t;

#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
typedef struct {
  size_t start;
  size_t end;
} span_t;

typedef struct {
  size_t start; /* the left boundary, when there is one */
  span_t token; /* without boundaries (rule 7) */
  span_t group[2];
  bool has_group2;
} match_t;

/* The byte length of the boundary code point at position, or 0. */
static size_t boundary_length(const freetext_t *freetext, size_t position) {
  uint32_t codepoint = 0;
  size_t length = 0;
  if (position >= freetext->length) return 0;
  length = utf8_next(freetext->text + position, freetext->text + freetext->length, &codepoint);
  return is_boundary(codepoint) ? length : 0;
}

/* (B|$) at position. */
static bool right_boundary(const freetext_t *freetext, size_t position) {
  return position == freetext->length ? freetext->ends_text : boundary_length(freetext, position) > 0;
}

#endif
#if DECODES(MECP_THROUGH_PAX)
/* The character at position with claimed characters read as spaces (rule 6), for the
 * checks that look around a match. */
static char unclaimed(const freetext_t *freetext, size_t position) {
  return freetext->claimed[position] ? ' ' : freetext->text[position];
}

#endif
#if DECODES(MECP_THROUGH_GPS)
static size_t digits(const freetext_t *freetext, size_t position) {
  while (position < freetext->length && is_digit(freetext->text[position]))
    position++;
  return position;
}

#endif
#if DECODES(MECP_THROUGH_PAX)
/* An ASCII case-insensitive match of lowercase `expected` at position; the end, or 0. */
static size_t word(const freetext_t *freetext, size_t position, const char *expected) {
  for (; *expected; expected++, position++)
    if (position >= freetext->length || to_lower(freetext->text[position]) != *expected) return 0;
  return position;
}

#endif
#if DECODES(MECP_THROUGH_GPS)
static size_t optional_space(const freetext_t *freetext, size_t position) {
  return position < freetext->length && freetext->text[position] == ' ' ? position + 1 : position;
}

#endif
#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
static bool set_token(const freetext_t *freetext, match_t *match, span_t group, size_t end) {
  if (!right_boundary(freetext, end)) return false;
  match->group[0] = group;
  match->has_group2 = false;
  match->token.end = end;
  return true;
}

/* Tries a pattern with its token at position. */
typedef bool (*pattern_t)(const freetext_t *freetext, size_t position, match_t *match);

typedef bool (*valid_t)(const freetext_t *freetext, const match_t *match, int kind);

/* ^([a-z][a-z0-9-]{0,31}). Giving characters back leaves [a-z0-9-] next,
 * which is not B. */
static bool app_designator_pattern(const freetext_t *freetext, size_t position, match_t *match) {
  size_t end = position + 1;
  if (position != 0 || position >= freetext->length || !is_lower(freetext->text[position])) return false;
  while (end < freetext->length && end - position < (size_t)MECP_APP_DESIGNATOR_MAX &&
         (is_lower(freetext->text[end]) || is_digit(freetext->text[end]) || freetext->text[end] == '-'))
    end++;
  return set_token(freetext, match, (span_t){ position, end }, end);
}

#endif
#if DECODES(MECP_THROUGH_GPS)
/* [+-]?[0-9]+\.[0-9]+; the end, or 0. A digit run given back leaves a digit
 * next, never what must follow. */
static size_t decimal(const freetext_t *freetext, size_t position) {
  size_t whole = 0;
  size_t end = 0;
  if (position < freetext->length && (freetext->text[position] == '+' || freetext->text[position] == '-'))
    position++;
  whole = digits(freetext, position);
  if (whole == position || whole >= freetext->length || freetext->text[whole] != '.') return 0;
  end = digits(freetext, whole + 1);
  return end == whole + 1 ? 0 : end;
}

/* ([+-]?[0-9]+\.[0-9]+), ?([+-]?[0-9]+\.[0-9]+) */
static bool gps_pattern(const freetext_t *freetext, size_t position, match_t *match) {
  size_t lat_end = decimal(freetext, position);
  size_t lon = 0;
  size_t lon_end = 0;
  if (!lat_end || lat_end >= freetext->length || freetext->text[lat_end] != ',') return false;
  lon = optional_space(freetext, lat_end + 1);
  lon_end = decimal(freetext, lon);
  if (!lon_end || !set_token(freetext, match, (span_t){ position, lat_end }, lon_end)) return false;
  match->group[1] = (span_t){ lon, lon_end };
  match->has_group2 = true;
  return true;
}

#endif
#if DECODES(MECP_THROUGH_TIMESTAMP)
/* @([01]?[0-9]|2[0-3]):?([0-5][0-9]). Backtracking matters: the hour forms
 * are tried in regex order ([01][0-9], [0-9], 2[0-3]), each with the colon
 * taken and then skipped. */
static bool timestamp_pattern(const freetext_t *freetext, size_t position, match_t *match) {
  size_t hours[3] = { 0 };
  size_t hour_count = 0;
  const char *text = freetext->text;
  if (position >= freetext->length || text[position] != '@') return false;
  position++;
  if (position + 1 < freetext->length && (text[position] == '0' || text[position] == '1') &&
      is_digit(text[position + 1]))
    hours[hour_count++] = position + 2;
  if (position < freetext->length && is_digit(text[position])) hours[hour_count++] = position + 1;
  if (position + 1 < freetext->length && text[position] == '2' && text[position + 1] >= '0' &&
      text[position + 1] <= '3')
    hours[hour_count++] = position + 2;
  for (size_t hour = 0; hour < hour_count; hour++) {
    size_t minutes[2] = { 0 };
    size_t minute_count = 0;
    if (hours[hour] < freetext->length && text[hours[hour]] == ':') minutes[minute_count++] = hours[hour] + 1;
    minutes[minute_count++] = hours[hour];
    for (size_t candidate = 0; candidate < minute_count; candidate++) {
      size_t minute = minutes[candidate];
      if (minute + 1 < freetext->length && text[minute] >= '0' && text[minute] <= '5' &&
          is_digit(text[minute + 1]) &&
          set_token(freetext, match, (span_t){ position, hours[hour] }, minute + 2)) {
        match->group[1] = (span_t){ minute, minute + 2 };
        match->has_group2 = true;
        return true;
      }
    }
  }
  return false;
}

#endif
#if DECODES(MECP_THROUGH_LANGUAGE)
/* @([A-Za-z]{2,3}(?:[-_][A-Za-z0-9]{2,8})*). Giving back a letter or a
 * subtag leaves a letter, digit, - or _ next, none of them B. */
static bool language_pattern(const freetext_t *freetext, size_t position, match_t *match) {
  size_t group = 0;
  size_t end = 0;
  if (position >= freetext->length || freetext->text[position] != '@') return false;
  group = end = position + 1;
  while (end < freetext->length && is_alpha(freetext->text[end]) && end - group < 3)
    end++;
  if (end - group < 2) return false;
  while (end < freetext->length && (freetext->text[end] == '-' || freetext->text[end] == '_')) {
    size_t subtag = end + 1;
    size_t subtag_end = subtag;
    while (subtag_end < freetext->length && is_alnum(freetext->text[subtag_end]) && subtag_end - subtag < 8)
      subtag_end++;
    if (subtag_end - subtag < 2) break;
    end = subtag_end;
  }
  return set_token(freetext, match, (span_t){ group, end }, end);
}

#endif
#if DECODES(MECP_THROUGH_CALLSIGN)
/* ~([A-Za-z0-9]+(?:/[A-Za-z0-9]+)*). Giving characters back leaves a letter,
 * digit or / next, none of them B. */
static bool callsign_pattern(const freetext_t *freetext, size_t position, match_t *match) {
  size_t group = 0;
  size_t end = 0;
  if (position >= freetext->length || freetext->text[position] != '~') return false;
  group = end = position + 1;
  while (end < freetext->length && is_alnum(freetext->text[end]))
    end++;
  if (end == group) return false;
  while (end + 1 < freetext->length && freetext->text[end] == '/' && is_alnum(freetext->text[end + 1])) {
    end++;
    while (end < freetext->length && is_alnum(freetext->text[end]))
      end++;
  }
  return set_token(freetext, match, (span_t){ group, end }, end);
}

#endif
#if DECODES(MECP_THROUGH_REFERENCE)
/* #([A-Za-z0-9_-]+) */
static bool reference_pattern(const freetext_t *freetext, size_t position, match_t *match) {
  size_t group = 0;
  size_t end = 0;
  if (position >= freetext->length || freetext->text[position] != '#') return false;
  group = end = position + 1;
  while (end < freetext->length &&
         (is_alnum(freetext->text[end]) || freetext->text[end] == '_' || freetext->text[end] == '-'))
    end++;
  return end > group && set_token(freetext, match, (span_t){ group, end }, end);
}

#endif
#if DECODES(MECP_THROUGH_PAX)
/* 0*([1-9][0-9]*) ?[Pp][Aa][Xx]. 0* must take every zero: [1-9] can't
 * match one. */
static bool pax_pattern(const freetext_t *freetext, size_t position, match_t *match) {
  size_t group = 0;
  size_t group_end = 0;
  size_t end = 0;
  while (position < freetext->length && freetext->text[position] == '0')
    position++;
  if (position >= freetext->length || freetext->text[position] < '1' || freetext->text[position] > '9')
    return false;
  group = position;
  group_end = digits(freetext, position);
  end = word(freetext, optional_space(freetext, group_end), "pax");
  return end && set_token(freetext, match, (span_t){ group, group_end }, end);
}

#endif
#if DECODES(MECP_ALL_CONVENTIONS)
/* (?:[Ee][Tt][Aa] ?)?. Skipping a matched ETA can't help: a digit must follow. */
static size_t optional_eta(const freetext_t *freetext, size_t position) {
  size_t end = word(freetext, position, "eta");
  return end ? optional_space(freetext, end) : position;
}

/* (?:[Ee][Tt][Aa] ?)?([0-9]+) ?<unit>; the end, or 0. */
static size_t unit_value(const freetext_t *freetext, size_t position, const char *unit, match_t *match) {
  size_t group = optional_eta(freetext, position);
  size_t group_end = digits(freetext, group);
  if (group_end == group) return 0;
  match->group[0] = (span_t){ group, group_end };
  match->has_group2 = false;
  return word(freetext, optional_space(freetext, group_end), unit);
}

/* (?:[Ee][Tt][Aa] ?)?([0-9]+) ?[Hh] ?([0-9]+) ?[Mm][Ii][Nn] */
static bool hours_minutes_pattern(const freetext_t *freetext, size_t position, match_t *match) {
  size_t minutes = 0;
  size_t minutes_end = 0;
  size_t end = unit_value(freetext, position, "h", match);
  if (!end) return false;
  minutes = optional_space(freetext, end);
  minutes_end = digits(freetext, minutes);
  if (minutes_end == minutes) return false;
  end = word(freetext, optional_space(freetext, minutes_end), "min");
  if (!end || !right_boundary(freetext, end)) return false;
  match->group[1] = (span_t){ minutes, minutes_end };
  match->has_group2 = true;
  match->token.end = end;
  return true;
}

static bool unit_pattern(const freetext_t *freetext, size_t position, const char *unit, match_t *match) {
  size_t end = unit_value(freetext, position, unit, match);
  if (!end || !right_boundary(freetext, end)) return false;
  match->token.end = end;
  return true;
}

static bool hours_pattern(const freetext_t *freetext, size_t position, match_t *match) {
  return unit_pattern(freetext, position, "h", match);
}

static bool minutes_pattern(const freetext_t *freetext, size_t position, match_t *match) {
  return unit_pattern(freetext, position, "min", match);
}

static bool days_pattern(const freetext_t *freetext, size_t position, match_t *match) {
  return unit_pattern(freetext, position, "d", match);
}

/* ^(?:[Ee][Tt][Aa] ?)?([0-9]+)([.,][0-9]+)?. Backtracking matters: when B
 * doesn't follow the decimal part, the regex drops group 2 and the . or ,
 * (both B) becomes the right boundary. */
static bool bare_number_pattern(const freetext_t *freetext, size_t position, match_t *match) {
  size_t group = 0;
  size_t group_end = 0;
  if (position != 0) return false;
  group = optional_eta(freetext, position);
  group_end = digits(freetext, group);
  if (group_end == group) return false;
  if (group_end < freetext->length &&
      (freetext->text[group_end] == '.' || freetext->text[group_end] == ',')) {
    size_t fraction_end = digits(freetext, group_end + 1);
    if (fraction_end > group_end + 1 &&
        set_token(freetext, match, (span_t){ group, group_end }, fraction_end)) {
      match->group[1] = (span_t){ group_end, fraction_end };
      match->has_group2 = true;
      return true;
    }
  }
  return set_token(freetext, match, (span_t){ group, group_end }, group_end);
}

#endif
#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
/* The leftmost match of (?:^|B)(?:pattern)(B|$) at or after `from` (rule 4).
 * ^ is the start of the freetext only. */
static bool search(const freetext_t *freetext, pattern_t pattern, size_t from, match_t *match) {
  for (size_t position = from;;) {
    size_t length = 0;
    uint32_t codepoint = 0;
    if (position == 0 && pattern(freetext, 0, match)) {
      match->start = match->token.start = 0;
      return true;
    }
    length = boundary_length(freetext, position);
    if (length && pattern(freetext, position + length, match)) {
      match->start = position;
      match->token.start = position + length;
      return true;
    }
    if (position >= freetext->length) return false;
    position += utf8_next(freetext->text + position, freetext->text + freetext->length, &codepoint);
  }
}

static bool overlaps_claim(const freetext_t *freetext, const match_t *match) {
  for (size_t position = match->token.start; position < match->token.end; position++)
    if (freetext->claimed[position]) return true;
  return false;
}

/* Rules 5 and 6: the first match by position whose token is unclaimed and
 * valid. A failed match resumes the search at its token's end. */
static bool first_valid(const freetext_t *freetext, pattern_t pattern, valid_t valid, int kind,
                        match_t *match) {
  size_t from = 0;
  while (search(freetext, pattern, from, match)) {
    if (!overlaps_claim(freetext, match) && (!valid || valid(freetext, match, kind))) return true;
    from = match->token.end;
  }
  return false;
}

static void claim(freetext_t *freetext, const match_t *match) {
  for (size_t position = match->token.start; position < match->token.end; position++)
    freetext->claimed[position] = true;
}

static bool decode(freetext_t *freetext, pattern_t pattern, valid_t valid, match_t *match) {
  if (!first_valid(freetext, pattern, valid, 0, match)) return false;
  claim(freetext, match);
  return true;
}

#endif
#if DECODES(MECP_THROUGH_PAX)
/* Group 1 at position is the fractional part of a decimal: 1.5, 2,5. */
static bool is_decimal_fraction(const freetext_t *freetext, size_t position) {
  return position >= 2 &&
         (unclaimed(freetext, position - 1) == '.' || unclaimed(freetext, position - 1) == ',') &&
         is_digit(unclaimed(freetext, position - 2));
}

/* The number [position, end) is the minute field of an H:MM clock, with or without
 * @: exactly [0-5][0-9], after a colon after a valid hour that doesn't end a
 * longer digit run. */
static bool is_colon_clock_minutes(const freetext_t *freetext, size_t position, size_t end) {
  size_t colon = 0;
  size_t hour_digits = 0;
  if (position < 1 || unclaimed(freetext, position - 1) != ':' || end - position != 2 ||
      unclaimed(freetext, position) > '5')
    return false;
  colon = position - 1;
  while (hour_digits < 3 && hour_digits < colon && is_digit(unclaimed(freetext, colon - hour_digits - 1)))
    hour_digits++;
  if (hour_digits == 1) return true;
  if (hour_digits != 2) return false;
  {
    char tens = unclaimed(freetext, colon - 2);
    char units = unclaimed(freetext, colon - 1);
    return tens == '0' || tens == '1' || (tens == '2' && units <= '3');
  }
}

#endif
#if DECODES(MECP_THROUGH_GPS)
/* Whether the decimal [cursor, end) is within ±limit, compared exactly from
 * its digits (§6.1 GPS coordinates, Additional Validation). */
static bool within(const char *cursor, const char *end, int32_t limit) {
  int32_t whole = 0;
  if (*cursor == '+' || *cursor == '-') cursor++;
  for (; *cursor != '.'; cursor++) {
    whole = whole * 10 + (*cursor - '0');
    if (whole > limit) return false;
  }
  if (whole < limit) return true;
  for (cursor++; cursor < end; cursor++)
    if (*cursor != '0') return false;
  return true;
}

static bool gps_valid(const freetext_t *freetext, const match_t *match, int kind) {
  (void)kind;
  return within(freetext->text + match->group[0].start, freetext->text + match->group[0].end, 90) &&
         within(freetext->text + match->group[1].start, freetext->text + match->group[1].end, 180);
}

#endif
#if DECODES(MECP_THROUGH_CALLSIGN)
static bool callsign_valid(const freetext_t *freetext, const match_t *match, int kind) {
  (void)kind;
  (void)freetext;
  return match->group[0].end - match->group[0].start <= (size_t)MECP_CALLSIGN_MAX;
}

#endif
#if DECODES(MECP_THROUGH_REFERENCE)
/* The normalised reference matches #([a-z0-9]+(?:-[a-z0-9]+)*): it neither
 * starts nor ends with a separator once runs of them are one -. */
static bool reference_valid(const freetext_t *freetext, const match_t *match, int kind) {
  (void)kind;
  char first = freetext->text[match->group[0].start];
  char last = freetext->text[match->group[0].end - 1];
  return first != '-' && first != '_' && last != '-' && last != '_';
}

#endif
#if DECODES(MECP_THROUGH_PAX)
/* The guards read the number with its leading zeros, which start the token. */
static bool pax_valid(const freetext_t *freetext, const match_t *match, int kind) {
  (void)kind;
  return !is_decimal_fraction(freetext, match->token.start) &&
         !is_colon_clock_minutes(freetext, match->token.start, match->group[0].end);
}

#endif
#if DECODES(MECP_ALL_CONVENTIONS)
enum { HOURS_MINUTES, HOURS, MINUTES, DAYS, BARE_NUMBER, DURATION_KINDS };

static const pattern_t duration_patterns[DURATION_KINDS] = {
  hours_minutes_pattern, hours_pattern, minutes_pattern, days_pattern, bare_number_pattern,
};

static int32_t duration_minutes(const freetext_t *freetext, const match_t *match, int kind) {
  int64_t leading =
      clamp_digits(freetext->text + match->group[0].start, freetext->text + match->group[0].end);
  switch (kind) {
  case HOURS_MINUTES:
    return clamp(leading * 60 +
                 clamp_digits(freetext->text + match->group[1].start, freetext->text + match->group[1].end));
  case HOURS:
    return clamp(leading * 60);
  case DAYS:
    return clamp(leading * 1440);
  default:
    return (int32_t)leading;
  }
}

static bool duration_valid(const freetext_t *freetext, const match_t *match, int kind) {
  size_t end = match->group[0].end;
  if (duration_minutes(freetext, match, kind) <= 0) return false;
  if (is_colon_clock_minutes(freetext, match->group[0].start, end)) return false;
  if (kind != BARE_NUMBER) return !is_decimal_fraction(freetext, match->group[0].start);
  if (match->has_group2) return false;
  /* 1.5h is not 1 minute, and 14:30 is a clock, not an ETA. */
  if (end + 1 < freetext->length && (unclaimed(freetext, end) == '.' || unclaimed(freetext, end) == ',') &&
      is_digit(unclaimed(freetext, end + 1)))
    return false;
  return !(end + 2 < freetext->length && unclaimed(freetext, end) == ':' &&
           unclaimed(freetext, end + 1) >= '0' && unclaimed(freetext, end + 1) <= '5' &&
           is_digit(unclaimed(freetext, end + 2)));
}

/* Patterns 1-4: first by position, ties to list order. The bare number only
 * when none of them matches. */
static bool decode_duration(freetext_t *freetext, int32_t *minutes) {
  match_t best = { 0 };
  match_t match = { 0 };
  int best_kind = -1;
  for (int kind = 0; kind < DURATION_KINDS; kind++) {
    if (kind == BARE_NUMBER && best_kind >= 0) break;
    if (first_valid(freetext, duration_patterns[kind], duration_valid, kind, &match) &&
        (best_kind < 0 || match.start < best.start)) {
      best = match;
      best_kind = kind;
    }
  }
  if (best_kind < 0) return false;
  claim(freetext, &best);
  *minutes = duration_minutes(freetext, &best, best_kind);
  return true;
}

#endif
#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
/* Group 1, folded, as the string at *offset. Decoded strings come from
 * different parts of the freetext, so they fit; one that didn't would be
 * left out, with `truncated` set. */
static void copy_group(const freetext_t *freetext, const match_t *match, mecp_message_t *message,
                       mecp_text_offset_t *offset, char (*fold)(char)) {
  size_t length = match->group[0].end - match->group[0].start;
  char *out = string_space(message, length);
  if (!out) {
    message->truncated = true;
    return;
  }
  for (size_t position = 0; position < length; position++)
    out[position] = fold(freetext->text[match->group[0].start + position]);
  keep_string(message, offset, length);
}

static char keep(char character) {
  return character;
}

#endif
#if DECODES(MECP_THROUGH_LANGUAGE)
static char language_fold(char character) {
  return character == '_' ? '-' : to_lower(character);
}

#endif
#if DECODES(MECP_THROUGH_REFERENCE)
static void normalise_reference(const freetext_t *freetext, const match_t *match, mecp_message_t *message) {
  size_t length = 0;
  char *out = string_space(message, match->group[0].end - match->group[0].start);
  if (!out) {
    message->truncated = true;
    return;
  }
  for (size_t position = match->group[0].start; position < match->group[0].end; position++) {
    char character = freetext->text[position];
    if (character == '-' || character == '_') {
      if (length == 0 || out[length - 1] != '-') out[length++] = '-';
    } else {
      out[length++] = to_lower(character);
    }
  }
  keep_string(message, &message->reference_offset, length);
}

#endif
#if DECODES(MECP_THROUGH_GPS)
/* §6.6: the decimal [cursor, end) in microdegrees, rounded half away from zero
 * from its digits. Called on coordinates within ±180, so it fits. */
static int32_t microdegrees(const char *cursor, const char *end) {
  bool negative = *cursor == '-';
  int64_t scaled = 0;
  if (*cursor == '+' || *cursor == '-') cursor++;
  for (; *cursor != '.'; cursor++)
    scaled = scaled * 10 + (*cursor - '0');
  cursor++;
  for (int digit = 0; digit < 6; digit++)
    scaled = scaled * 10 + (cursor < end ? *cursor++ - '0' : 0);
  if (cursor < end && *cursor >= '5') scaled++;
  return (int32_t)(negative ? -scaled : scaled);
}

#endif
/* §6.6 rule 3: unclaimed characters, whitespace runs one space, ends trimmed.
 * An invalid UTF-8 byte is written as U+FFFD (§6.1 Decoders), so the tail
 * can outgrow the freetext; false when it doesn't fit. */
static bool write_tail(const freetext_t *freetext, mecp_message_t *message) {
  size_t free_bytes = MECP_TEXT_SIZE - 1u - message->text_used;
  size_t room = free_bytes < 2 ? 0 : free_bytes - 1;
  char *out = NULL;
  size_t written = 0;
  size_t position = 0;
  bool space = false;
  if (room > MECP_FREETEXT_CAPACITY) room = MECP_FREETEXT_CAPACITY;
  out = string_space(message, room);
  while (out && position < freetext->length) {
    uint32_t codepoint = 0;
    size_t length = utf8_next(freetext->text + position, freetext->text + freetext->length, &codepoint);
    if (!freetext->claimed[position]) {
      if (is_whitespace(codepoint)) {
        space = written > 0;
      } else {
        bool invalid = codepoint == 0xFFFD && length == 1;
        size_t size = invalid ? 3 : length;
        if ((space ? 1u : 0u) + size > room - written) {
          keep_string(message, &message->tail_offset, written);
          return false;
        }
        if (space) out[written++] = ' ';
        space = false;
        memcpy(out + written, invalid ? "\357\277\275" : freetext->text + position, size);
        written += size;
      }
    }
    position += length;
  }
  keep_string(message, &message->tail_offset, written);
  return out != NULL || freetext->length == 0;
}

static void decode_freetext(freetext_t *freetext, bool private_use, bool duration_scope,
                            mecp_message_t *out) {
#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
  match_t match = { 0 };
  if (private_use && decode(freetext, app_designator_pattern, NULL, &match))
    copy_group(freetext, &match, out, &out->app_designator_offset, keep);
#else
  (void)private_use;
#endif
#if DECODES(MECP_THROUGH_GPS)
  if (decode(freetext, gps_pattern, gps_valid, &match)) {
    out->has_gps = true;
    out->lat_e6 = microdegrees(freetext->text + match.group[0].start, freetext->text + match.group[0].end);
    out->lon_e6 = microdegrees(freetext->text + match.group[1].start, freetext->text + match.group[1].end);
  }
#endif
#if DECODES(MECP_THROUGH_TIMESTAMP)
  if (decode(freetext, timestamp_pattern, NULL, &match)) {
    out->has_timestamp = true;
    out->hour = (int)clamp_digits(freetext->text + match.group[0].start, freetext->text + match.group[0].end);
    out->minute =
        (int)clamp_digits(freetext->text + match.group[1].start, freetext->text + match.group[1].end);
  }
#endif
#if DECODES(MECP_THROUGH_LANGUAGE)
  if (decode(freetext, language_pattern, NULL, &match))
    copy_group(freetext, &match, out, &out->language_offset, language_fold);
#endif
#if DECODES(MECP_THROUGH_CALLSIGN)
  if (decode(freetext, callsign_pattern, callsign_valid, &match))
    copy_group(freetext, &match, out, &out->callsign_offset, to_upper);
#endif
#if DECODES(MECP_THROUGH_REFERENCE)
  if (decode(freetext, reference_pattern, reference_valid, &match))
    normalise_reference(freetext, &match, out);
#endif
#if DECODES(MECP_THROUGH_PAX)
  if (decode(freetext, pax_pattern, pax_valid, &match))
    out->pax = clamp_digits(freetext->text + match.group[0].start, freetext->text + match.group[0].end);
#endif
#if DECODES(MECP_ALL_CONVENTIONS)
  if (duration_scope) decode_duration(freetext, &out->duration);
#else
  (void)duration_scope;
#endif
  if (!write_tail(freetext, out)) out->truncated = true;
}

bool mecp_is_message(const char *text, size_t length) {
  envelope_t envelope = { 0 };
  return parse_envelope(text, length, &envelope);
}

bool mecp_decode(const char *text, size_t length, mecp_message_t *message) {
  envelope_t envelope = { 0 };
  bool private_use = false;
  bool duration_scope = false;
  const char *code = NULL;

  memset(message, 0, sizeof *message);
  if (!parse_envelope(text, length, &envelope)) return false;
  message->severity = (mecp_severity_t)(text[5] - '0');
  for (code = envelope.codes; code < envelope.codes_end;
       code = skip_whitespace(code + 3, envelope.codes_end)) {
    private_use = private_use || code[0] == 'U';
    duration_scope = duration_scope || memcmp(code, "R03", 3) == 0;
    if (message->code_count == MECP_CODE_CAPACITY) {
      message->truncated = true;
      continue;
    }
    memcpy(message->codes[message->code_count++], code, 3);
  }
  if (envelope.freetext) {
    freetext_t freetext = { 0 };
    freetext.text = envelope.freetext;
    freetext.length = (size_t)(envelope.end - envelope.freetext);
    freetext.ends_text = freetext.length <= MECP_FREETEXT_CAPACITY;
    if (!freetext.ends_text) {
      freetext.length = MECP_FREETEXT_CAPACITY;
      while (freetext.length > 0 && is_continuation_byte(freetext.text[freetext.length]))
        freetext.length--;
      message->truncated = true;
    }
    decode_freetext(&freetext, private_use, duration_scope, message);
  }
  return true;
}

#if MECP_ENCODER
typedef struct {
  char *buffer;
  size_t capacity; /* bytes, without the NUL */
  size_t length;
  bool overflow;
} writer_t;

static void put(writer_t *writer, const char *bytes, size_t length) {
  if (writer->overflow || length > writer->capacity - writer->length) {
    writer->overflow = true;
    return;
  }
  memcpy(writer->buffer + writer->length, bytes, length);
  writer->length += length;
}

static void put_number(writer_t *writer, uint32_t value) {
  char digits_out[10] = { 0 };
  size_t count = 0;
  do {
    digits_out[sizeof digits_out - ++count] = (char)('0' + value % 10);
    value /= 10;
  } while (value);
  put(writer, digits_out + sizeof digits_out - count, count);
}

/* Every string field of `message`, for moving them when one is removed. */
static size_t string_fields(mecp_message_t *message, mecp_text_offset_t *fields[MECP_STRING_FIELDS]) {
  size_t count = 0;
#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
  fields[count++] = &message->app_designator_offset;
#endif
#if DECODES(MECP_THROUGH_LANGUAGE)
  fields[count++] = &message->language_offset;
#endif
#if DECODES(MECP_THROUGH_CALLSIGN)
  fields[count++] = &message->callsign_offset;
#endif
#if DECODES(MECP_THROUGH_REFERENCE)
  fields[count++] = &message->reference_offset;
#endif
  fields[count++] = &message->tail_offset;
  return count;
}

/* Removes the `size` bytes of the string at *offset, NUL included, and moves
 * the strings after it down. */
static void remove_string(mecp_message_t *message, mecp_text_offset_t *offset, size_t size) {
  mecp_text_offset_t *fields[MECP_STRING_FIELDS] = { NULL };
  size_t count = string_fields(message, fields);
  size_t start = *offset;
  size_t end = 1u + message->text_used;
  if (size == 0) return;
  memmove(message->text + start, message->text + start + size, end - start - size);
  for (size_t field = 0; field < count; field++)
    if (*fields[field] > start) *fields[field] = (mecp_text_offset_t)(*fields[field] - size);
  message->text_used = (mecp_text_offset_t)(message->text_used - size);
  *offset = 0;
}

static bool set_string(mecp_message_t *message, mecp_text_offset_t *offset, const char *text) {
  size_t length = strlen(text);
  size_t old_size = *offset ? strlen(message->text + *offset) + 1 : 0;
  size_t free_bytes = MECP_TEXT_SIZE - 1u - message->text_used + old_size;
  if (length > 0 && length + 1 > free_bytes) return false;
  remove_string(message, offset, old_size);
  if (length > 0) {
    memcpy(string_space(message, length), text, length);
    keep_string(message, offset, length);
  }
  return true;
}

#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
bool mecp_set_app_designator(mecp_message_t *message, const char *text) {
  return set_string(message, &message->app_designator_offset, text);
}
#endif
#if DECODES(MECP_THROUGH_LANGUAGE)
bool mecp_set_language(mecp_message_t *message, const char *text) {
  return set_string(message, &message->language_offset, text);
}
#endif
#if DECODES(MECP_THROUGH_CALLSIGN)
bool mecp_set_callsign(mecp_message_t *message, const char *text) {
  return set_string(message, &message->callsign_offset, text);
}
#endif
#if DECODES(MECP_THROUGH_REFERENCE)
bool mecp_set_reference(mecp_message_t *message, const char *text) {
  return set_string(message, &message->reference_offset, text);
}
#endif
bool mecp_set_tail(mecp_message_t *message, const char *text) {
  return set_string(message, &message->tail_offset, text);
}

/* The string at `offset`, or NULL when text[] holds no string there: the
 * offsets of a caller's struct are checked before they are read. */
static const char *string_at(const mecp_message_t *message, size_t offset) {
  if (message->text[0] != '\0' || offset >= MECP_TEXT_SIZE ||
      !memchr(message->text + offset, '\0', MECP_TEXT_SIZE - offset))
    return NULL;
  return message->text + offset;
}

/* The string at `offset` is empty or, when `encodes` is given, matches it. */
static bool string_encodes(const mecp_message_t *message, size_t offset,
                           bool (*encodes)(const char *text, size_t length)) {
  const char *text = string_at(message, offset);
  return text && (!text[0] || !encodes || encodes(text, strlen(text)));
}

#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
/* [a-z][a-z0-9-]{0,31} */
static bool app_designator_encodes(const char *text, size_t length) {
  if (length < 1 || length > MECP_APP_DESIGNATOR_MAX || !is_lower(text[0])) return false;
  for (size_t position = 1; position < length; position++)
    if (!is_lower(text[position]) && !is_digit(text[position]) && text[position] != '-') return false;
  return true;
}
#endif

#if DECODES(MECP_THROUGH_GPS)
/* §6.6: no +, no leading zeros, trailing fractional zeros dropped with one
 * kept, no - on zero. */
static void put_coordinate(writer_t *writer, int32_t microdegrees_value) {
  uint32_t magnitude =
      microdegrees_value < 0 ? 0u - (uint32_t)microdegrees_value : (uint32_t)microdegrees_value;
  uint32_t fraction = magnitude % 1000000;
  char fraction_digits[6] = { 0 };
  size_t kept = 6;
  if (microdegrees_value < 0) put(writer, "-", 1);
  put_number(writer, magnitude / 1000000);
  put(writer, ".", 1);
  for (size_t digit = 6; digit-- > 0; fraction /= 10)
    fraction_digits[digit] = (char)('0' + fraction % 10);
  while (kept > 1 && fraction_digits[kept - 1] == '0')
    kept--;
  put(writer, fraction_digits, kept);
}
#endif

#if DECODES(MECP_THROUGH_TIMESTAMP)
static void put_two_digits(writer_t *writer, int value) {
  char pair[2] = { 0 };
  pair[0] = (char)('0' + value / 10);
  pair[1] = (char)('0' + value % 10);
  put(writer, pair, 2);
}
#endif

#if DECODES(MECP_THROUGH_LANGUAGE)
/* [a-z]{2,3}(?:-[a-z0-9]{2,8})* */
static bool language_encodes(const char *text, size_t length) {
  size_t position = 0;
  size_t run = 0;
  while (position < length && is_lower(text[position]))
    position++;
  if (position < 2 || position > 3) return false;
  while (position < length) {
    if (text[position++] != '-') return false;
    for (run = 0; position < length && (is_lower(text[position]) || is_digit(text[position])); position++)
      run++;
    if (run < 2 || run > 8) return false;
  }
  return true;
}
#endif

#if DECODES(MECP_THROUGH_CALLSIGN)
/* [<class>]+(?:<separator>[<class>]+)*, where is_class() is the class. */
static bool separated_runs(const char *text, size_t length, char separator, bool (*is_class)(char)) {
  if (length == 0 || text[0] == separator || text[length - 1] == separator) return false;
  for (size_t position = 0; position < length; position++)
    if (text[position] == separator ? text[position + 1] == separator : !is_class(text[position]))
      return false;
  return true;
}

static bool is_upper_or_digit(char character) {
  return is_upper(character) || is_digit(character);
}

/* [A-Z0-9]+(?:/[A-Z0-9]+)*, at most MECP_CALLSIGN_MAX bytes */
static bool callsign_encodes(const char *text, size_t length) {
  return length <= MECP_CALLSIGN_MAX && separated_runs(text, length, '/', is_upper_or_digit);
}
#endif

#if DECODES(MECP_THROUGH_REFERENCE)
static bool is_lower_or_digit(char character) {
  return is_lower(character) || is_digit(character);
}

/* [a-z0-9]+(?:-[a-z0-9]+)* */
static bool reference_encodes(const char *text, size_t length) {
  return separated_runs(text, length, '-', is_lower_or_digit);
}
#endif

#if DECODES(MECP_ALL_CONVENTIONS)
static void put_duration(writer_t *writer, int32_t minutes) {
  uint32_t value = (uint32_t)minutes;
  if (value % 1440 == 0) {
    put_number(writer, value / 1440);
    put(writer, "d", 1);
  } else if (value < 60) {
    put_number(writer, value);
    put(writer, "min", 3);
  } else {
    put_number(writer, value / 60);
    put(writer, "h", 1);
    if (value % 60) {
      put_number(writer, value % 60);
      put(writer, "min", 3);
    }
  }
}
#endif

/* Each field within its encoding pattern (§6.1), and each string field a
 * string in text[]. */
static bool fields_encode(const mecp_message_t *message) {
  bool valid = (unsigned)message->severity <= MECP_ROUTINE && message->code_count >= 1 &&
               message->code_count <= MECP_CODE_CAPACITY &&
               string_encodes(message, message->tail_offset, NULL);
  for (size_t index = 0; valid && index < message->code_count; index++)
    valid = is_code(message->codes[index], message->codes[index] + 3);
#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
  valid = valid && string_encodes(message, message->app_designator_offset, app_designator_encodes);
#endif
#if DECODES(MECP_THROUGH_GPS)
  valid = valid && (!message->has_gps || (message->lat_e6 >= -90000000 && message->lat_e6 <= 90000000 &&
                                          message->lon_e6 >= -180000000 && message->lon_e6 <= 180000000));
#endif
#if DECODES(MECP_THROUGH_TIMESTAMP)
  valid = valid && (!message->has_timestamp || (message->hour >= 0 && message->hour <= 23 &&
                                                message->minute >= 0 && message->minute <= 59));
#endif
#if DECODES(MECP_THROUGH_LANGUAGE)
  valid = valid && string_encodes(message, message->language_offset, language_encodes);
#endif
#if DECODES(MECP_THROUGH_CALLSIGN)
  valid = valid && string_encodes(message, message->callsign_offset, callsign_encodes);
#endif
#if DECODES(MECP_THROUGH_REFERENCE)
  valid = valid && string_encodes(message, message->reference_offset, reference_encodes);
#endif
#if DECODES(MECP_THROUGH_PAX)
  valid = valid && message->pax >= 0;
#endif
#if DECODES(MECP_ALL_CONVENTIONS)
  valid = valid && message->duration >= 0;
#endif
  return valid;
}

static int compare_codes(const char *left, const char *right) {
  return memcmp(left, right, 3);
}

/* Writes a string field with its prefix, when it is set. */
static void put_field(writer_t *writer, const char *prefix, const char *field) {
  if (!field[0]) return;
  put(writer, prefix, strlen(prefix));
  put(writer, field, strlen(field));
}

/* The message in canonical order, checked against the encoding patterns. */
static mecp_encode_result_t assemble(const mecp_message_t *message, writer_t *writer) {
  size_t order[MECP_CODE_CAPACITY] = { 0 };

  if (!fields_encode(message)) return MECP_INVALID_FIELD;
  for (size_t index = 0; index < message->code_count; index++) {
    size_t slot = index;
    for (; slot > 0 && compare_codes(message->codes[order[slot - 1]], message->codes[index]) > 0; slot--)
      order[slot] = order[slot - 1];
    order[slot] = index;
  }
  put(writer, "MECP/", 5);
  put_number(writer, (uint32_t)message->severity);
  put(writer, "/", 1);
  for (size_t index = 0; index < message->code_count; index++) {
    if (index) put(writer, " ", 1);
    put(writer, message->codes[order[index]], 3);
  }
#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
  put_field(writer, " ", mecp_app_designator(message));
#endif
#if DECODES(MECP_THROUGH_GPS)
  if (message->has_gps) {
    put(writer, " ", 1);
    put_coordinate(writer, message->lat_e6);
    put(writer, ",", 1);
    put_coordinate(writer, message->lon_e6);
  }
#endif
#if DECODES(MECP_THROUGH_TIMESTAMP)
  if (message->has_timestamp) {
    put(writer, " @", 2);
    put_two_digits(writer, message->hour);
    put_two_digits(writer, message->minute);
  }
#endif
#if DECODES(MECP_THROUGH_LANGUAGE)
  put_field(writer, " @", mecp_language(message));
#endif
#if DECODES(MECP_THROUGH_CALLSIGN)
  put_field(writer, " ~", mecp_callsign(message));
#endif
#if DECODES(MECP_THROUGH_REFERENCE)
  put_field(writer, " #", mecp_reference(message));
#endif
#if DECODES(MECP_THROUGH_PAX)
  if (message->pax) {
    put(writer, " ", 1);
    put_number(writer, (uint32_t)message->pax);
    put(writer, "pax", 3);
  }
#endif
#if DECODES(MECP_ALL_CONVENTIONS)
  if (message->duration) {
    put(writer, " ", 1);
    put_duration(writer, message->duration);
  }
#endif
  put_field(writer, " ", mecp_tail(message));
  if (writer->overflow) return MECP_TOO_LONG;
  for (const char *cursor = writer->buffer, *end = writer->buffer + writer->length; cursor < end;) {
    uint32_t codepoint = 0;
    cursor += utf8_next(cursor, end, &codepoint);
    if (is_forbidden(codepoint)) return MECP_FORBIDDEN_CHARACTER;
  }
  return MECP_ENCODED;
}

#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
/* A given string field is empty or decoded unchanged. */
#define SAME_FIELD(field) (!mecp_##field(given)[0] || strcmp(mecp_##field(given), mecp_##field(decoded)) == 0)
#endif

static bool decodes_as_given(const mecp_message_t *given, const mecp_message_t *decoded) {
  bool same = true;
  (void)given;
  (void)decoded;
#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
  same = same && SAME_FIELD(app_designator);
#endif
#if DECODES(MECP_THROUGH_GPS)
  same = same && (!given->has_gps ||
                  (decoded->has_gps && given->lat_e6 == decoded->lat_e6 && given->lon_e6 == decoded->lon_e6));
#endif
#if DECODES(MECP_THROUGH_TIMESTAMP)
  same = same && (!given->has_timestamp || (decoded->has_timestamp && given->hour == decoded->hour &&
                                            given->minute == decoded->minute));
#endif
#if DECODES(MECP_THROUGH_LANGUAGE)
  same = same && SAME_FIELD(language);
#endif
#if DECODES(MECP_THROUGH_CALLSIGN)
  same = same && SAME_FIELD(callsign);
#endif
#if DECODES(MECP_THROUGH_REFERENCE)
  same = same && SAME_FIELD(reference);
#endif
#if DECODES(MECP_THROUGH_PAX)
  same = same && (!given->pax || given->pax == decoded->pax);
#endif
#if DECODES(MECP_ALL_CONVENTIONS)
  same = same && (!given->duration || given->duration == decoded->duration);
#endif
  return same;
}

/* Assembles `message` in `buffer`, decodes that, refuses a field that
 * doesn't decode as given, then assembles the decoded message over it: a
 * convention written in the tail is then encoded as that convention. */
mecp_encode_result_t mecp_encode(const mecp_message_t *message, char *buffer, size_t buffer_size) {
  writer_t out = { buffer, 0, 0, false };
  mecp_message_t decoded = { 0 };
  mecp_encode_result_t result = MECP_TOO_LONG;

  if (buffer_size == 0) return MECP_TOO_LONG;
  out.capacity = buffer_size - 1 < MECP_MAX_BYTES ? buffer_size - 1 : MECP_MAX_BYTES;
  if (!message->truncated) result = assemble(message, &out);
  if (result == MECP_ENCODED) {
    if (!mecp_decode(buffer, out.length, &decoded) || !decodes_as_given(message, &decoded)) {
      result = MECP_INVALID_FIELD;
    } else if (decoded.truncated) {
      result = MECP_TOO_LONG;
    } else {
      out.length = 0;
      result = assemble(&decoded, &out);
    }
  }
  buffer[result == MECP_ENCODED ? out.length : 0] = '\0';
  return result;
}
#endif

bool mecp_has_code(const mecp_message_t *message, const char *code) {
  for (size_t index = 0; index < message->code_count; index++)
    if (strcmp(message->codes[index], code) == 0) return true;
  return false;
}
