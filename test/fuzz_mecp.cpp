/* libFuzzer target: any bytes through mecp::Message::decode() and mecp::Builder::encode(),
 * under AddressSanitizer and UndefinedBehaviorSanitizer. The input is copied
 * to a NUL-terminated string, so a NUL in it ends the message. */
#include "mecp.h"

#include <stdlib.h>
#include <string.h>
#include <string>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  std::string input(reinterpret_cast<const char *>(data), size);
  const char *text = input.c_str();
  mecp::Message message;
  mecp::Message again;
  char encoded[mecp::max_bytes + 1] = {};
  char reencoded[mecp::max_bytes + 1] = {};
  bool decoded = mecp::Message::decode(text, message);

  if (decoded != mecp::is_message(text)) abort();
  if (!decoded || mecp::Builder(message).encode(encoded, sizeof encoded) != mecp::EncodeResult::encoded)
    return 0;
  /* A canonical form decodes and encodes to itself. */
  if (!mecp::Message::decode(encoded, again) ||
      mecp::Builder(again).encode(reencoded, sizeof reencoded) != mecp::EncodeResult::encoded ||
      strcmp(encoded, reencoded) != 0)
    abort();
  return 0;
}
