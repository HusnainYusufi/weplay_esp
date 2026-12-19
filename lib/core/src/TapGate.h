#pragma once
#include <stdint.h>

#include "CardFrame.h"

namespace wp {

// Turns raw card reads into taps.
//
// The reader reports a card again and again while it sits in the field, and
// players tap twice when the screen is slow. A read becomes a tap only when:
//   * the terminal is ready for one (reads while busy are dropped, never
//     queued for later),
//   * the card was not already in the field (presence gap), and
//   * the same card was not handled within the cooldown.
// A different card is a new tap as soon as the terminal is ready, so a queue
// of players is never slowed down. Network-level duplicates are a separate
// problem, handled by the transaction id.
class TapGate {
 public:
  struct Config {
    uint32_t presenceGapMs;  // no read for this long = the card was removed
    uint32_t cooldownMs;     // same card ignored this long after it was handled
  };

  explicit TapGate(Config config) : config_(config) {}

  // A card was read. Returns true if it is a new tap to process now.
  bool onRead(const CardId& card, uint32_t nowMs, bool ready);

  // Processing of `card`'s tap ended at nowMs; starts its cooldown.
  void onHandled(const CardId& card, uint32_t nowMs);

 private:
  Config config_;
  CardId seen_;
  uint32_t seenMs_ = 0;
  CardId handled_;
  uint32_t handledMs_ = 0;
};

}  // namespace wp
