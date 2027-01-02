## Unreleased

- `Message::token(convention)` gives where a convention's token is in the decoded text, as a `Span` of bytes, so a client can replace it in place with a readable form (§6.1 rule 7). From `MECP_THROUGH_GPS` up.

## 0.0.4

- Breaking: `MECP_CONVENTIONS` has three levels, `MECP_CODES_ONLY`, `MECP_THROUGH_GPS` and `MECP_ALL_CONVENTIONS`, instead of nine.
- `Message::decode(text, length, message)` and `is_message(text, length)` read the first `length` bytes of `text`, or those before a NUL that comes sooner. `text` needs no terminating NUL.
- `Message::code(index)` gives `{'\0', 0}` for an index at or past `code_count()` instead of reading past the codes.

## 0.0.3

- `Message` and `Builder` start with `Severity::none`, which `encode()` refuses as `invalid_severity`. A `Builder` without `set_severity()` encoded MAYDAY, and a refused `decode()` left `Severity::mayday`.
- `Builder::set_tail()` trims whitespace from both ends of the tail.

## 0.0.2

- On the PlatformIO registry as `Blake-Latchford/mecp`.
- Breaking: `Latitude::from_degrees()` and `Latitude::from_microdegrees()` make a coordinate, and `in_microdegrees()` reads it, likewise for `Longitude`. The constructors are gone.
- `Builder::encode()` writes the tail as given, instead of moving conventions and codes out of it and collapsing its whitespace.
- `Builder::set_language()`, `set_callsign()` and `set_reference()` fold case and separators as `decode()` does.
- A file built with another `MECP_CONVENTIONS` level than the library fails to link.

## 0.0.1

- Each release's notes give the library's memory footprint. The library is unchanged.

## 0.0.0

- Initial version: MECP v1.6.1 encoder and decoder in C++11.
