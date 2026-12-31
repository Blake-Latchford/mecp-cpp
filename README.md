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
lib_deps = https://github.com/Blake-Latchford/mecp-cpp.git#v0.0.1
```

## Use

```cpp
#include <mecp.h>

mecp::Message message;
if (mecp::Message::decode(text, message)) {
  message.severity(); // mecp::Severity::mayday
  message.pax();      // 2
  message.lat_e6();   // 48652000
  message.tail();     // "need help"
}

mecp::Builder reply;
reply.set_severity(mecp::Severity::routine);
reply.add_code("R03");
reply.set_duration(std::chrono::minutes(45));
char wire[mecp::max_bytes + 1];
if (reply.encode(wire, sizeof wire) == mecp::EncodeResult::encoded) {
  // wire is "MECP/3/R03 45min"
}
```

Size the buffer to what your transport carries, plus the NUL, so that `encode` refuses a message the transport can't send as `too_long`. `mecp::max_bytes + 1` holds any message. MeshCore carries at most `MAX_TEXT_LEN` (160) bytes in a direct message and refuses a longer one; a channel message carries `MAX_TEXT_LEN` less the `<sender name>: ` prefix it adds, and MeshCore silently cuts off the rest.

## Build options

| Macro | Default | Value |
|---|---|---|
| `MECP_CONVENTIONS` | `MECP_ALL_CONVENTIONS` | the conventions decoded, from the table below |
| `MECP_ENCODER` | `1` | `0` leaves out `mecp::Builder`, for a build that only receives |

Set them for the whole build. The conventions change `mecp::Message`, so every file that includes `mecp.h` must see the same level as the library: nothing catches a mismatch, and the message is then misread.

```ini
build_flags = -DMECP_CONVENTIONS=MECP_THROUGH_GPS -DMECP_ENCODER=0
```

That is PlatformIO's `platformio.ini`. A `#define` before `#include <mecp.h>` reaches only that file, not the library. Or change the defaults in the library's `src/mecp.h`, which updating the library undoes.

A firmware that needs fewer conventions can build less. `MECP_CONVENTIONS` decodes a prefix of the §6.1 decode order, which the spec allows as long as every earlier convention is applied; later conventions stay in the tail.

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

This target is designed to work on embedded systems which are extremely tightly limited in RAM. To that end a number of optimizations are applied, and memory footprint reports are included in every release.

## License

MIT. The vendored conformance files are from [mecp-org/MECP](https://github.com/mecp-org/MECP), under CC0 1.0.
