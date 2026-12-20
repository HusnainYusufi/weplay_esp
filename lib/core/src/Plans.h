#pragma once
#include <stdint.h>

#include "OfflinePolicy.h"
#include "RideConfig.h"

namespace wp {

// Names on the error page's "Contact" line. The original showed the vendor
// for faults it could not fix on site and "Admin" for the operator.
extern const char* const kSupportName;  // "Tritech Technology"
extern const char* const kAdminName;    // "Admin"

// The Nextion pages of the existing display project, by number.
enum class Page : uint8_t { Boot = 0, Ready = 1, Balance = 2, Ticket = 3, Error = 4 };

// One result screen. The lines map to the page's text fields:
//   Balance: TitleText, BalanceValue
//   Ticket:  TitleText1, Ticket
//   Error:   ErrorMessage, Contact, To
// The RSSI field of each page is filled in by the display adapter.
struct Screen {
  static constexpr unsigned kLineLen = 32;
  Page page = Page::Error;
  char line1[kLineLen] = {};
  char line2[kLineLen] = {};
  char line3[kLineLen] = {};
  uint16_t holdMs = 0;
};

// I2C peripherals as the original firmware drove them.
namespace i2c {
constexpr uint8_t kIndicatorAddr = 4;     // takes one command byte per result
constexpr uint8_t kRedemptionAddr = 5;    // ticket dispenser controller
constexpr uint8_t kIndicatorOk = 0x2A;    // after an approved play
constexpr uint8_t kIndicatorError = 0x29; // after any error screen
constexpr uint8_t kRedemptionNoTickets = 0x10;
constexpr uint8_t kRedemptionPromo = 0x0F;
constexpr uint8_t kRedemptionReadBoard = 0xFB;
constexpr uint8_t kRedemptionReadDispensed = 0xFC;
constexpr uint16_t kRedemptionDone = 0xFA;   // status: a game ended, counts ready
constexpr uint16_t kRedemptionBusy = 0xFF00; // status read while it is busy
}  // namespace i2c

// What the terminal does with the result of a tap, in order:
//   1. send redemptionCmd to the redemption module (0 = nothing),
//   2. show screens[0], send indicatorCmd to the indicator (0 = nothing),
//   3. if ride, pulse the coin lines; screens[0].holdMs starts after the
//      last pulse,
//   4. show each further screen for its holdMs.
struct Outcome {
  uint8_t redemptionCmd = 0;
  uint8_t indicatorCmd = 0;
  bool ride = false;
  Screen screens[2];
  uint8_t screenCount = 0;
};

// The server's answer to a play (legacy ErrorID codes).
struct PlayResult {
  enum Code : uint8_t {
    Approved = 1,
    PriceNotAvailable = 2,
    CardDisabled = 3,
    NonPromotionalGame = 4,
    RideDisabled = 5,
    InvalidCard = 6,
    AccountNotAvailable = 7,
    LowBalance = 8,
    AttemptsRemaining = 9,  // approved, on a card that holds plays, not money
  };
  uint8_t code = 0;
  int32_t balanceMinor = 0;  // money balance after this play
  int32_t attempts = 0;      // plays left, for code 9
  uint16_t redemptionInfo = 0;
  bool promo = false;        // free promotional play
};

bool givesRide(uint8_t code);

// Screens and side effects for a server result. settleMs is the ride's
// result hold time (the original's Balance_delay).
Outcome planPlay(const PlayResult& result, uint16_t settleMs);

// For a tap decided without the server. `balanceAfterMinor` is the cached
// balance after the play (Approve) or as cached (LowBalance).
Outcome planOffline(OfflineDecision decision, int32_t balanceAfterMinor,
                    uint16_t redemptionInfo, uint16_t settleMs);

// No ride configured yet, or the ride is closed: the original's
// "Connection Error" page.
Outcome planRideUnavailable();

// The play could not be recorded (journal full or flash failure), or the
// server refused the request itself (4xx): nothing was charged.
Outcome planTransactionError();

// The ride's controller finished a game; the redemption module reported
// how many tickets were won (board) and how many it dispensed.
struct RedemptionCounts {
  int32_t board = 0;
  int32_t dispensed = 0;
};

// The server's answer to a redemption, if it answered.
struct RedemptionReply {
  bool received = false;
  int32_t eticketsCount = 0;
  int32_t ticketBalance = 0;
};

// Up to five screens. outOfTicket is the ready screen's "Out Of Ticket" flag
// after this game.
struct RedemptionPlan {
  Screen screens[5];
  uint8_t screenCount = 0;
  bool outOfTicket = false;
};

RedemptionPlan planRedemption(const RedemptionCounts& counts, const RedemptionReply& reply,
                              bool recorded, uint16_t settleMs);

// The idle screen (page 1, or page 4 when the ride is unavailable).
struct ReadyScreen {
  bool unavailable = false;  // show `error` instead of page 1
  Screen error;
  char gameName[33] = {};
  char unit[9] = {};
  char price[16] = {};
  char status[16] = {};  // the TError field
};

// config: the cached ride config, or null if the terminal never got one.
// online: the server answered recently. wifi: the access point is joined.
ReadyScreen planReady(const RideConfig* config, bool online, bool wifi, bool outOfTicket);

Screen pleaseWaitScreen();
Screen tapAgainScreen();  // a frame was read but failed its checks

}  // namespace wp
