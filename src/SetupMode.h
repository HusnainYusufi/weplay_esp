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
// Entered when the terminal has no settings, or when its power is switched
// on and off three times in a row (each time within 10 s of starting).
class SetupMode {
 public:
  // current: the settings in use, or nullptr if there are none. With
  // settings, setup gives up after 15 minutes and the terminal goes back to
  // work unchanged.
  SetupMode(Hmi& hmi, Store& store, const wp::Settings* current);
  // Never returns: ends in a restart.
  [[noreturn]] void run();

 private:
  Hmi& hmi_;
  Store& store_;
  const wp::Settings* current_;
};
