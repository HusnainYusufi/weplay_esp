#include "Protocol.h"

#include <stdio.h>

namespace wp {

namespace {
size_t fitted(int n, size_t cap) { return n > 0 && static_cast<size_t>(n) < cap ? n : 0; }
}  // namespace

size_t requestStringToSign(char* out, size_t cap, const char* method, const char* path,
                           uint32_t timestamp, const char* nonce, const char* bodySha256Hex) {
  int n = snprintf(out, cap, "%s\n%s\n%lu\n%s\n%s", method, path,
                   static_cast<unsigned long>(timestamp), nonce, bodySha256Hex);
  return fitted(n, cap);
}

size_t responseStringToSign(char* out, size_t cap, const char* requestSignature, int status,
                            const char* bodySha256Hex) {
  int n = snprintf(out, cap, "RESP\n%s\n%d\n%s", requestSignature, status, bodySha256Hex);
  return fitted(n, cap);
}

bool constantTimeEqual(const char* a, const char* b, size_t len) {
  uint8_t diff = 0;
  for (size_t i = 0; i < len; ++i) diff |= static_cast<uint8_t>(a[i] ^ b[i]);
  return diff == 0;
}

void formatUuidV4(char out[37], const uint8_t random[16]) {
  uint8_t b[16];
  for (int i = 0; i < 16; ++i) b[i] = random[i];
  b[6] = static_cast<uint8_t>((b[6] & 0x0F) | 0x40);  // version 4
  b[8] = static_cast<uint8_t>((b[8] & 0x3F) | 0x80);  // RFC 4122 variant
  static const char kHex[] = "0123456789abcdef";
  size_t pos = 0;
  for (int i = 0; i < 16; ++i) {
    if (i == 4 || i == 6 || i == 8 || i == 10) out[pos++] = '-';
    out[pos++] = kHex[b[i] >> 4];
    out[pos++] = kHex[b[i] & 0x0F];
  }
  out[pos] = '\0';
}

}  // namespace wp
