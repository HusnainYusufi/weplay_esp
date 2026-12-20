#include "Hmi.h"

#include <Arduino.h>

#include "config.h"

namespace {
const uint8_t kEnd[3] = {0xFF, 0xFF, 0xFF};
}

void Hmi::begin() {
  Serial.begin(cfg::kHmiBaud);
  // The boot ROM's start-up text reaches the display too. Ending it as a
  // command makes the display drop it, so the first real command is not
  // read as part of it.
  Serial.write(kEnd, sizeof(kEnd));
}

void Hmi::command(const char* text) {
  Serial.print(text);
  Serial.write(kEnd, sizeof(kEnd));
}

void Hmi::page(uint8_t number) {
  char cmd[12];
  snprintf(cmd, sizeof(cmd), "page %u", number);
  command(cmd);
}

void Hmi::setText(const char* field, const char* value) {
  Serial.print(field);
  Serial.print(".txt=\"");
  // Text from the server ends up here: a quote or backslash would end the
  // Nextion string early and the rest would run as a command.
  for (const char* p = value; *p != '\0'; ++p) {
    char c = *p;
    Serial.print(c == '"' || c == '\\' || c < 0x20 || c > 0x7E ? ' ' : c);
  }
  Serial.print('"');
  Serial.write(kEnd, sizeof(kEnd));
}

void Hmi::showBrand(const char* name, const char* url) {
  page(3);
  setText("TitleText1", name);
  setText("Ticket", url);
  setText("RSSI3", "");
}

void Hmi::showBoot(const char* ssid, uint32_t itemId) {
  char item[12] = "";
  if (itemId != 0) snprintf(item, sizeof(item), "%lu", static_cast<unsigned long>(itemId));
  page(0);
  setText("SSID", ssid);
  setText("ItemID", item);
  setText("FVer0", cfg::kFirmwareVersion);
}

void Hmi::showReady(const wp::ReadyScreen& ready, const char* rssi) {
  if (ready.unavailable) {
    showScreen(ready.error, rssi);
    return;
  }
  page(1);
  setText("GameName", ready.gameName);
  setText("Unit", ready.unit);
  setText("GamePrice", ready.price);
  setText("TError", ready.status);
  setText("FVer", cfg::kFirmwareVersion);
  setText("RSSI", rssi);
}

void Hmi::showScreen(const wp::Screen& s, const char* rssi) {
  page(static_cast<uint8_t>(s.page));
  switch (s.page) {
    case wp::Page::Balance:
      setText("TitleText", s.line1);
      setText("BalanceValue", s.line2);
      setText("RSSI2", rssi);
      break;
    case wp::Page::Ticket:
      setText("TitleText1", s.line1);
      setText("Ticket", s.line2);
      setText("RSSI3", rssi);
      break;
    case wp::Page::Error:
      setText("ErrorMessage", s.line1);
      setText("Contact", s.line2);
      setText("To", s.line3);
      setText("RSSI4", rssi);
      break;
    default:
      break;
  }
}
