#pragma once
#include <stdint.h>

namespace wp {

// Wall-clock estimate from the server's time and millis(). There is no RTC
// on the board. After a reboot without network the last persisted estimate
// is restored; the caller adds a fixed step for the unknown power-off time.
class Clock {
 public:
  // From the server: authoritative.
  void sync(uint32_t epoch, uint32_t nowMs);
  // From flash after a reboot: usable for offline decisions, not synced.
  void restore(uint32_t epoch, uint32_t nowMs);

  bool valid() const { return valid_; }
  bool synced() const { return synced_; }

  // Current epoch seconds (0 if not valid). Re-anchors as it goes, so the
  // estimate survives the 49.7-day millis() wrap; it must be called at
  // least once every 24 days (the terminal does so every few minutes).
  uint32_t now(uint32_t nowMs);

 private:
  uint32_t anchorEpoch_ = 0;
  uint32_t anchorMs_ = 0;
  bool valid_ = false;
  bool synced_ = false;
};

}  // namespace wp
