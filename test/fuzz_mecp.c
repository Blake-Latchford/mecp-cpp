/* libFuzzer target: any bytes through mecp_decode() and mecp_encode(), under
 * AddressSanitizer and UndefinedBehaviorSanitizer. */
#include "mecp.h"

#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  const char *text = (const char *)data;
  mecp_message_t message = { 0 };
  mecp_message_t again = { 0 };
  char encoded[MECP_MAX_BYTES + 1] = { 0 };
  char reencoded[MECP_MAX_BYTES + 1] = { 0 };
  bool decoded = mecp_decode(text, size, &message);

  if (decoded != mecp_is_message(text, size)) abort();
  if (!decoded || mecp_encode(&message, encoded, sizeof encoded) != MECP_ENCODED) return 0;
  /* A canonical form decodes and encodes to itself. */
  if (!mecp_decode(encoded, strlen(encoded), &again) ||
      mecp_encode(&again, reencoded, sizeof reencoded) != MECP_ENCODED || strcmp(encoded, reencoded) != 0)
    abort();
  return 0;
}
