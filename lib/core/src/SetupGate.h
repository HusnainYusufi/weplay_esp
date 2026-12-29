#pragma once
#include <stdint.h>

namespace wp {

// Which setup a start opens (src/Terminal.cpp). Anyone at the power plug can
// switch a terminal off and on; only someone who has opened the case can
// press the reset button on the board. So:
//
//   - no settings: full setup;
//   - kSetupStarts quick starts in a row (power or reset button): Wi-Fi only.
//     The terminal keeps its identity and takes only a hub that proves it
//     knows that identity, which a stranger's hub cannot;
//   - kSetupStarts reset-button presses in a row: full setup, where a setup
//     code can give the terminal a new identity.
//
// A start is quick when it comes within 10 s of the previous one: the caller
// clears the counts once the terminal has run that long, and when it enters
// setup.

enum class StartKind : uint8_t {
  PowerOn,      // REASON_DEFAULT_RST
  ResetButton,  // REASON_EXT_SYS_RST: the RST pin, inside the case
  Other,        // crash, watchdog, software restart, update
};

enum class SetupAccess : uint8_t { None, WifiOnly, Full };

constexpr uint8_t kSetupStarts = 3;

struct StartCounts {
  uint8_t starts = 0;  // quick starts in a row, of either kind
  uint8_t resets = 0;  // reset-button presses in a row
};

// Counts this start into counts and says which setup it opens. A crash or a
// restart of the terminal's own (Other) clears the counts and never opens
// setup by itself; a power-on breaks a run of reset-button presses.
SetupAccess countStart(StartCounts& counts, StartKind kind, bool haveSettings);

}  // namespace wp
