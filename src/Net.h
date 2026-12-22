#pragma once
#include <stdint.h>

#include "Settings.h"

// Wi-Fi station and OTA updates. Never blocks: the terminal keeps serving
// known cards while the access point is away (the original sat in a
// connect loop and served no one).
class Net {
 public:
  using OtaStart = void (*)();
  void begin(const wp::Settings& settings, OtaStart onOtaStart);
  bool connected() const;
  // RSSI text for the display, empty while not connected.
  void rssiText(char* out, unsigned n) const;
  // Services OTA. Call only while idle: an update takes over the loop.
  void handleOta();

 private:
  bool otaStarted_ = false;
  char hostname_[33] = {};
  char otaPassword_[33] = {};
};
