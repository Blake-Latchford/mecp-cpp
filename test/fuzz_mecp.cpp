/* libFuzzer target: any bytes through mecp::Message::decode() and mecp::Builder::encode(),
 * under AddressSanitizer and UndefinedBehaviorSanitizer. The input is copied
 * to a NUL-terminated string, so a NUL in it ends the message. */
#include "mecp.h"

#include <stdlib.h>
#include <string.h>
#include <string>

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
  mecp::EncodeResult shorter = builder.encode(exact, length);
  if (!message.tail()[0]) {
    if (shorter != mecp::EncodeResult::too_long || exact[0] != '\0') abort();
  } else if (shorter != mecp::EncodeResult::truncated || strlen(exact) >= length ||
             strncmp(exact, encoded, strlen(exact)) != 0 || !mecp::is_message(exact)) {
    abort();
  }
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  std::string input(reinterpret_cast<const char *>(data), size);
  const char *text = input.c_str();
  mecp::Message message;
  bool decoded = mecp::Message::decode(text, message);

  if (decoded != mecp::is_message(text)) abort();
  if (decoded) check_encode(message);
  return 0;
}
