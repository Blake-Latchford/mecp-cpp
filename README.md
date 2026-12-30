# mecp

[![Implements MECP](https://img.shields.io/endpoint?url=https%3A%2F%2Fmecp-org.github.io%2Fmecp-cpp%2Fmecp.json)](https://github.com/mecp-org/MECP/releases)

Encoder and decoder for [MECP](https://github.com/mecp-org/MECP) (Mesh Emergency Communication Protocol) v1.6.1 in C++11, for firmware. No heap, no stdio, no global state, no exceptions.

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

Or copy `src/mecp.h` and `src/mecp.cpp` into your project.

## Use

```cpp
#include <mecp.h>

mecp::Message message;
if (mecp::decode(text, length, message)) {
  message.severity(); // mecp::Severity::mayday
  message.pax();      // 2
  message.lat_e6();   // 48652000
  message.tail();     // "need help"
}

mecp::Builder reply;
reply.set_severity(mecp::Severity::routine);
reply.add_code("R03");
reply.set_duration(45);
char wire[mecp::max_bytes + 1] = {};
if (mecp::encode(reply, wire, sizeof wire) == mecp::EncodeResult::encoded) {
  // wire is "MECP/3/R03 45min"
}
```

`mecp::decode` fills a read-only `mecp::Message` and returns false for text that isn't an MECP message. `mecp::is_message` answers the same question without a `Message`. Absent fields are `""`, `0` or `has_gps()`/`has_timestamp()` false.

`mecp::encode` takes a `mecp::Builder`, which has a setter for each field; `mecp::Builder(message)` starts from a decoded message, to send it on. The string fields share one buffer, so a string setter returns false, leaving the field unchanged, when the strings wouldn't fit together; a decoded message always fits. The other setters store any value, and `encode` checks them.

`mecp::encode` writes the §6.6 canonical form: codes in ascending order, then the conventions, then the tail. Instead of writing a message it can't send, it returns `too_long`, `forbidden_character`, or `invalid_` and the first field, in canonical order, outside its encoding pattern or that wouldn't decode as given (`invalid_severity`, `invalid_codes`, `invalid_app_designator` through `invalid_duration`); an app designator without a `U` code is `invalid_app_designator`, a duration without `R03` is `invalid_duration`. It assembles the message as given in your buffer before putting it in canonical form, so the message must fit as given: a tail that only fits once its whitespace runs are collapsed is refused as too long. A position is set with `set_gps(mecp::Latitude(lat_e6), mecp::Longitude(lon_e6))`, in microdegrees: `lround(lat * 1e6)`; a time with `set_timestamp(mecp::Hour(14), mecp::Minute(30))`. The argument types keep the two halves of each from being swapped.

See [examples/DecodeEncode](examples/DecodeEncode/DecodeEncode.ino).

## Build options

| Macro | Default | Value |
|---|---|---|
| `MECP_CONVENTIONS` | `MECP_ALL_CONVENTIONS` | the conventions decoded, from the table below |
| `MECP_ENCODER` | `1` | `0` leaves out `mecp::encode` and `mecp::Builder`, for a build that only receives |

Set them for the whole build. The conventions change `mecp::Message`, so every file that includes `mecp.h` must see the same level as the library: nothing catches a mismatch, and the message is then misread.

```ini
build_flags = -DMECP_CONVENTIONS=MECP_THROUGH_GPS -DMECP_ENCODER=0
```

That is PlatformIO's `platformio.ini`. Arduino compiles the library apart from the sketch, so a `#define` before `#include <mecp.h>` reaches the sketch but not the library. Give each flag to the C++ compiler instead. With arduino-cli:

```sh
arduino-cli compile --fqbn <board> \
  --build-property "compiler.cpp.extra_flags=-DMECP_CONVENTIONS=MECP_THROUGH_GPS"
```

The Arduino IDE has no build flags. Put the same property in a `platform.local.txt` next to the board core's `platform.txt`, where it applies to every sketch built for that core until the core is updated:

```ini
compiler.cpp.extra_flags=-DMECP_CONVENTIONS=MECP_THROUGH_GPS
```

Or change the defaults in the library's `src/mecp.h`, which updating the library undoes.

A firmware that needs fewer conventions can build less. `MECP_CONVENTIONS` decodes a prefix of the §6.1 decode order, which the spec allows as long as every earlier convention is applied; later conventions stay in the tail. Each level also drops the fields it doesn't decode from `mecp::Message` and `mecp::Builder`.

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

`mecp::Message` is 436 bytes on a 32-bit target, as is a `mecp::Builder`, and holds no pointers, so it copies like any struct. By default it stores 48 codes and 189 bytes of freetext shared by its string fields, enough for any 200-byte message: `MECP/0/M01 ` is the shortest prefix. A longer input still decodes, with `truncated` set; conventions are then read from the stored freetext only.

With every convention, on Cortex-M, `mecp::encode` needs about 1.1 KB of stack and `mecp::decode` about 0.6 KB. Under PlatformIO the library builds with `-Os -std=gnu++11 -fno-exceptions` whatever the framework's optimisation level, dialect and exception setting; the Arduino IDE has no per-library flags, so there it takes the framework's, gnu++11 or later. `make footprint` measures flash, static RAM and stack for each board in `test/platformio.ini`, and flash, stack and `sizeof(mecp::Message)` for each feature level. CI runs it on every commit, and each GitHub release carries the result as `footprint.md` and `footprint.json`.

## Conformance

`make test` runs the MECP v1.6.1 freetext conformance suite, vendored unchanged in `test/data/upstream/freetext/`: every decoded field, and encoding to each case's canonical form. It runs at every feature level, with and without the encoder: a lower level must decode the same fields, and must round-trip what it encodes. It builds with AddressSanitizer and UndefinedBehaviorSanitizer, as gnu++11, with GCC's warnings strict and treated as errors. `make lint` checks the formatting with clang-format and runs clang-tidy's bug-finding checks (`bugprone`, `cert`, and the Clang static analyzer) and GCC's `-fanalyzer`; it installs pinned clang-tidy and clang-format in `.tools/`. `make fuzz` runs libFuzzer for 60 seconds (`FUZZ_SECONDS`), seeded with the suite's inputs, under both sanitizers: any input through `mecp::decode` and `mecp::encode`, and each canonical form must encode to itself. A release is published only when the suite passes.

Person counts and durations are clamped at 2147483647, as [mecp-org/MECP#131](https://github.com/mecp-org/MECP/pull/131) requires; v1.6.1 sets no bound.

## License

MIT. The vendored conformance files are from [mecp-org/MECP](https://github.com/mecp-org/MECP), under CC0 1.0.
