/* MECP encoder and decoder. See mecp.h.
 *
 * The library uses no regex engine, so each pattern of the MECP v1.6.1
 * freetext/patterns.json is matched by hand. Each matcher returns what the
 * regex would (leftmost-first, backtracking included); where backtracking
 * could change the result, its comment says why it can't or how it is done.
 * Text positions are byte offsets into UTF-8. Section references (§) are to
 * MECP v1.6.1.
 */
#include "mecp.h"

#include <bitset>
#include <string.h>

#define DECODES(level) (MECP_CONVENTIONS >= (level))

namespace mecp {
inline namespace MECP_LAYOUT {

namespace {

#if DECODES(MECP_THROUGH_TIMESTAMP)
constexpr int32_t int32_limit = 2147483647;
#endif

uint32_t byte_value(char byte) {
  return static_cast<unsigned char>(byte);
}

bool is_continuation_byte(char byte) {
  return (byte_value(byte) & 0xC0u) == 0x80u;
}

/* The code point at text (text < end) and its byte length. A byte that doesn't
 * start a valid sequence (truncated, overlong, a surrogate or past U+10FFFF)
 * reads as U+FFFD of length 1. */
size_t utf8_next(const char *text, const char *end, uint32_t &codepoint) {
  uint32_t lead = byte_value(text[0]);
  size_t available = static_cast<size_t>(end - text);
  size_t length = 0;
  uint32_t value = 0;

  if (lead < 0x80) {
    codepoint = lead;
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
    codepoint = 0xFFFD;
    return 1;
  }
  if (length > available) {
    codepoint = 0xFFFD;
    return 1;
  }
  for (size_t offset = 1; offset < length; offset++) {
    if (!is_continuation_byte(text[offset])) {
      codepoint = 0xFFFD;
      return 1;
    }
    value = (value << 6u) | (byte_value(text[offset]) & 0x3Fu);
  }
  if ((length == 2 && value < 0x80) || (length == 3 && value < 0x800) || (length == 4 && value < 0x10000) ||
      (value >= 0xD800 && value <= 0xDFFF) || value > 0x10FFFF) {
    codepoint = 0xFFFD;
    return 1;
  }
  codepoint = value;
  return length;
}

/* The start of the code point that ends at end (start < end). */
const char *utf8_previous(const char *start, const char *end) {
  const char *previous = end - 1;
  uint32_t codepoint = 0;
  for (int steps = 0; steps < 3 && previous > start && is_continuation_byte(*previous); steps++)
    previous--;
  return previous + utf8_next(previous, end, codepoint) == end ? previous : end - 1;
}

/* §6.6 whitespace. */
bool is_whitespace(uint32_t codepoint) {
  return codepoint == '\t' || codepoint == ' ' || codepoint == 0xA0 || codepoint == 0x1680 ||
         (codepoint >= 0x2000 && codepoint <= 0x200A) || codepoint == 0x202F || codepoint == 0x205F ||
         codepoint == 0x3000;
}

/* Line breaks, which the message pattern keeps out of the freetext (§6.1 Wire). */
bool is_line_break(uint32_t codepoint) {
  return codepoint == '\n' || codepoint == '\f' || codepoint == '\r' || codepoint == 0x85 ||
         codepoint == 0x2028 || codepoint == 0x2029;
}

#if MECP_ENCODER
/* Never on the wire: line breaks, U+FEFF and whitespace other than a space
 * (§6.1 Wire, Encoders and rule 8). */
bool is_forbidden(uint32_t codepoint) {
  return is_line_break(codepoint) || codepoint == 0xFEFF || (is_whitespace(codepoint) && codepoint != ' ');
}

#endif
#if MECP_ENCODER || DECODES(MECP_THROUGH_APP_DESIGNATOR)
struct CodepointRange {
  uint32_t low;
  uint32_t high;
};

template <size_t count> bool in_ranges(uint32_t codepoint, const CodepointRange (&ranges)[count]) {
  for (const CodepointRange &range : ranges)
    if (codepoint >= range.low && codepoint <= range.high) return true;
  return false;
}

#endif
#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
/* Boundary class B, §6.1 rule 4. */
constexpr CodepointRange boundary[] = {
  { 0x0009, 0x000A }, { 0x000C, 0x000D }, { 0x0020, 0x0022 }, { 0x0027, 0x0029 }, { 0x002C, 0x002C },
  { 0x002E, 0x002E }, { 0x003A, 0x003B }, { 0x003F, 0x003F }, { 0x005B, 0x005B }, { 0x005D, 0x005D },
  { 0x007B, 0x007B }, { 0x007D, 0x007D }, { 0x00A0, 0x00A0 }, { 0x00AB, 0x00AB }, { 0x00BB, 0x00BB },
  { 0x060C, 0x060C }, { 0x061B, 0x061B }, { 0x061F, 0x061F }, { 0x06D4, 0x06D4 }, { 0x1680, 0x1680 },
  { 0x2000, 0x200A }, { 0x2013, 0x2014 }, { 0x2018, 0x201D }, { 0x2026, 0x2026 }, { 0x202F, 0x202F },
  { 0x205F, 0x205F }, { 0x3000, 0x3002 }, { 0x300C, 0x3011 }, { 0xFF01, 0xFF01 }, { 0xFF08, 0xFF09 },
  { 0xFF0C, 0xFF0C }, { 0xFF0E, 0xFF0E }, { 0xFF1A, 0xFF1B }, { 0xFF1F, 0xFF1F },
};

bool is_boundary(uint32_t codepoint) {
  return in_ranges(codepoint, boundary);
}

#endif
bool is_digit(char character) {
  return character >= '0' && character <= '9';
}

bool is_upper(char character) {
  return character >= 'A' && character <= 'Z';
}

#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
bool is_lower(char character) {
  return character >= 'a' && character <= 'z';
}

#endif
#if DECODES(MECP_THROUGH_LANGUAGE)
bool is_alpha(char character) {
  return is_upper(character) || is_lower(character);
}

bool is_alnum(char character) {
  return is_digit(character) || is_alpha(character);
}

/* ASCII-only case folding (§6.1 rule 5). */
char to_lower(char character) {
  return is_upper(character) ? static_cast<char>(character - 'A' + 'a') : character;
}

#endif
#if DECODES(MECP_THROUGH_CALLSIGN)
char to_upper(char character) {
  return is_lower(character) ? static_cast<char>(character - 'a' + 'A') : character;
}

#endif
bool is_code(const char *text, const char *end) {
  return end - text >= 3 && is_upper(text[0]) && is_digit(text[1]) && is_digit(text[2]);
}

/* `text` starts with a code. */
Code to_code(const char *text) {
  return { text[0], static_cast<uint8_t>((text[1] - '0') * 10 + (text[2] - '0')) };
}

/* Whether `text` is exactly one code, stored in `code`. */
bool parse_code(const char *text, Code &code) {
  if (strlen(text) != 3 || !is_code(text, text + 3)) return false;
  code = to_code(text);
  return true;
}

const char *skip_whitespace(const char *text, const char *end) {
  uint32_t codepoint = 0;
  size_t length = 0;
  while (text < end && (length = utf8_next(text, end, codepoint), is_whitespace(codepoint)))
    text += length;
  return text;
}

/* The end of [start, end) without its trailing whitespace. */
const char *trim_trailing_whitespace(const char *start, const char *end) {
  uint32_t codepoint = 0;
  while (end > start) {
    const char *previous = utf8_previous(start, end);
    utf8_next(previous, end, codepoint);
    if (!is_whitespace(codepoint)) break;
    end = previous;
  }
  return end;
}

#if DECODES(MECP_THROUGH_TIMESTAMP)
int32_t clamp_digits(const char *text, const char *end) {
  int64_t value = 0;
  for (; text < end; text++) {
    value = value * 10 + (*text - '0');
    if (value > int32_limit) return int32_limit;
  }
  return static_cast<int32_t>(value);
}

#endif
#if DECODES(MECP_ALL_CONVENTIONS)
int32_t clamp(int64_t value) {
  return value > int32_limit ? int32_limit : static_cast<int32_t>(value);
}

#endif
struct Envelope {
  const char *codes = nullptr;
  const char *codes_end = nullptr;
  const char *freetext = nullptr; /* nullptr when there is none */
  const char *end = nullptr;
};

/* §6.1 Decoders: remove one trailing line ending, then trailing whitespace,
 * and match the message decode pattern. */
bool parse_envelope(const char *text, size_t length, Envelope &envelope) {
  const char *end = text + length;
  const char *cursor = nullptr;
  const char *next = nullptr;
  const char *before_last = nullptr;
  uint32_t codepoint = 0;

  if (length >= 2 && end[-2] == '\r' && end[-1] == '\n')
    end -= 2;
  else if (length >= 1 && (end[-1] == '\n' || end[-1] == '\r'))
    end -= 1;
  end = trim_trailing_whitespace(text, end);
  if (end - text < 10 || memcmp(text, "MECP/", 5) != 0 || text[5] < '0' || text[5] > '3' || text[6] != '/' ||
      !is_code(text + 7, end))
    return false;

  /* The code group's (?:\s+CODE)* is greedy; the freetext must start after
   * whitespace. If the last code taken is followed by anything else, the
   * regex gives that code back and the freetext starts with it. */
  envelope.codes = text + 7;
  cursor = envelope.codes + 3;
  while ((next = skip_whitespace(cursor, end)) > cursor && is_code(next, end)) {
    before_last = cursor;
    cursor = next + 3;
  }
  envelope.end = end;
  next = skip_whitespace(cursor, end);
  if (cursor == end) {
    envelope.codes_end = cursor;
    envelope.freetext = nullptr;
    return true;
  }
  if (next > cursor) {
    envelope.codes_end = cursor;
    envelope.freetext = next;
  } else if (before_last) {
    envelope.codes_end = before_last;
    envelope.freetext = cursor - 3;
  } else {
    return false;
  }
  for (cursor = envelope.freetext; cursor < end;) {
    cursor += utf8_next(cursor, end, codepoint);
    if (is_line_break(codepoint)) return false;
  }
  return true;
}

struct Freetext {
  const char *text = nullptr;
  size_t length = 0;
  bool ends_text = false; /* false: the freetext was cut, so its end is not `$` */
  std::bitset<freetext_capacity> claimed{};
};

#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
struct Span {
  size_t start;
  size_t end;
};

struct Match {
  size_t start = 0; /* the left boundary, when there is one */
  Span token = {};  /* without boundaries (rule 7) */
  Span group[2] = {};
  bool has_group2 = false;
};

/* The byte length of the boundary code point at position, or 0. */
size_t boundary_length(const Freetext &freetext, size_t position) {
  uint32_t codepoint = 0;
  size_t length = 0;
  if (position >= freetext.length) return 0;
  length = utf8_next(freetext.text + position, freetext.text + freetext.length, codepoint);
  return is_boundary(codepoint) ? length : 0;
}

/* (B|$) at position. */
bool right_boundary(const Freetext &freetext, size_t position) {
  return position == freetext.length ? freetext.ends_text : boundary_length(freetext, position) > 0;
}

#endif
#if DECODES(MECP_THROUGH_PAX)
/* The character at position with claimed characters read as spaces (rule 6), for the
 * checks that look around a match. */
char unclaimed(const Freetext &freetext, size_t position) {
  return freetext.claimed[position] ? ' ' : freetext.text[position];
}

#endif
#if DECODES(MECP_THROUGH_GPS)
size_t digits(const Freetext &freetext, size_t position) {
  while (position < freetext.length && is_digit(freetext.text[position]))
    position++;
  return position;
}

#endif
#if DECODES(MECP_THROUGH_PAX)
/* An ASCII case-insensitive match of lowercase `expected` at position; the end, or 0. */
size_t word(const Freetext &freetext, size_t position, const char *expected) {
  for (; *expected; expected++, position++)
    if (position >= freetext.length || to_lower(freetext.text[position]) != *expected) return 0;
  return position;
}

#endif
#if DECODES(MECP_THROUGH_GPS)
size_t optional_space(const Freetext &freetext, size_t position) {
  return position < freetext.length && freetext.text[position] == ' ' ? position + 1 : position;
}

#endif
#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
bool set_token(const Freetext &freetext, Match &match, Span group, size_t end) {
  if (!right_boundary(freetext, end)) return false;
  match.group[0] = group;
  match.has_group2 = false;
  match.token.end = end;
  return true;
}

/* Tries a pattern with its token at position. */
using Pattern = bool (*)(const Freetext &freetext, size_t position, Match &match);

/* `kind` is the duration pattern, for the duration's validity check. */
using Valid = bool (*)(const Freetext &freetext, const Match &match, int kind);

/* ^([a-z][a-z0-9-]{0,31}). Giving characters back leaves [a-z0-9-] next,
 * which is not B. */
bool app_designator_pattern(const Freetext &freetext, size_t position, Match &match) {
  size_t end = position + 1;
  if (position != 0 || position >= freetext.length || !is_lower(freetext.text[position])) return false;
  while (end < freetext.length && end - position < app_designator_max &&
         (is_lower(freetext.text[end]) || is_digit(freetext.text[end]) || freetext.text[end] == '-'))
    end++;
  return set_token(freetext, match, Span{ position, end }, end);
}

#endif
#if DECODES(MECP_THROUGH_GPS)
/* [+-]?[0-9]+\.[0-9]+; the end, or 0. A digit run given back leaves a digit
 * next, never what must follow. */
size_t decimal(const Freetext &freetext, size_t position) {
  size_t whole = 0;
  size_t end = 0;
  if (position < freetext.length && (freetext.text[position] == '+' || freetext.text[position] == '-'))
    position++;
  whole = digits(freetext, position);
  if (whole == position || whole >= freetext.length || freetext.text[whole] != '.') return 0;
  end = digits(freetext, whole + 1);
  return end == whole + 1 ? 0 : end;
}

/* ([+-]?[0-9]+\.[0-9]+), ?([+-]?[0-9]+\.[0-9]+) */
bool gps_pattern(const Freetext &freetext, size_t position, Match &match) {
  size_t lat_end = decimal(freetext, position);
  size_t lon = 0;
  size_t lon_end = 0;
  if (!lat_end || lat_end >= freetext.length || freetext.text[lat_end] != ',') return false;
  lon = optional_space(freetext, lat_end + 1);
  lon_end = decimal(freetext, lon);
  if (!lon_end || !set_token(freetext, match, Span{ position, lat_end }, lon_end)) return false;
  match.group[1] = Span{ lon, lon_end };
  match.has_group2 = true;
  return true;
}

#endif
#if DECODES(MECP_THROUGH_TIMESTAMP)
/* @([01]?[0-9]|2[0-3]):?([0-5][0-9]). Backtracking matters: the hour forms
 * are tried in regex order ([01][0-9], [0-9], 2[0-3]), each with the colon
 * taken and then skipped. */
bool timestamp_pattern(const Freetext &freetext, size_t position, Match &match) {
  size_t hours[3] = {};
  size_t hour_count = 0;
  const char *text = freetext.text;
  if (position >= freetext.length || text[position] != '@') return false;
  position++;
  if (position + 1 < freetext.length && (text[position] == '0' || text[position] == '1') &&
      is_digit(text[position + 1]))
    hours[hour_count++] = position + 2;
  if (position < freetext.length && is_digit(text[position])) hours[hour_count++] = position + 1;
  if (position + 1 < freetext.length && text[position] == '2' && text[position + 1] >= '0' &&
      text[position + 1] <= '3')
    hours[hour_count++] = position + 2;
  for (size_t hour = 0; hour < hour_count; hour++) {
    size_t minutes[2] = {};
    size_t minute_count = 0;
    if (hours[hour] < freetext.length && text[hours[hour]] == ':') minutes[minute_count++] = hours[hour] + 1;
    minutes[minute_count++] = hours[hour];
    for (size_t candidate = 0; candidate < minute_count; candidate++) {
      size_t minute = minutes[candidate];
      if (minute + 1 < freetext.length && text[minute] >= '0' && text[minute] <= '5' &&
          is_digit(text[minute + 1]) &&
          set_token(freetext, match, Span{ position, hours[hour] }, minute + 2)) {
        match.group[1] = Span{ minute, minute + 2 };
        match.has_group2 = true;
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
bool language_pattern(const Freetext &freetext, size_t position, Match &match) {
  size_t group = 0;
  size_t end = 0;
  if (position >= freetext.length || freetext.text[position] != '@') return false;
  group = end = position + 1;
  while (end < freetext.length && is_alpha(freetext.text[end]) && end - group < 3)
    end++;
  if (end - group < 2) return false;
  while (end < freetext.length && (freetext.text[end] == '-' || freetext.text[end] == '_')) {
    size_t subtag = end + 1;
    size_t subtag_end = subtag;
    while (subtag_end < freetext.length && is_alnum(freetext.text[subtag_end]) && subtag_end - subtag < 8)
      subtag_end++;
    if (subtag_end - subtag < 2) break;
    end = subtag_end;
  }
  return set_token(freetext, match, Span{ group, end }, end);
}

#endif
#if DECODES(MECP_THROUGH_CALLSIGN)
/* ~([A-Za-z0-9]+(?:/[A-Za-z0-9]+)*). Giving characters back leaves a letter,
 * digit or / next, none of them B. */
bool callsign_pattern(const Freetext &freetext, size_t position, Match &match) {
  size_t group = 0;
  size_t end = 0;
  if (position >= freetext.length || freetext.text[position] != '~') return false;
  group = end = position + 1;
  while (end < freetext.length && is_alnum(freetext.text[end]))
    end++;
  if (end == group) return false;
  while (end + 1 < freetext.length && freetext.text[end] == '/' && is_alnum(freetext.text[end + 1])) {
    end++;
    while (end < freetext.length && is_alnum(freetext.text[end]))
      end++;
  }
  return set_token(freetext, match, Span{ group, end }, end);
}

#endif
#if DECODES(MECP_THROUGH_REFERENCE)
/* #([A-Za-z0-9_-]+) */
bool reference_pattern(const Freetext &freetext, size_t position, Match &match) {
  size_t group = 0;
  size_t end = 0;
  if (position >= freetext.length || freetext.text[position] != '#') return false;
  group = end = position + 1;
  while (end < freetext.length &&
         (is_alnum(freetext.text[end]) || freetext.text[end] == '_' || freetext.text[end] == '-'))
    end++;
  return end > group && set_token(freetext, match, Span{ group, end }, end);
}

#endif
#if DECODES(MECP_THROUGH_PAX)
/* 0*([1-9][0-9]*) ?[Pp][Aa][Xx]. 0* must take every zero: [1-9] can't
 * match one. */
bool pax_pattern(const Freetext &freetext, size_t position, Match &match) {
  size_t group = 0;
  size_t group_end = 0;
  size_t end = 0;
  while (position < freetext.length && freetext.text[position] == '0')
    position++;
  if (position >= freetext.length || freetext.text[position] < '1' || freetext.text[position] > '9')
    return false;
  group = position;
  group_end = digits(freetext, position);
  end = word(freetext, optional_space(freetext, group_end), "pax");
  return end && set_token(freetext, match, Span{ group, group_end }, end);
}

#endif
#if DECODES(MECP_ALL_CONVENTIONS)
/* (?:[Ee][Tt][Aa] ?)?. Skipping a matched ETA can't help: a digit must follow. */
size_t optional_eta(const Freetext &freetext, size_t position) {
  size_t end = word(freetext, position, "eta");
  return end ? optional_space(freetext, end) : position;
}

/* (?:[Ee][Tt][Aa] ?)?([0-9]+) ?<unit>; the end, or 0. */
size_t unit_value(const Freetext &freetext, size_t position, const char *unit, Match &match) {
  size_t group = optional_eta(freetext, position);
  size_t group_end = digits(freetext, group);
  if (group_end == group) return 0;
  match.group[0] = Span{ group, group_end };
  match.has_group2 = false;
  return word(freetext, optional_space(freetext, group_end), unit);
}

/* (?:[Ee][Tt][Aa] ?)?([0-9]+) ?[Hh] ?([0-9]+) ?[Mm][Ii][Nn] */
bool hours_minutes_pattern(const Freetext &freetext, size_t position, Match &match) {
  size_t minutes = 0;
  size_t minutes_end = 0;
  size_t end = unit_value(freetext, position, "h", match);
  if (!end) return false;
  minutes = optional_space(freetext, end);
  minutes_end = digits(freetext, minutes);
  if (minutes_end == minutes) return false;
  end = word(freetext, optional_space(freetext, minutes_end), "min");
  if (!end || !right_boundary(freetext, end)) return false;
  match.group[1] = Span{ minutes, minutes_end };
  match.has_group2 = true;
  match.token.end = end;
  return true;
}

bool unit_pattern(const Freetext &freetext, size_t position, const char *unit, Match &match) {
  size_t end = unit_value(freetext, position, unit, match);
  if (!end || !right_boundary(freetext, end)) return false;
  match.token.end = end;
  return true;
}

bool hours_pattern(const Freetext &freetext, size_t position, Match &match) {
  return unit_pattern(freetext, position, "h", match);
}

bool minutes_pattern(const Freetext &freetext, size_t position, Match &match) {
  return unit_pattern(freetext, position, "min", match);
}

bool days_pattern(const Freetext &freetext, size_t position, Match &match) {
  return unit_pattern(freetext, position, "d", match);
}

/* ^(?:[Ee][Tt][Aa] ?)?([0-9]+)([.,][0-9]+)?. Backtracking matters: when B
 * doesn't follow the decimal part, the regex drops group 2 and the . or ,
 * (both B) becomes the right boundary. */
bool bare_number_pattern(const Freetext &freetext, size_t position, Match &match) {
  size_t group = 0;
  size_t group_end = 0;
  if (position != 0) return false;
  group = optional_eta(freetext, position);
  group_end = digits(freetext, group);
  if (group_end == group) return false;
  if (group_end < freetext.length && (freetext.text[group_end] == '.' || freetext.text[group_end] == ',')) {
    size_t fraction_end = digits(freetext, group_end + 1);
    if (fraction_end > group_end + 1 && set_token(freetext, match, Span{ group, group_end }, fraction_end)) {
      match.group[1] = Span{ group_end, fraction_end };
      match.has_group2 = true;
      return true;
    }
  }
  return set_token(freetext, match, Span{ group, group_end }, group_end);
}

#endif
#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
/* The leftmost match of (?:^|B)(?:pattern)(B|$) at or after `from` (rule 4).
 * ^ is the start of the freetext only. */
bool search(const Freetext &freetext, Pattern pattern, size_t from, Match &match) {
  for (size_t position = from;;) {
    size_t length = 0;
    uint32_t codepoint = 0;
    if (position == 0 && pattern(freetext, 0, match)) {
      match.start = match.token.start = 0;
      return true;
    }
    length = boundary_length(freetext, position);
    if (length && pattern(freetext, position + length, match)) {
      match.start = position;
      match.token.start = position + length;
      return true;
    }
    if (position >= freetext.length) return false;
    position += utf8_next(freetext.text + position, freetext.text + freetext.length, codepoint);
  }
}

bool overlaps_claim(const Freetext &freetext, const Match &match) {
  for (size_t position = match.token.start; position < match.token.end; position++)
    if (freetext.claimed[position]) return true;
  return false;
}

/* Rules 5 and 6: the first match by position whose token is unclaimed and
 * valid. A failed match resumes the search at its token's end. */
bool first_valid(const Freetext &freetext, Pattern pattern, Valid valid, int kind, Match &match) {
  size_t from = 0;
  while (search(freetext, pattern, from, match)) {
    if (!overlaps_claim(freetext, match) && (!valid || valid(freetext, match, kind))) return true;
    from = match.token.end;
  }
  return false;
}

void claim(Freetext &freetext, const Match &match) {
  for (size_t position = match.token.start; position < match.token.end; position++)
    freetext.claimed[position] = true;
}

bool decode_convention(Freetext &freetext, Pattern pattern, Valid valid, Match &match) {
  if (!first_valid(freetext, pattern, valid, 0, match)) return false;
  claim(freetext, match);
  return true;
}

#endif
#if DECODES(MECP_THROUGH_PAX)
/* Group 1 at position is the fractional part of a decimal: 1.5, 2,5. */
bool is_decimal_fraction(const Freetext &freetext, size_t position) {
  return position >= 2 &&
         (unclaimed(freetext, position - 1) == '.' || unclaimed(freetext, position - 1) == ',') &&
         is_digit(unclaimed(freetext, position - 2));
}

/* The number [position, end) is the minute field of an H:MM clock, with or without
 * @: exactly [0-5][0-9], after a colon after a valid hour that doesn't end a
 * longer digit run. */
bool is_colon_clock_minutes(const Freetext &freetext, size_t position, size_t end) {
  size_t colon = 0;
  size_t hour_digits = 0;
  char tens = 0;
  char units = 0;
  if (position < 1 || unclaimed(freetext, position - 1) != ':' || end - position != 2 ||
      unclaimed(freetext, position) > '5')
    return false;
  colon = position - 1;
  while (hour_digits < 3 && hour_digits < colon && is_digit(unclaimed(freetext, colon - hour_digits - 1)))
    hour_digits++;
  if (hour_digits == 1) return true;
  if (hour_digits != 2) return false;
  tens = unclaimed(freetext, colon - 2);
  units = unclaimed(freetext, colon - 1);
  return tens == '0' || tens == '1' || (tens == '2' && units <= '3');
}

#endif
#if DECODES(MECP_THROUGH_GPS)
/* Whether the decimal [cursor, end) is within ±limit, compared exactly from
 * its digits (§6.1 GPS coordinates, Additional Validation). */
bool within(const char *cursor, const char *end, int32_t limit) {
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

bool gps_valid(const Freetext &freetext, const Match &match, int) {
  return within(freetext.text + match.group[0].start, freetext.text + match.group[0].end, 90) &&
         within(freetext.text + match.group[1].start, freetext.text + match.group[1].end, 180);
}

#endif
#if DECODES(MECP_THROUGH_CALLSIGN)
bool callsign_valid(const Freetext &, const Match &match, int) {
  return match.group[0].end - match.group[0].start <= callsign_max;
}

#endif
#if DECODES(MECP_THROUGH_REFERENCE)
/* The normalised reference matches #([a-z0-9]+(?:-[a-z0-9]+)*): it neither
 * starts nor ends with a separator once runs of them are one -. */
bool reference_valid(const Freetext &freetext, const Match &match, int) {
  char first = freetext.text[match.group[0].start];
  char last = freetext.text[match.group[0].end - 1];
  return first != '-' && first != '_' && last != '-' && last != '_';
}

#endif
#if DECODES(MECP_THROUGH_PAX)
/* The guards read the number with its leading zeros, which start the token. */
bool pax_valid(const Freetext &freetext, const Match &match, int) {
  return !is_decimal_fraction(freetext, match.token.start) &&
         !is_colon_clock_minutes(freetext, match.token.start, match.group[0].end);
}

#endif
#if DECODES(MECP_ALL_CONVENTIONS)
enum DurationKind { hours_minutes, hours, minutes, days, bare_number, duration_kinds };

constexpr Pattern duration_patterns[duration_kinds] = {
  hours_minutes_pattern, hours_pattern, minutes_pattern, days_pattern, bare_number_pattern,
};

int32_t duration_minutes(const Freetext &freetext, const Match &match, int kind) {
  int64_t leading = clamp_digits(freetext.text + match.group[0].start, freetext.text + match.group[0].end);
  switch (kind) {
  case hours_minutes:
    return clamp(leading * 60 +
                 clamp_digits(freetext.text + match.group[1].start, freetext.text + match.group[1].end));
  case hours:
    return clamp(leading * 60);
  case days:
    return clamp(leading * 1440);
  default:
    return static_cast<int32_t>(leading);
  }
}

bool duration_valid(const Freetext &freetext, const Match &match, int kind) {
  size_t end = match.group[0].end;
  if (duration_minutes(freetext, match, kind) <= 0) return false;
  if (is_colon_clock_minutes(freetext, match.group[0].start, end)) return false;
  if (kind != bare_number) return !is_decimal_fraction(freetext, match.group[0].start);
  if (match.has_group2) return false;
  /* 1.5h is not 1 minute, and 14:30 is a clock, not an ETA. */
  if (end + 1 < freetext.length && (unclaimed(freetext, end) == '.' || unclaimed(freetext, end) == ',') &&
      is_digit(unclaimed(freetext, end + 1)))
    return false;
  return !(end + 2 < freetext.length && unclaimed(freetext, end) == ':' &&
           unclaimed(freetext, end + 1) >= '0' && unclaimed(freetext, end + 1) <= '5' &&
           is_digit(unclaimed(freetext, end + 2)));
}

/* Patterns 1-4: first by position, ties to list order. The bare number only
 * when none of them matches. */
bool decode_duration(Freetext &freetext, int32_t &minutes) {
  Match best = {};
  Match match = {};
  int best_kind = -1;
  for (int kind = 0; kind < duration_kinds; kind++) {
    if (kind == bare_number && best_kind >= 0) break;
    if (first_valid(freetext, duration_patterns[kind], duration_valid, kind, match) &&
        (best_kind < 0 || match.start < best.start)) {
      best = match;
      best_kind = kind;
    }
  }
  if (best_kind < 0) return false;
  claim(freetext, best);
  minutes = duration_minutes(freetext, best, best_kind);
  return true;
}

#endif
#if MECP_ENCODER || DECODES(MECP_THROUGH_APP_DESIGNATOR)
/* Writes the `length` bytes of `text` to `out` as a string field stores
 * them, and returns how many bytes it wrote, at most `length`. */
using Fold = size_t (*)(const char *text, size_t length, char *out);

size_t copy_text(const char *text, size_t length, char *out) {
  memcpy(out, text, length);
  return length;
}

#endif
#if MECP_ENCODER
bool has_forbidden(const char *text, const char *end) {
  uint32_t codepoint = 0;
  while (text < end) {
    text += utf8_next(text, end, codepoint);
    if (is_forbidden(codepoint)) return true;
  }
  return false;
}

/* Grapheme_Cluster_Break=Prepend, Unicode 18.0. */
constexpr CodepointRange prepend[] = {
  { 0x0600, 0x0605 },   { 0x06DD, 0x06DD },   { 0x070F, 0x070F },   { 0x0890, 0x0891 },
  { 0x08E2, 0x08E2 },   { 0x0D4E, 0x0D4E },   { 0x110BD, 0x110BD }, { 0x110CD, 0x110CD },
  { 0x111C2, 0x111C3 }, { 0x113D1, 0x113D1 }, { 0x1193F, 0x1193F }, { 0x11941, 0x11941 },
  { 0x11A84, 0x11A89 }, { 0x11D46, 0x11D46 }, { 0x11F02, 0x11F02 },
};

bool is_invalid_byte(uint32_t codepoint, size_t length) {
  return codepoint == 0xFFFD && length == 1;
}

/* Where to end [tail, end) so that it takes at most `room` bytes written
 * out, invalid bytes as U+FFFD: at `end` when it fits, else before the last
 * space that fits, or at `tail`. A grapheme cluster always
 * ends before a space unless a Prepend character comes first (UAX #29
 * GB9b), and the freetext must not end with a space (§6.1 Wire). */
const char *tail_cut(const char *tail, const char *end, size_t room) {
  size_t written = 0;
  const char *cut = tail;
  uint32_t previous = ' ';
  for (const char *cursor = tail; cursor < end;) {
    uint32_t codepoint = 0;
    size_t size = utf8_next(cursor, end, codepoint);
    size_t written_size = is_invalid_byte(codepoint, size) ? 3 : size;
    if (codepoint == ' ' && previous != ' ' && !in_ranges(previous, prepend)) cut = cursor;
    if (written_size > room - written) return cut;
    written += written_size;
    cursor += size;
    previous = codepoint;
  }
  return end;
}

#endif
#if DECODES(MECP_THROUGH_LANGUAGE)
size_t fold_language(const char *text, size_t length, char *out) {
  for (size_t position = 0; position < length; position++)
    out[position] = text[position] == '_' ? '-' : to_lower(text[position]);
  return length;
}

#endif
#if DECODES(MECP_THROUGH_CALLSIGN)
size_t fold_callsign(const char *text, size_t length, char *out) {
  for (size_t position = 0; position < length; position++)
    out[position] = to_upper(text[position]);
  return length;
}

#endif
#if DECODES(MECP_THROUGH_REFERENCE)
/* Lowercase, each run of - and _ one - (§6.6). */
size_t fold_reference(const char *text, size_t length, char *out) {
  size_t folded = 0;
  for (size_t position = 0; position < length; position++) {
    char character = text[position];
    if (character != '-' && character != '_')
      out[folded++] = to_lower(character);
    else if (folded == 0 || out[folded - 1] != '-')
      out[folded++] = '-';
  }
  return folded;
}

#endif
#if DECODES(MECP_THROUGH_GPS)
/* §6.6: the decimal [cursor, end) in microdegrees, rounded half away from zero
 * from its digits. Called on coordinates within ±180, so it fits. */
int32_t microdegrees(const char *cursor, const char *end) {
  bool negative = *cursor == '-';
  int64_t scaled = 0;
  if (*cursor == '+' || *cursor == '-') cursor++;
  for (; *cursor != '.'; cursor++)
    scaled = scaled * 10 + (*cursor - '0');
  cursor++;
  for (int digit = 0; digit < 6; digit++)
    scaled = scaled * 10 + (cursor < end ? *cursor++ - '0' : 0);
  if (cursor < end && *cursor >= '5') scaled++;
  return static_cast<int32_t>(negative ? -scaled : scaled);
}

#endif
#if MECP_ENCODER
bool code_after(Code left, Code right) {
  return left.category != right.category ? left.category > right.category : left.number > right.number;
}

#endif
} // namespace

/* Writes the fields of a Message: decoding, Builder's setters, and the
 * encoder's code order. */
class MessageWriter {
public:
  using Field = Message::StringField;

  static bool decode(const char *text, size_t length, Message &message) {
    Envelope envelope = {};
    bool private_use = false;
    bool duration_scope = false;
    const char *code = nullptr;

    message = Message();
    if (!parse_envelope(text, length, envelope)) return false;
    message.severity_ = static_cast<Severity>(text[5] - '0');
    for (code = envelope.codes; code < envelope.codes_end;
         code = skip_whitespace(code + 3, envelope.codes_end)) {
      private_use = private_use || code[0] == 'U';
      duration_scope = duration_scope || memcmp(code, "R03", 3) == 0;
      if (message.code_count_ == code_capacity) {
        message.truncated_ = true;
        continue;
      }
      message.codes_[message.code_count_++] = to_code(code);
    }
    if (envelope.freetext) {
      Freetext freetext = {};
      freetext.text = envelope.freetext;
      freetext.length = static_cast<size_t>(envelope.end - envelope.freetext);
      freetext.ends_text = freetext.length <= freetext_capacity;
      if (!freetext.ends_text) {
        freetext.length = freetext_capacity;
        while (freetext.length > 0 && is_continuation_byte(freetext.text[freetext.length]))
          freetext.length--;
        message.truncated_ = true;
      }
      decode_freetext(freetext, private_use, duration_scope, message);
    }
    return true;
  }

#if MECP_ENCODER
  static void sort_codes(Message &message) {
    for (size_t index = 1; index < message.code_count_; index++)
      insert_code(message, message.codes_[index], index);
  }

  static bool add_code(Message &message, const char *code) {
    Code parsed = {};
    if (message.code_count_ == code_capacity || !parse_code(code, parsed)) return false;
    insert_code(message, parsed, message.code_count_++);
    return true;
  }

  /* Stores `length` bytes of `text`, folded, as `field`; false when it
   * doesn't fit. The tail is cut to fit, and to make room for the other
   * fields, setting `tail_truncated`. */
  static bool set(Message &message, Field field, const char *text, size_t length, Fold fold,
                  bool &tail_truncated) {
    size_t old_size = stored_size(message, field);
    size_t room = free_bytes(message) + old_size;
    if (length > 0 && length + 1 > room) {
      if (field == Field::tail)
        length = room > 0 ? static_cast<size_t>(tail_cut(text, text + length, room - 1) - text) : 0;
      else if (!shrink_tail(message, length + 1 - room))
        return false;
      tail_truncated = true;
    }
    remove(message, field, old_size);
    if (length > 0) keep(message, field, fold(text, length, space(message, length)));
    return true;
  }
#endif

private:
#if MECP_ENCODER
  /* Puts `code` among the sorted codes_[0, count), shifting the later ones
   * into codes_[count]. */
  static void insert_code(Message &message, Code code, size_t count) {
    size_t slot = count;
    for (; slot > 0 && code_after(message.codes_[slot - 1], code); slot--)
      message.codes_[slot] = message.codes_[slot - 1];
    message.codes_[slot] = code;
  }
#endif

  static Message::TextOffset &offset(Message &message, Field field) {
    return message.string_offsets_[static_cast<size_t>(field)];
  }

  /* The space after the strings, for a string of up to `length` bytes and
   * its NUL; nullptr when it doesn't fit. */
  static char *space(Message &message, size_t length) {
    size_t start = 1u + message.text_used_;
    return start + length < Message::text_size ? message.string_buffer_ + start : nullptr;
  }

  /* Bytes free after the strings, NUL included. */
  static size_t free_bytes(const Message &message) { return Message::text_size - 1u - message.text_used_; }

  /* Keeps the `length` bytes written at space() as `field`. */
  static void keep(Message &message, Field field, size_t length) {
    size_t start = 1u + message.text_used_;
    if (length == 0) return;
    message.string_buffer_[start + length] = '\0';
    offset(message, field) = static_cast<Message::TextOffset>(start);
    message.text_used_ = static_cast<Message::TextOffset>(message.text_used_ + length + 1);
  }

#if MECP_ENCODER
  /* The bytes `field` takes, NUL included. */
  static size_t stored_size(Message &message, Field field) {
    return offset(message, field) ? strlen(message.string_buffer_ + offset(message, field)) + 1 : 0;
  }

  /* Removes `size` bytes at `start` and moves the strings after them down. */
  static void erase(Message &message, size_t start, size_t size) {
    size_t end = 1u + message.text_used_;
    memmove(message.string_buffer_ + start, message.string_buffer_ + start + size, end - start - size);
    for (Message::TextOffset &other : message.string_offsets_)
      if (other > start) other = static_cast<Message::TextOffset>(other - size);
    message.text_used_ = static_cast<Message::TextOffset>(message.text_used_ - size);
  }

  /* Removes the `size` bytes of `field`, NUL included. */
  static void remove(Message &message, Field field, size_t size) {
    if (size == 0) return;
    erase(message, offset(message, field), size);
    offset(message, field) = 0;
  }

  /* Cuts the tail as tail_cut() does, or removes it, to free `needed`
   * bytes; false when even removing it wouldn't. */
  static bool shrink_tail(Message &message, size_t needed) {
    size_t size = stored_size(message, Field::tail);
    const char *tail = message.string_buffer_ + offset(message, Field::tail);
    size_t kept = 0;
    if (size == 0 || size < needed) return false;
    if (needed < size - 1)
      kept = static_cast<size_t>(tail_cut(tail, tail + size - 1, size - 1 - needed) - tail);
    if (kept == 0)
      remove(message, Field::tail, size);
    else
      erase(message, offset(message, Field::tail) + kept, size - 1 - kept);
    return true;
  }
#endif

#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
  /* Group 1, folded, as `field`. Decoded strings come from different parts
   * of the freetext, so they fit; one that didn't would be left out, with
   * `truncated` set. */
  static void copy_group(const Freetext &freetext, const Match &match, Message &message, Field field,
                         Fold fold) {
    size_t length = match.group[0].end - match.group[0].start;
    char *out = space(message, length);
    if (!out) {
      message.truncated_ = true;
      return;
    }
    keep(message, field, fold(freetext.text + match.group[0].start, length, out));
  }
#endif

  /* §6.6 rule 3: unclaimed characters, whitespace runs one space, ends
   * trimmed. An invalid UTF-8 byte is written as U+FFFD (§6.1 Decoders), so
   * the tail can outgrow the freetext; false when it doesn't fit. */
  static bool write_tail(const Freetext &freetext, Message &message) {
    size_t available = free_bytes(message);
    size_t room = available < 2 ? 0 : available - 1;
    char *out = nullptr;
    size_t written = 0;
    size_t position = 0;
    bool pending_space = false;
    if (room > freetext_capacity) room = freetext_capacity;
    out = space(message, room);
    while (out && position < freetext.length) {
      uint32_t codepoint = 0;
      size_t length = utf8_next(freetext.text + position, freetext.text + freetext.length, codepoint);
      if (!freetext.claimed[position]) {
        if (is_whitespace(codepoint)) {
          pending_space = written > 0;
        } else {
          bool invalid = codepoint == 0xFFFD && length == 1;
          size_t size = invalid ? 3 : length;
          if ((pending_space ? 1u : 0u) + size > room - written) {
            keep(message, Field::tail, written);
            return false;
          }
          if (pending_space) out[written++] = ' ';
          pending_space = false;
          memcpy(out + written, invalid ? "\357\277\275" : freetext.text + position, size);
          written += size;
        }
      }
      position += length;
    }
    keep(message, Field::tail, written);
    return out != nullptr || freetext.length == 0;
  }

  static void decode_freetext(Freetext &freetext, bool private_use, bool duration_scope, Message &message) {
#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
    Match match = {};
    if (private_use && decode_convention(freetext, app_designator_pattern, nullptr, match))
      copy_group(freetext, match, message, Field::app_designator, copy_text);
#else
    (void)private_use;
#endif
#if DECODES(MECP_THROUGH_GPS)
    if (decode_convention(freetext, gps_pattern, gps_valid, match)) {
      message.has_gps_ = true;
      message.lat_e6_ =
          microdegrees(freetext.text + match.group[0].start, freetext.text + match.group[0].end);
      message.lon_e6_ =
          microdegrees(freetext.text + match.group[1].start, freetext.text + match.group[1].end);
    }
#endif
#if DECODES(MECP_THROUGH_TIMESTAMP)
    if (decode_convention(freetext, timestamp_pattern, nullptr, match)) {
      message.has_timestamp_ = true;
      message.timestamp_ =
          60 * clamp_digits(freetext.text + match.group[0].start, freetext.text + match.group[0].end) +
          clamp_digits(freetext.text + match.group[1].start, freetext.text + match.group[1].end);
    }
#endif
#if DECODES(MECP_THROUGH_LANGUAGE)
    if (decode_convention(freetext, language_pattern, nullptr, match))
      copy_group(freetext, match, message, Field::language, fold_language);
#endif
#if DECODES(MECP_THROUGH_CALLSIGN)
    if (decode_convention(freetext, callsign_pattern, callsign_valid, match))
      copy_group(freetext, match, message, Field::callsign, fold_callsign);
#endif
#if DECODES(MECP_THROUGH_REFERENCE)
    if (decode_convention(freetext, reference_pattern, reference_valid, match))
      copy_group(freetext, match, message, Field::reference, fold_reference);
#endif
#if DECODES(MECP_THROUGH_PAX)
    if (decode_convention(freetext, pax_pattern, pax_valid, match))
      message.pax_ = clamp_digits(freetext.text + match.group[0].start, freetext.text + match.group[0].end);
#endif
#if DECODES(MECP_ALL_CONVENTIONS)
    if (duration_scope) decode_duration(freetext, message.duration_);
#else
    (void)duration_scope;
#endif
    if (!write_tail(freetext, message)) message.truncated_ = true;
  }
};

bool Message::decode(const char *text, Message &message) {
  return MessageWriter::decode(text, strlen(text), message);
}

bool Message::has_code(const char *wanted) const {
  Code code = {};
  if (!parse_code(wanted, code)) return false;
  for (size_t index = 0; index < code_count_; index++)
    if (codes_[index].category == code.category && codes_[index].number == code.number) return true;
  return false;
}

#if MECP_ENCODER
Builder::Builder(const Message &message) : draft(message) {
  MessageWriter::sort_codes(draft);
}

void Builder::add_code(const char *code) {
  if (!MessageWriter::add_code(draft, code) && failure == EncodeResult::encoded)
    failure = EncodeResult::invalid_codes;
}

/* The string fields don't fit together only in a message over max_bytes. */
void Builder::set_string(Message::StringField field, const char *text, size_t length, Fold fold) {
  if (!MessageWriter::set(draft, field, text, length, fold, tail_truncated) &&
      failure == EncodeResult::encoded)
    failure = EncodeResult::too_long;
}

/* Freetext MUST NOT begin or end with a space (§6.1 Wire). Decoders skip
 * whitespace at both ends, so trimming it never changes what they read. A
 * forbidden character is refused even where the tail would be cut, so
 * whether it is refused doesn't depend on the other fields. */
void Builder::set_tail(const char *text) {
  const char *start = skip_whitespace(text, text + strlen(text));
  const char *end = trim_trailing_whitespace(start, start + strlen(start));
  if (has_forbidden(start, end)) {
    if (failure == EncodeResult::encoded) failure = EncodeResult::forbidden_character;
    return;
  }
  tail_truncated = false;
  set_string(Message::StringField::tail, start, static_cast<size_t>(end - start), copy_text);
}

#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
void Builder::set_app_designator(const char *text) {
  set_string(Message::StringField::app_designator, text, strlen(text), copy_text);
}
#endif

#if DECODES(MECP_THROUGH_LANGUAGE)
void Builder::set_language(const char *text) {
  set_string(Message::StringField::language, text, strlen(text), fold_language);
}
#endif

#if DECODES(MECP_THROUGH_CALLSIGN)
void Builder::set_callsign(const char *text) {
  set_string(Message::StringField::callsign, text, strlen(text), fold_callsign);
}
#endif

#if DECODES(MECP_THROUGH_REFERENCE)
void Builder::set_reference(const char *text) {
  set_string(Message::StringField::reference, text, strlen(text), fold_reference);
}
#endif
#endif

bool is_message(const char *text) {
  Envelope envelope = {};
  return parse_envelope(text, strlen(text), envelope);
}

#if MECP_ENCODER
namespace {

class Writer {
public:
  Writer(char *output, size_t output_capacity) : buffer(output), capacity(output_capacity) {}

  void put(const char *bytes, size_t length) {
    if (overflow || length > capacity - length_written) {
      overflow = true;
      return;
    }
    memcpy(buffer + length_written, bytes, length);
    length_written += length;
  }

  /* Writes `text` up to its first NUL, or all of it without one. */
  template <size_t N> void put(const char (&text)[N]) {
    const void *nul = memchr(text, '\0', N);
    put(text, nul ? static_cast<size_t>(static_cast<const char *>(nul) - text) : N);
  }

  void put_number(uint32_t value) {
    char digits_out[10] = {};
    size_t count = 0;
    do {
      digits_out[sizeof digits_out - ++count] = static_cast<char>('0' + value % 10);
      value /= 10;
    } while (value);
    put(digits_out + sizeof digits_out - count, count);
  }

  const char *text() const { return buffer; }
  size_t length() const { return length_written; }
  bool overflowed() const { return overflow; }
  size_t room() const { return overflow ? 0 : capacity - length_written; }

private:
  char *buffer;
  size_t capacity; /* bytes, without the NUL */
  size_t length_written = 0;
  bool overflow = false;
};

#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
/* The string is empty or matches `encodes`. */
bool string_encodes(const char *text, bool (*encodes)(const char *text, size_t length)) {
  return !text[0] || encodes(text, strlen(text));
}

/* [a-z][a-z0-9-]{0,31} */
bool app_designator_encodes(const char *text, size_t length) {
  if (length < 1 || length > app_designator_max || !is_lower(text[0])) return false;
  for (size_t position = 1; position < length; position++)
    if (!is_lower(text[position]) && !is_digit(text[position]) && text[position] != '-') return false;
  return true;
}
#endif

#if DECODES(MECP_THROUGH_GPS)
/* §6.6: no +, no leading zeros, trailing fractional zeros dropped with one
 * kept, no - on zero. */
void put_coordinate(Writer &writer, int32_t microdegrees_value) {
  uint32_t magnitude = microdegrees_value < 0 ? 0u - static_cast<uint32_t>(microdegrees_value)
                                              : static_cast<uint32_t>(microdegrees_value);
  uint32_t fraction = magnitude % 1000000;
  char fraction_digits[6] = {};
  if (microdegrees_value < 0) writer.put("-");
  writer.put_number(magnitude / 1000000);
  writer.put(".");
  for (size_t digit = 6; digit-- > 0; fraction /= 10)
    fraction_digits[digit] = static_cast<char>('0' + fraction % 10);
  for (size_t last = sizeof fraction_digits - 1; last > 0 && fraction_digits[last] == '0'; last--)
    fraction_digits[last] = '\0';
  writer.put(fraction_digits);
}
#endif

#if DECODES(MECP_THROUGH_TIMESTAMP)
void put_two_digits(Writer &writer, int value) {
  char pair[2] = {};
  pair[0] = static_cast<char>('0' + value / 10);
  pair[1] = static_cast<char>('0' + value % 10);
  writer.put(pair);
}
#endif

#if DECODES(MECP_THROUGH_LANGUAGE)
/* [a-z]{2,3}(?:-[a-z0-9]{2,8})* */
bool language_encodes(const char *text, size_t length) {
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
bool separated_runs(const char *text, size_t length, char separator, bool (*is_class)(char)) {
  if (length == 0 || text[0] == separator || text[length - 1] == separator) return false;
  for (size_t position = 0; position < length; position++)
    if (text[position] == separator ? text[position + 1] == separator : !is_class(text[position]))
      return false;
  return true;
}

bool is_upper_or_digit(char character) {
  return is_upper(character) || is_digit(character);
}

/* [A-Z0-9]+(?:/[A-Z0-9]+)*, at most callsign_max bytes */
bool callsign_encodes(const char *text, size_t length) {
  return length <= callsign_max && separated_runs(text, length, '/', is_upper_or_digit);
}
#endif

#if DECODES(MECP_THROUGH_REFERENCE)
bool is_lower_or_digit(char character) {
  return is_lower(character) || is_digit(character);
}

/* [a-z0-9]+(?:-[a-z0-9]+)* */
bool reference_encodes(const char *text, size_t length) {
  return separated_runs(text, length, '-', is_lower_or_digit);
}
#endif

#if DECODES(MECP_ALL_CONVENTIONS)
void put_duration(Writer &writer, std::chrono::minutes duration) {
  uint32_t value = static_cast<uint32_t>(duration.count());
  if (value % 1440 == 0) {
    writer.put_number(value / 1440);
    writer.put("d");
  } else if (value < 60) {
    writer.put_number(value);
    writer.put("min");
  } else {
    writer.put_number(value / 60);
    writer.put("h");
    if (value % 60) {
      writer.put_number(value % 60);
      writer.put("min");
    }
  }
}
#endif

bool codes_encode(const Message &message) {
  return message.code_count() >= 1 && message.code_count() <= code_capacity;
}

/* The first field, in canonical order, outside its encoding pattern (§6.1). */
EncodeResult check_fields(const Message &message) {
  if (static_cast<unsigned>(message.severity()) > static_cast<unsigned>(Severity::routine))
    return EncodeResult::invalid_severity;
  if (!codes_encode(message)) return EncodeResult::invalid_codes;
#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
  if (!string_encodes(message.app_designator(), app_designator_encodes))
    return EncodeResult::invalid_app_designator;
#endif
#if DECODES(MECP_THROUGH_GPS)
  if (message.has_gps() && (message.lat_e6() < -90000000 || message.lat_e6() > 90000000 ||
                            message.lon_e6() < -180000000 || message.lon_e6() > 180000000))
    return EncodeResult::invalid_gps;
#endif
#if DECODES(MECP_THROUGH_TIMESTAMP)
  if (message.has_timestamp() &&
      (message.timestamp() < std::chrono::minutes::zero() || message.timestamp() >= std::chrono::hours(24)))
    return EncodeResult::invalid_timestamp;
#endif
#if DECODES(MECP_THROUGH_LANGUAGE)
  if (!string_encodes(message.language(), language_encodes)) return EncodeResult::invalid_language;
#endif
#if DECODES(MECP_THROUGH_CALLSIGN)
  if (!string_encodes(message.callsign(), callsign_encodes)) return EncodeResult::invalid_callsign;
#endif
#if DECODES(MECP_THROUGH_REFERENCE)
  if (!string_encodes(message.reference(), reference_encodes)) return EncodeResult::invalid_reference;
#endif
#if DECODES(MECP_THROUGH_PAX)
  if (message.pax() < 0) return EncodeResult::invalid_pax;
#endif
#if DECODES(MECP_ALL_CONVENTIONS)
  if (message.duration() < std::chrono::minutes::zero()) return EncodeResult::invalid_duration;
#endif
  /* Every other field is ASCII from its encoding pattern. */
  if (has_forbidden(message.tail(), message.tail() + strlen(message.tail())))
    return EncodeResult::forbidden_character;
  return EncodeResult::encoded;
}

void put_code(Writer &writer, Code code) {
  const char text[3] = { code.category, static_cast<char>('0' + code.number / 10),
                         static_cast<char>('0' + code.number % 10) };
  writer.put(text);
}

#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
/* Writes a string field with its prefix, when it is set. */
void put_field(Writer &writer, const char *prefix, const char *field) {
  if (!field[0]) return;
  writer.put(prefix, strlen(prefix));
  writer.put(field, strlen(field));
}
#endif

/* Writes the tail, cut by tail_cut() to fit; true when it is cut. A byte
 * that starts no UTF-8 sequence is written as U+FFFD, as the decoder reads
 * it, so the encoder never sends invalid UTF-8. */
bool put_tail(Writer &writer, const char *tail) {
  const char *given_end = tail + strlen(tail);
  const char *end = writer.room() > 0 ? tail_cut(tail, given_end, writer.room() - 1) : tail;
  if (tail == end) return tail < given_end;
  writer.put(" ");
  for (const char *cursor = tail; cursor < end;) {
    uint32_t codepoint = 0;
    size_t size = utf8_next(cursor, end, codepoint);
    if (is_invalid_byte(codepoint, size))
      writer.put("\357\277\275");
    else
      writer.put(cursor, size);
    cursor += size;
  }
  return end < given_end;
}

/* The message with its conventions in canonical order and its codes in
 * stored order, checked against the encoding patterns. */
EncodeResult assemble(const Message &message, Writer &writer) {
  EncodeResult checked = check_fields(message);

  if (checked != EncodeResult::encoded) return checked;
  writer.put("MECP/");
  writer.put_number(static_cast<uint32_t>(message.severity()));
  writer.put("/");
  for (size_t index = 0; index < message.code_count(); index++) {
    if (index) writer.put(" ");
    put_code(writer, message.code(index));
  }
#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
  put_field(writer, " ", message.app_designator());
#endif
#if DECODES(MECP_THROUGH_GPS)
  if (message.has_gps()) {
    writer.put(" ");
    put_coordinate(writer, message.lat_e6());
    writer.put(",");
    put_coordinate(writer, message.lon_e6());
  }
#endif
#if DECODES(MECP_THROUGH_TIMESTAMP)
  if (message.has_timestamp()) {
    writer.put(" @");
    put_two_digits(writer, static_cast<int>(
                               std::chrono::duration_cast<std::chrono::hours>(message.timestamp()).count()));
    put_two_digits(writer, static_cast<int>((message.timestamp() % std::chrono::hours(1)).count()));
  }
#endif
#if DECODES(MECP_THROUGH_LANGUAGE)
  put_field(writer, " @", message.language());
#endif
#if DECODES(MECP_THROUGH_CALLSIGN)
  put_field(writer, " ~", message.callsign());
#endif
#if DECODES(MECP_THROUGH_REFERENCE)
  put_field(writer, " #", message.reference());
#endif
#if DECODES(MECP_THROUGH_PAX)
  if (message.pax()) {
    writer.put(" ");
    writer.put_number(static_cast<uint32_t>(message.pax()));
    writer.put("pax");
  }
#endif
#if DECODES(MECP_ALL_CONVENTIONS)
  if (message.duration() != std::chrono::minutes::zero()) {
    writer.put(" ");
    put_duration(writer, message.duration());
  }
#endif
  bool tail_truncated = put_tail(writer, message.tail());
  if (writer.overflowed()) return EncodeResult::too_long;
  return tail_truncated ? EncodeResult::truncated : EncodeResult::encoded;
}

#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
/* A given string field is empty or decoded unchanged. */
bool same_field(const char *given, const char *decoded) {
  return !given[0] || strcmp(given, decoded) == 0;
}
#endif

/* The first given field, in canonical order, that doesn't decode as given. */
EncodeResult check_decoded(const Message &given, const Message &decoded) {
  (void)given;
  (void)decoded;
#if DECODES(MECP_THROUGH_APP_DESIGNATOR)
  if (!same_field(given.app_designator(), decoded.app_designator()))
    return EncodeResult::invalid_app_designator;
#endif
#if DECODES(MECP_THROUGH_GPS)
  if (given.has_gps() &&
      (!decoded.has_gps() || given.lat_e6() != decoded.lat_e6() || given.lon_e6() != decoded.lon_e6()))
    return EncodeResult::invalid_gps;
#endif
#if DECODES(MECP_THROUGH_TIMESTAMP)
  if (given.has_timestamp() && (!decoded.has_timestamp() || given.timestamp() != decoded.timestamp()))
    return EncodeResult::invalid_timestamp;
#endif
#if DECODES(MECP_THROUGH_LANGUAGE)
  if (!same_field(given.language(), decoded.language())) return EncodeResult::invalid_language;
#endif
#if DECODES(MECP_THROUGH_CALLSIGN)
  if (!same_field(given.callsign(), decoded.callsign())) return EncodeResult::invalid_callsign;
#endif
#if DECODES(MECP_THROUGH_REFERENCE)
  if (!same_field(given.reference(), decoded.reference())) return EncodeResult::invalid_reference;
#endif
#if DECODES(MECP_THROUGH_PAX)
  if (given.pax() && given.pax() != decoded.pax()) return EncodeResult::invalid_pax;
#endif
#if DECODES(MECP_ALL_CONVENTIONS)
  if (given.duration() != std::chrono::minutes::zero() && given.duration() != decoded.duration())
    return EncodeResult::invalid_duration;
#endif
  return EncodeResult::encoded;
}

EncodeResult assemble_checked(const Message &message, Writer &out) {
  Message decoded;
  EncodeResult assembled = assemble(message, out);
  if (assembled != EncodeResult::encoded && assembled != EncodeResult::truncated) return assembled;
  /* check_fields() admitted the severity and codes, so the envelope
   * decodes; were it not to, the codes would be to blame. */
  if (!MessageWriter::decode(out.text(), out.length(), decoded)) return EncodeResult::invalid_codes;
  EncodeResult checked = check_decoded(message, decoded);
  if (checked != EncodeResult::encoded) return checked;
  return decoded.truncated() ? EncodeResult::too_long : assembled;
}

} // namespace

/* Assembles the message in `buffer`, decodes that and refuses a field that
 * doesn't decode as given. */
EncodeResult Builder::encode(char *buffer, size_t buffer_size) const {
  EncodeResult result = EncodeResult::too_long;

  if (buffer_size == 0) return EncodeResult::too_long;
  Writer out(buffer, buffer_size - 1 < max_bytes ? buffer_size - 1 : max_bytes);
  if (failure != EncodeResult::encoded)
    result = failure;
  else if (!draft.truncated())
    result = assemble_checked(draft, out);
  if (result == EncodeResult::encoded && tail_truncated) result = EncodeResult::truncated;
  buffer[result == EncodeResult::encoded || result == EncodeResult::truncated ? out.length() : 0] = '\0';
  return result;
}
#endif

} // namespace MECP_LAYOUT
} // namespace mecp
