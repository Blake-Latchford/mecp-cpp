/* libFuzzer target: any bytes through mecp::Message::decode() and mecp::Builder::encode(),
 * under AddressSanitizer and UndefinedBehaviorSanitizer. */
#include "mecp.h"

#include <stdlib.h>
#include <string.h>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

namespace {
bool has_codes_of(const mecp::Message &decoded, const mecp::Message &given) {
  for (size_t index = 0; index < given.code_count(); index++) {
    mecp::Code code = given.code(index);
    bool found = false;
    for (size_t other = 0; other < decoded.code_count(); other++)
      found = found ||
              (decoded.code(other).category == code.category && decoded.code(other).number == code.number);
    if (!found) return false;
  }
  return true;
}
void check_encode(const mecp::Message &message) {
  mecp::Builder builder(message);
  mecp::Message again;
  char encoded[mecp::max_bytes + 1] = {};
  char exact[mecp::max_bytes + 1] = {};

  if (builder.encode(encoded, sizeof encoded) != mecp::EncodeResult::encoded) return;
  size_t length = strlen(encoded);
  if (length > mecp::max_bytes || !mecp::is_message(encoded)) abort();
  if (!mecp::Message::decode(encoded, again) || again.truncated()) abort();
  if (again.severity() != message.severity() || !has_codes_of(again, message)) abort();
  if (builder.encode(exact, length + 1) != mecp::EncodeResult::encoded || strcmp(exact, encoded) != 0)
    abort();
  if (builder.encode(exact, length) != mecp::EncodeResult::too_long || exact[0] != '\0') abort();
}

/* Tokens lie in the decoded text and don't overlap (§6.1 rule 6). */
void check_tokens(const mecp::Message &message, size_t length) {
  const mecp::Convention conventions[] = { mecp::Convention::app_designator,
                                           mecp::Convention::gps,
                                           mecp::Convention::timestamp,
                                           mecp::Convention::language,
                                           mecp::Convention::callsign,
                                           mecp::Convention::reference,
                                           mecp::Convention::pax,
                                           mecp::Convention::duration };
  for (size_t index = 0; index < sizeof conventions / sizeof conventions[0]; index++) {
    mecp::Span token = message.token(conventions[index]);
    if (token.length == 0) continue;
    if (token.start + token.length > length) abort();
    for (size_t other = index + 1; other < sizeof conventions / sizeof conventions[0]; other++) {
      mecp::Span later = message.token(conventions[other]);
      if (later.length && token.start < later.start + later.length &&
          later.start < token.start + token.length)
        abort();
    }
  }
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  const char *text = reinterpret_cast<const char *>(data);
  mecp::Message message;
  bool decoded = mecp::Message::decode(text, size, message);

  if (decoded != mecp::is_message(text, size)) abort();
  if (!decoded) return 0;
  const void *nul = memchr(data, '\0', size);
  check_tokens(message, nul ? static_cast<size_t>(static_cast<const uint8_t *>(nul) - data) : size);
  check_encode(message);
  return 0;
}
