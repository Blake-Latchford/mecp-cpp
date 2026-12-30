/* libFuzzer target: any bytes through mecp::decode() and mecp::encode(),
 * under AddressSanitizer and UndefinedBehaviorSanitizer. */
#include "mecp.h"

#include <stdlib.h>
#include <string.h>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  const char *text = reinterpret_cast<const char *>(data);
  mecp::Message message;
  mecp::Message again;
  char encoded[mecp::max_bytes + 1] = {};
  char reencoded[mecp::max_bytes + 1] = {};
  bool decoded = mecp::decode(text, size, message);

  if (decoded != mecp::is_message(text, size)) abort();
  if (!decoded ||
      mecp::encode(mecp::Builder(message), encoded, sizeof encoded) != mecp::EncodeResult::encoded)
    return 0;
  /* A canonical form decodes and encodes to itself. */
  if (!mecp::decode(encoded, strlen(encoded), again) ||
      mecp::encode(mecp::Builder(again), reencoded, sizeof reencoded) != mecp::EncodeResult::encoded ||
      strcmp(encoded, reencoded) != 0)
    abort();
  return 0;
}
