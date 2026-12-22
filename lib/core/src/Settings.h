#pragma once
#include <stddef.h>
#include <stdint.h>

namespace wp {

// What wireless setup stores on the terminal (src/SetupMode.cpp): the site's
// Wi-Fi, the identity and key the hub handed over, and where the hub was
// last found. Nothing site-specific is compiled in, so one firmware image
// serves every terminal.
struct Settings {
  static constexpr size_t kSsidLen = 33;  // 32 + NUL
  static constexpr size_t kPassLen = 65;  // 64 + NUL (WPA2 passphrase max 63, PSK 64 hex)
  static constexpr size_t kIdLen = 65;    // 64 + NUL

  char ssid[kSsidLen] = {};
  char pass[kPassLen] = {};
  char deviceId[kIdLen] = {};
  uint8_t key[32] = {};
  uint8_t hubIp[4] = {};  // 0.0.0.0: not found yet
  uint16_t hubPort = 0;
};

constexpr size_t kSettingsSize = 1 + Settings::kSsidLen + Settings::kPassLen + Settings::kIdLen + 32 + 4 + 2 + 4;

size_t encodeSettings(const Settings& s, uint8_t* out, size_t cap);
// False unless the record is intact and complete (Wi-Fi, a valid id).
bool decodeSettings(const uint8_t* in, size_t len, Settings& out);

// The backend's device id rule: [A-Za-z0-9_-]{1,64}.
bool validDeviceId(const char* id);

}  // namespace wp
