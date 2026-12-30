# mecp

[![Implements MECP](https://img.shields.io/endpoint?url=https%3A%2F%2Fmecp-org.github.io%2Fmecp-c%2Fmecp.json)](https://github.com/mecp-org/MECP/releases)

Encoder and decoder for [MECP](https://github.com/mecp-org/MECP) (Mesh Emergency Communication Protocol) v1.6.1 in C99, for firmware. No heap, no stdio, no global state; usable from C++.

An MECP message is one line of at most 200 UTF-8 bytes: a severity, one or more codes, and optional freetext.

```text
MECP/0/M01 M06 need help 2pax 48.6520,20.1305
```

The decoder reads the §6.1 freetext conventions: app designator, GPS position, timestamp, language, callsign, reference, person count and duration (with `R03`).

## Install

PlatformIO, in `platformio.ini`:

```ini
lib_deps = mecp-org/mecp@0.0.0
```

Arduino IDE: install **mecp** from the Library Manager.

Or copy `src/mecp.h` and `src/mecp.c` into your project.

## Use

```c
#include <mecp.h>

mecp_message_t message = {0};
if (mecp_decode(text, length, &message)) {
    message.severity;  /* MECP_MAYDAY */
    message.pax;       /* 2 */
    message.lat_e6;    /* 48652000 */
    mecp_tail(&message); /* "need help" */
}

mecp_message_t reply = {0};
reply.severity = MECP_ROUTINE;
reply.code_count = 1;
strcpy(reply.codes[0], "R03");
reply.duration = 45;
char wire[MECP_MAX_BYTES + 1] = {0};
if (mecp_encode(&reply, wire, sizeof wire) == MECP_ENCODED) {
    /* wire is "MECP/3/R03 45min" */
}
```

`mecp_decode` returns false for text that isn't an MECP message. `mecp_is_message` answers the same question without the struct. Absent fields are `""`, `0` or `has_gps`/`has_timestamp` false.

The string fields share one buffer inside `mecp_message_t`, so they are read with `mecp_tail`, `mecp_language`, `mecp_callsign`, `mecp_reference` and `mecp_app_designator`, and set with `mecp_set_tail` and the others. A setter returns false, leaving the field unchanged, when the strings wouldn't fit together; a decoded message always fits.

`mecp_encode` writes the §6.6 canonical form: codes in ascending order, then the conventions, then the tail. It returns `MECP_TOO_LONG`, `MECP_FORBIDDEN_CHARACTER` or `MECP_INVALID_FIELD` instead of writing a message it can't send. It assembles the message as given in your buffer before putting it in canonical form, so the message must fit as given: a tail that only fits once its whitespace runs are collapsed is refused as too long. A position is `lat_e6` and `lon_e6`, in microdegrees: `lround(lat * 1e6)`.

See [examples/DecodeEncode](examples/DecodeEncode/DecodeEncode.ino).

## Build options

| Macro | Default | Value |
|---|---|---|
| `MECP_CONVENTIONS` | `MECP_ALL_CONVENTIONS` | the conventions decoded, from the table below |
| `MECP_ENCODER` | `1` | `0` leaves out `mecp_encode`, for a build that only receives |
| `MECP_CODE_CAPACITY` | `48` | the most codes a decoded message stores, as a plain number |
| `MECP_FREETEXT_CAPACITY` | `200` | the most freetext bytes a decoded message stores, as a plain number |

Set them for the whole build. The conventions and capacities change `mecp_message_t`, so a file that sees different values than the library fails to link, with an undefined reference such as `mecp_decode_3conventions_48codes_200freetext`:

```ini
build_flags = -DMECP_CONVENTIONS=MECP_THROUGH_GPS -DMECP_ENCODER=0 -DMECP_FREETEXT_CAPACITY=120
```

That is PlatformIO's `platformio.ini`. Arduino compiles the library apart from the sketch, so a `#define` before `#include <mecp.h>` doesn't reach it and fails to link. Give each flag to both the C and the C++ compiler instead. With arduino-cli:

```sh
arduino-cli compile --fqbn <board> \
  --build-property "compiler.c.extra_flags=-DMECP_FREETEXT_CAPACITY=120" \
  --build-property "compiler.cpp.extra_flags=-DMECP_FREETEXT_CAPACITY=120"
```

The Arduino IDE has no build flags. Put the same two properties in a `platform.local.txt` next to the board core's `platform.txt`, where they apply to every sketch built for that core until the core is updated:

```ini
compiler.c.extra_flags=-DMECP_FREETEXT_CAPACITY=120
compiler.cpp.extra_flags=-DMECP_FREETEXT_CAPACITY=120
```

Or change the defaults in the library's `src/mecp.h`, which updating the library undoes.

A firmware that needs fewer conventions can build less. `MECP_CONVENTIONS` decodes a prefix of the §6.1 decode order, which the spec allows as long as every earlier convention is applied; later conventions stay in the tail. Each level also drops the fields it doesn't decode from `mecp_message_t`.

| `MECP_CONVENTIONS` | Decodes |
|---|---|
| `MECP_CODES_ONLY` | severity and codes |
| `MECP_THROUGH_APP_DESIGNATOR` | the app designator, with a `U` code |
| `MECP_THROUGH_GPS` | then the position |
| `MECP_THROUGH_TIMESTAMP` | then the timestamp |
| `MECP_THROUGH_LANGUAGE` | then the language |
| `MECP_THROUGH_CALLSIGN` | then the callsign |
| `MECP_THROUGH_REFERENCE` | then the reference |
| `MECP_THROUGH_PAX` | then the person count |
| `MECP_ALL_CONVENTIONS` (the default) | then the duration, with `R03` |

## Memory

`mecp_message_t` is 440 bytes on a 32-bit target and holds no pointers, so it copies like any struct. By default it stores 48 codes and 200 bytes of text shared by its string fields, enough for any 200-byte message. A longer input still decodes, with `truncated` set; conventions are then read from the stored freetext only. To trade RAM for headroom, lower `MECP_CODE_CAPACITY` and `MECP_FREETEXT_CAPACITY` (see [Build options](#build-options)).

With every convention, on Cortex-M, `mecp_encode` needs about 1.1 KB of stack and `mecp_decode` about 0.65 KB. Under PlatformIO the library builds with `-Os` whatever the framework's optimisation level; the Arduino IDE has no per-library flags, so there it takes the framework's. `make footprint` measures flash, static RAM and stack for each board in `test/platformio.ini`, and flash, stack and `sizeof(mecp_message_t)` for each feature level. CI runs it on every commit, and each GitHub release carries the result as `footprint.md` and `footprint.json`.

## Conformance

`make test` runs the MECP v1.6.1 freetext conformance suite, vendored unchanged in `test/data/upstream/freetext/`: every decoded field, and encoding to each case's canonical form. It runs at every feature level, with and without the encoder: a lower level must decode the same fields, and must round-trip what it encodes. It builds with AddressSanitizer and UndefinedBehaviorSanitizer, as gnu99 and as gnu++11, with GCC's warnings strict and treated as errors. `make lint` checks the formatting with clang-format and runs clang-tidy's bug-finding checks (`bugprone`, `cert`, and the Clang static analyzer) and GCC's `-fanalyzer`; it installs pinned clang-tidy and clang-format in `.tools/`. `make fuzz` runs libFuzzer for 60 seconds (`FUZZ_SECONDS`), seeded with the suite's inputs, under both sanitizers: any input through `mecp_decode` and `mecp_encode`, and each canonical form must encode to itself. A release is published only when the suite passes.

Person counts and durations are clamped at 2147483647, as [mecp-org/MECP#131](https://github.com/mecp-org/MECP/pull/131) requires; v1.6.1 sets no bound.

## License

MIT. The vendored conformance files are from [mecp-org/MECP](https://github.com/mecp-org/MECP), under CC0 1.0.
