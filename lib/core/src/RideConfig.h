#pragma once
#include <stddef.h>
#include <stdint.h>

namespace wp {

constexpr uint8_t kNoPin = 0xFF;

// What the server provisions for this ride (the original's GetRideVariables
// + RideItemByItemId, merged). Cached on flash so the terminal can run
// offline and after a reboot without the server.
struct RideConfig {
  // Legacy RideItem status: 1 = ready, 3 = "Wait!" shown, anything else =
  // ride unavailable ("Connection Error").
  static constexpr uint8_t kStatusReady = 1;
  static constexpr uint8_t kStatusWait = 3;

  uint32_t itemId = 0;
  uint8_t status = 0;
  char gameName[33] = {};
  char unit[9] = {};          // currency label on the ready screen, "Rs."
  int32_t priceMinor = 0;     // price per play, minor units (paisa)
  uint8_t pulsePin1 = kNoPin;
  uint8_t pulsePin2 = kNoPin;
  uint16_t pulseMs = 0;       // high and low time of each coin pulse
  uint16_t settleMs = 0;      // the original's Balance_delay: result screen hold
  uint8_t pulses = 0;         // coin pulse rounds per play
  // The ride's ticket mode, as the legacy RedemptionInfo. 15 = ticket ride:
  // the redemption module is left armed after a paid play. Online, the play
  // response's value wins; offline, this cached one is used.
  uint16_t redemptionInfo = 0;
};

constexpr uint16_t kRedemptionTicketRide = 15;

// The values in the original unit's EEPROM (dump at flash 0x3FB000): pins
// 14 and 12, 200 ms pulses, 3000 ms balance delay, 1 pulse.
RideConfig defaultPulseSettings();

// Checks a config from the server before it can drive the coin lines.
// Pins must be on the board's free GPIOs (12, 13, 14, 15, 16); timings and
// counts must be within hard limits. A config that fails is rejected whole:
// a compromised or buggy server cannot pick a pin or dump free credit.
// On failure `why` names the first bad field.
bool validateRideConfig(const RideConfig& config, const char** why);

bool isPulsePinAllowed(uint8_t pin);

constexpr size_t kRideConfigSize = 65;
size_t encodeRideConfig(const RideConfig& config, uint8_t* out, size_t cap);
bool decodeRideConfig(const uint8_t* in, size_t len, RideConfig& out);

}  // namespace wp
