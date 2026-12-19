#pragma once
#include <stdint.h>

#include "Plans.h"

// The I2C indicator (address 4) and redemption module (address 5).
class Peripherals {
 public:
  void begin();
  bool send(uint8_t address, uint8_t command);
  // A finished game, if the redemption module reports one. Counts are read
  // with retries; a read that keeps failing leaves the game for the next
  // poll instead of inventing a count (the original then used 250).
  bool pollRedemption(wp::RedemptionCounts& out);

 private:
  bool read16(uint8_t address, uint16_t& value);
  bool readCount(uint8_t command, int32_t& count);
};
