#include "Text.h"

#include <stdio.h>
#include <string.h>

namespace wp {

void copyText(char* dst, size_t n, const char* src) {
  if (n == 0) return;
  size_t i = 0;
  if (src != nullptr) {
    for (; i + 1 < n && src[i] != '\0'; ++i) dst[i] = src[i];
  }
  dst[i] = '\0';
}

void formatWholeUnits(char* dst, size_t n, int32_t minor) {
  snprintf(dst, n, "%ld", static_cast<long>(minor / 100));
}

void formatMoney(char* dst, size_t n, const char* prefix, int32_t minor) {
  snprintf(dst, n, "%s%ld", prefix, static_cast<long>(minor / 100));
}

void toHex(char* dst, const uint8_t* src, size_t len) {
  static const char kDigits[] = "0123456789abcdef";
  for (size_t i = 0; i < len; ++i) {
    dst[2 * i] = kDigits[src[i] >> 4];
    dst[2 * i + 1] = kDigits[src[i] & 0x0F];
  }
  dst[2 * len] = '\0';
}

static int hexNibble(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

bool fromHex(uint8_t* dst, size_t len, const char* hex) {
  if (hex == nullptr || strlen(hex) != 2 * len) return false;
  for (size_t i = 0; i < len; ++i) {
    int hi = hexNibble(hex[2 * i]);
    int lo = hexNibble(hex[2 * i + 1]);
    if (hi < 0 || lo < 0) return false;
    dst[i] = static_cast<uint8_t>(hi << 4 | lo);
  }
  return true;
}

}  // namespace wp
