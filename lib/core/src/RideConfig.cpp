#include "RideConfig.h"

#include "Codec.h"

namespace wp {

namespace {
constexpr uint8_t kVersion = 2;
constexpr uint16_t kMinPulseMs = 20;
constexpr uint16_t kMaxPulseMs = 1000;
constexpr uint16_t kMaxSettleMs = 10000;
constexpr uint8_t kMaxPulses = 10;
constexpr int32_t kMaxPriceMinor = 10000000;  // 100,000.00

bool fail(const char** why, const char* field) {
  if (why != nullptr) *why = field;
  return false;
}
}  // namespace

RideConfig defaultPulseSettings() {
  RideConfig c;
  c.pulsePin1 = 14;
  c.pulsePin2 = 12;
  c.pulseMs = 200;
  c.settleMs = 3000;
  c.pulses = 1;
  return c;
}

bool isPulsePinAllowed(uint8_t pin) {
  // GPIO0/2 are boot straps (2 is also the card reader), 1/3 the Nextion
  // UART, 4/5 the I2C bus, 6-11 the flash chip.
  return pin == 12 || pin == 13 || pin == 14 || pin == 15 || pin == 16;
}

bool validateRideConfig(const RideConfig& c, const char** why) {
  if (c.itemId == 0) return fail(why, "item_id");
  if (c.gameName[0] == '\0') return fail(why, "game_name");
  if (c.priceMinor < 0 || c.priceMinor > kMaxPriceMinor) return fail(why, "price");
  if (!isPulsePinAllowed(c.pulsePin1)) return fail(why, "pulse_pin_1");
  if (c.pulsePin2 != kNoPin && (!isPulsePinAllowed(c.pulsePin2) || c.pulsePin2 == c.pulsePin1)) {
    return fail(why, "pulse_pin_2");
  }
  if (c.pulseMs < kMinPulseMs || c.pulseMs > kMaxPulseMs) return fail(why, "pulse_ms");
  if (c.settleMs > kMaxSettleMs) return fail(why, "settle_ms");
  if (c.pulses < 1 || c.pulses > kMaxPulses) return fail(why, "pulses");
  if (c.offlinePlays > kMaxOfflinePlays) return fail(why, "offline_grace_plays");
  return true;
}

size_t encodeRideConfig(const RideConfig& c, uint8_t* out, size_t cap) {
  ByteWriter w(out, cap);
  w.u8(kVersion);
  w.u32(c.itemId);
  w.u8(c.status);
  w.text(c.gameName, sizeof(c.gameName));
  w.text(c.unit, sizeof(c.unit));
  w.i32(c.priceMinor);
  w.u8(c.pulsePin1);
  w.u8(c.pulsePin2);
  w.u16(c.pulseMs);
  w.u16(c.settleMs);
  w.u8(c.pulses);
  w.u16(c.redemptionInfo);
  w.u8(c.offlinePlays);
  return w.finishWithCrc();
}

bool decodeRideConfig(const uint8_t* in, size_t len, RideConfig& out) {
  ByteReader r(in, len);
  if (!r.ok()) return false;
  const uint8_t version = r.u8();
  bool knownSize = (version == kVersion && len == kRideConfigSize) ||
                   (version == 1 && len == kRideConfigSizeV1);
  if (!knownSize) return false;
  RideConfig c;
  c.itemId = r.u32();
  c.status = r.u8();
  r.text(c.gameName, sizeof(c.gameName));
  r.text(c.unit, sizeof(c.unit));
  c.priceMinor = r.i32();
  c.pulsePin1 = r.u8();
  c.pulsePin2 = r.u8();
  c.pulseMs = r.u16();
  c.settleMs = r.u16();
  c.pulses = r.u8();
  c.redemptionInfo = r.u16();
  if (version >= 2) c.offlinePlays = r.u8();  // version 1 keeps the default
  if (!r.ok() || !validateRideConfig(c, nullptr)) return false;
  out = c;
  return true;
}

}  // namespace wp
