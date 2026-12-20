#pragma once
#include <stdint.h>

#include "Plans.h"

// The Nextion display on UART0, driven with the existing display project's
// pages and field names: "page N", then `Field.txt="value"`, each command
// ended with FF FF FF.
class Hmi {
 public:
  void begin();
  // The brand on the info page, while the terminal starts.
  void showBrand(const char* name, const char* url);
  void showBoot(const char* ssid, uint32_t itemId);
  void showReady(const wp::ReadyScreen& ready, const char* rssi);
  void showScreen(const wp::Screen& screen, const char* rssi);

 private:
  void command(const char* text);
  void page(uint8_t number);
  void setText(const char* field, const char* value);
};
