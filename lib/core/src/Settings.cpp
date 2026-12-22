#include "Settings.h"

#include <string.h>

#include "Codec.h"

namespace wp {

namespace {
constexpr uint8_t kVersion = 1;
}

bool validDeviceId(const char* id) {
  size_t n = strnlen(id, Settings::kIdLen);
  if (n == 0 || n >= Settings::kIdLen) return false;
  for (size_t i = 0; i < n; ++i) {
    char c = id[i];
    bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
    if (!ok) return false;
  }
  return true;
}

size_t encodeSettings(const Settings& s, uint8_t* out, size_t cap) {
  ByteWriter w(out, cap);
  w.u8(kVersion);
  w.text(s.ssid, Settings::kSsidLen);
  w.text(s.pass, Settings::kPassLen);
  w.text(s.deviceId, Settings::kIdLen);
  for (uint8_t b : s.key) w.u8(b);
  for (uint8_t b : s.hubIp) w.u8(b);
  w.u16(s.hubPort);
  return w.finishWithCrc();
}

bool decodeSettings(const uint8_t* in, size_t len, Settings& out) {
  if (len != kSettingsSize) return false;
  ByteReader r(in, len);
  if (!r.ok() || r.u8() != kVersion) return false;
  Settings s;
  r.text(s.ssid, Settings::kSsidLen);
  r.text(s.pass, Settings::kPassLen);
  r.text(s.deviceId, Settings::kIdLen);
  for (uint8_t& b : s.key) b = r.u8();
  for (uint8_t& b : s.hubIp) b = r.u8();
  s.hubPort = r.u16();
  if (!r.ok() || s.ssid[0] == '\0' || !validDeviceId(s.deviceId)) return false;
  out = s;
  return true;
}

}  // namespace wp
