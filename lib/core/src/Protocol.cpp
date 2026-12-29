#include "Protocol.h"

#include <stdio.h>
#include <string.h>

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

bool parseHubAnnouncement(const char* msg, size_t len, uint16_t& port) {
  static const char kPrefix[] = "WEPLAY-HUB 1 ";
  const size_t prefixLen = sizeof(kPrefix) - 1;
  if (len <= prefixLen || len > prefixLen + 5 || memcmp(msg, kPrefix, prefixLen) != 0) return false;
  uint32_t value = 0;
  for (size_t i = prefixLen; i < len; ++i) {
    if (msg[i] < '0' || msg[i] > '9') return false;
    value = value * 10 + static_cast<uint32_t>(msg[i] - '0');
  }
  if (value == 0 || value > 65535) return false;
  port = static_cast<uint16_t>(value);
  return true;
}

bool parseHubAddress(const char* text, uint8_t ip[4], uint16_t& port) {
  uint8_t parsed[4];
  const char* p = text;
  for (uint8_t part = 0; part < 5; ++part) {
    uint32_t value = 0;
    uint8_t digits = 0;
    while (*p >= '0' && *p <= '9') {
      if (++digits > 5) return false;
      value = value * 10 + static_cast<uint32_t>(*p++ - '0');
    }
    if (digits == 0) return false;
    if (part < 4) {
      if (value > 255 || *p++ != (part < 3 ? '.' : ':')) return false;
      parsed[part] = static_cast<uint8_t>(value);
    } else {
      if (*p != '\0' || value == 0 || value > 65535) return false;
      memcpy(ip, parsed, sizeof(parsed));
      port = static_cast<uint16_t>(value);
    }
  }
  return true;
}

bool normalizeSetupCode(char out[kSetupCodeDigits + 1], const char* typed) {
  size_t n = 0;
  for (const char* p = typed; *p != '\0'; ++p) {
    if (*p == ' ' || *p == '-') continue;
    if (*p < '0' || *p > '9' || n == kSetupCodeDigits) return false;
    out[n++] = *p;
  }
  out[n] = '\0';
  return n == kSetupCodeDigits;
}

void makeSetupPassword(char out[kSetupPassLen + 1], const uint32_t random[kSetupPassLen]) {
  for (size_t i = 0; i < kSetupPassLen; ++i) out[i] = kSetupPassAlphabet[random[i] % kSetupPassAlphabetLen];
  out[kSetupPassLen] = '\0';
}

size_t setupRequestToSign(char* out, size_t cap, const char* tapperPubHex) {
  return fitted(snprintf(out, cap, "SETUP1\n%s", tapperPubHex), cap);
}

size_t setupPadToSign(char* out, size_t cap, const char* tapperPubHex, const char* hubPubHex) {
  return fitted(snprintf(out, cap, "SETUP1-KEY\n%s\n%s", tapperPubHex, hubPubHex), cap);
}

size_t setupReplyToSign(char* out, size_t cap, const char* tapperPubHex, const char* hubPubHex,
                        const char* deviceId, const char* keyBoxHex) {
  return fitted(snprintf(out, cap, "SETUP1-REPLY\n%s\n%s\n%s\n%s", tapperPubHex, hubPubHex, deviceId, keyBoxHex),
                cap);
}

}  // namespace wp
