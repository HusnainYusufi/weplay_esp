#include "Peripherals.h"

#include <Arduino.h>
#include <Wire.h>

#include "Log.h"
#include "config.h"

namespace {
constexpr int kReadAttempts = 3;
constexpr uint32_t kCountSettleMs = 50;  // the module's reply time, as the original waited
}  // namespace

void Peripherals::begin() {
  Wire.begin(cfg::kI2cSda, cfg::kI2cScl);
  Wire.setClockStretchLimit(cfg::kI2cClockStretchUs);
}

bool Peripherals::send(uint8_t address, uint8_t command) {
  Wire.beginTransmission(address);
  Wire.write(command);
  bool ok = Wire.endTransmission() == 0;
  if (!ok) LOGF("i2c send %u <- 0x%02X failed", address, command);
  return ok;
}

bool Peripherals::read16(uint8_t address, uint16_t& value) {
  if (Wire.requestFrom(address, static_cast<uint8_t>(2)) != 2) {
    while (Wire.available() > 0) Wire.read();
    return false;
  }
  uint16_t lo = static_cast<uint8_t>(Wire.read());
  uint16_t hi = static_cast<uint8_t>(Wire.read());
  value = static_cast<uint16_t>(lo | hi << 8);
  return true;
}

bool Peripherals::readCount(uint8_t command, int32_t& count) {
  for (int attempt = 0; attempt < kReadAttempts; ++attempt) {
    uint16_t value = 0;
    if (send(wp::i2c::kRedemptionAddr, command)) {
      delay(kCountSettleMs);
      if (read16(wp::i2c::kRedemptionAddr, value) && value != wp::i2c::kRedemptionBusy) {
        count = value;
        return true;
      }
    }
  }
  return false;
}

bool Peripherals::pollRedemption(wp::RedemptionCounts& out) {
  uint16_t status = 0;
  if (!read16(wp::i2c::kRedemptionAddr, status)) return false;
  if (status != wp::i2c::kRedemptionDone) return false;
  wp::RedemptionCounts counts;
  if (!readCount(wp::i2c::kRedemptionReadBoard, counts.board) ||
      !readCount(wp::i2c::kRedemptionReadDispensed, counts.dispensed)) {
    LOGF("redemption counts unreadable; retrying next poll");
    return false;
  }
  out = counts;
  return true;
}
