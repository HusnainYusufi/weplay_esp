#pragma once

#include "Hmi.h"
#include "Settings.h"
#include "Store.h"

// Wireless setup, done from a phone with nothing plugged into the terminal
// (README.md, "Setting up a terminal"). The terminal opens its own Wi-Fi
// network, shown on its display with a password; the phone joins it and gets
// a page asking for the site Wi-Fi and the setup code from the portal. The
// terminal then joins that Wi-Fi, finds the hub, swaps the code for its
// identity and key (docs/API.md, "Setup"), saves it all and restarts.
//
// Entered when the terminal has no settings, or when asked for with quick
// starts in a row (SetupGate.h). Three power cycles open it for the Wi-Fi
// only: the terminal keeps its identity, and takes only a hub that proves
// it knows it. A setup code (a new identity) needs full setup: three
// presses of the reset button inside the case, or no settings at all.
// Otherwise anyone at the power plug could pair the terminal with a hub of
// their own and have it give rides on that hub's say.
class SetupMode {
 public:
  // current: the settings in use, or nullptr if there are none. With
  // settings, setup gives up after 15 minutes and the terminal goes back to
  // work unchanged. full: a setup code may be used (always so without
  // settings).
  SetupMode(Hmi& hmi, Store& store, const wp::Settings* current, bool full);
  // Never returns: ends in a restart.
  [[noreturn]] void run();

 private:
  Hmi& hmi_;
  Store& store_;
  const wp::Settings* current_;
  bool full_;
};
