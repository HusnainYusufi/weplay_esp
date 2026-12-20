#include "Plans.h"

#include <stdio.h>

#include "Text.h"

namespace wp {

const char* const kSupportName = "Tritech Technology";
const char* const kAdminName = "Admin";

namespace {

constexpr uint16_t kLowBalanceNoticeMs = 2000;  // "Recharge Your Card" before the balance
constexpr uint16_t kTapAgainMs = 1000;
constexpr uint16_t kTicketErrorMs = 2000;
constexpr uint16_t kTransactionErrorMs = 2000;
const char* const kMoneyPrefix = "Rs. ";

Screen screen(Page page, const char* l1, const char* l2, const char* l3, uint16_t holdMs) {
  Screen s;
  s.page = page;
  copyText(s.line1, sizeof(s.line1), l1);
  copyText(s.line2, sizeof(s.line2), l2);
  copyText(s.line3, sizeof(s.line3), l3);
  s.holdMs = holdMs;
  return s;
}

Screen errorScreen(const char* message, const char* contact, uint16_t holdMs) {
  return screen(Page::Error, message, "Contact", contact, holdMs);
}

Screen balanceScreen(const char* title, int32_t balanceMinor, uint16_t holdMs) {
  char money[Screen::kLineLen];
  formatMoney(money, sizeof(money), kMoneyPrefix, balanceMinor);
  return screen(Page::Balance, title, money, "", holdMs);
}

Screen ticketScreen(const char* title, int32_t value, uint16_t holdMs) {
  char text[Screen::kLineLen];
  snprintf(text, sizeof(text), "%ld", static_cast<long>(value));
  return screen(Page::Ticket, title, text, "", holdMs);
}

Outcome withScreen(Outcome o, const Screen& s) {
  if (o.screenCount < 2) o.screens[o.screenCount++] = s;
  return o;
}

Outcome error(const char* message, const char* contact, bool noTickets, uint16_t settleMs) {
  Outcome o;
  o.redemptionCmd = noTickets ? i2c::kRedemptionNoTickets : 0;
  o.indicatorCmd = i2c::kIndicatorError;
  return withScreen(o, errorScreen(message, contact, settleMs));
}

// The original's low-balance sequence: a notice, then the balance, on the
// error page.
Outcome lowBalance(int32_t balanceMinor, uint16_t settleMs) {
  Outcome o;
  o.redemptionCmd = i2c::kRedemptionNoTickets;
  o.indicatorCmd = i2c::kIndicatorError;
  o = withScreen(o, screen(Page::Error, "Low Balance", "Recharge", "Your Card", kLowBalanceNoticeMs));
  char money[Screen::kLineLen];
  formatMoney(money, sizeof(money), kMoneyPrefix, balanceMinor);
  return withScreen(o, screen(Page::Error, "Card Balance", "", money, settleMs));
}

Outcome approved(int32_t balanceMinor, uint16_t redemptionInfo, bool promo, uint16_t settleMs) {
  Outcome o;
  if (redemptionInfo != kRedemptionTicketRide) {
    o.redemptionCmd = i2c::kRedemptionNoTickets;
  } else if (promo) {
    o.redemptionCmd = i2c::kRedemptionPromo;
  }
  o.indicatorCmd = i2c::kIndicatorOk;
  o.ride = true;
  return withScreen(o, balanceScreen("Card Balance", balanceMinor, settleMs));
}

}  // namespace

bool givesRide(uint8_t code) {
  return code == PlayResult::Approved || code == PlayResult::AttemptsRemaining;
}

Outcome planPlay(const PlayResult& r, uint16_t settleMs) {
  switch (r.code) {
    case PlayResult::Approved:
      return approved(r.balanceMinor, r.redemptionInfo, r.promo, settleMs);
    case PlayResult::AttemptsRemaining: {
      Outcome o;
      o.redemptionCmd = i2c::kRedemptionNoTickets;
      o.indicatorCmd = i2c::kIndicatorOk;
      o.ride = true;
      char attempts[Screen::kLineLen];
      snprintf(attempts, sizeof(attempts), "%ld", static_cast<long>(r.attempts));
      return withScreen(o, screen(Page::Balance, "Attempts Remaining", attempts, "", settleMs));
    }
    case PlayResult::PriceNotAvailable:
      return error("Price Not Available", kSupportName, true, settleMs);
    case PlayResult::CardDisabled:
      return error("Card Disabled", kAdminName, false, settleMs);
    case PlayResult::NonPromotionalGame:
      return error("Non Promotional Game", kAdminName, false, settleMs);
    case PlayResult::RideDisabled:
      return error("Ride Disabled", kAdminName, false, settleMs);
    case PlayResult::InvalidCard:
      return error("Invalid Card", kSupportName, true, settleMs);
    case PlayResult::AccountNotAvailable:
      return error("Account Not Available", kAdminName, true, settleMs);
    case PlayResult::LowBalance:
      return lowBalance(r.balanceMinor, settleMs);
    default:
      return planTransactionError();
  }
}

Outcome planOffline(OfflineDecision decision, int32_t balanceAfterMinor, uint16_t redemptionInfo,
                    uint16_t settleMs) {
  switch (decision) {
    case OfflineDecision::Approve:
      return approved(balanceAfterMinor, redemptionInfo, false, settleMs);
    case OfflineDecision::LowBalance:
      return lowBalance(balanceAfterMinor, settleMs);
    default:
      // The original's "Networt Issue", spelled right.
      return error("Network Issue", kAdminName, false, settleMs);
  }
}

Outcome planRideUnavailable() {
  Outcome o;
  return withScreen(o, errorScreen("Connection Error", kSupportName, kTransactionErrorMs));
}

Outcome planTransactionError() {
  // As the original: the error page for 2 s, no indicator byte.
  Outcome o;
  return withScreen(o, errorScreen("Transaction Error", kSupportName, kTransactionErrorMs));
}

RedemptionPlan planRedemption(const RedemptionCounts& c, const RedemptionReply& reply,
                              bool recorded, uint16_t settleMs) {
  RedemptionPlan p;
  auto add = [&p](const Screen& s) {
    if (p.screenCount < 5) p.screens[p.screenCount++] = s;
  };
  // A game the server will never hear about: say so, as the original did
  // when its request failed.
  if (!recorded) add(errorScreen("Ticket Trans. Error", kSupportName, kTicketErrorMs));

  if (c.dispensed >= c.board) {
    // Every ticket won came out.
    add(ticketScreen("Ticket Win", c.dispensed, settleMs));
    p.outOfTicket = false;
    return p;
  }
  // The dispenser ran out part way (or before the first ticket). Fix: the
  // original set the ready screen's "Out Of Ticket" flag only when some
  // tickets came out; an empty dispenser is out of tickets too.
  p.outOfTicket = true;
  if (c.dispensed == 0) {
    add(errorScreen("Out Of Ticket", kAdminName, settleMs));
  } else {
    add(errorScreen("Ticket END", kAdminName, settleMs));
    add(ticketScreen("Ticket Win", c.dispensed, settleMs));
  }
  // The shortfall was credited as e-tickets: show them once the server
  // has confirmed it.
  if (reply.received && reply.eticketsCount > 0 && reply.ticketBalance > 0) {
    add(ticketScreen("E-Ticket Win", reply.eticketsCount, settleMs));
    add(ticketScreen("Ticket Balance", reply.ticketBalance, settleMs));
  }
  return p;
}

ReadyScreen planReady(const RideConfig* config, bool online, bool wifi, bool outOfTicket) {
  ReadyScreen r;
  if (config == nullptr) {
    // Nothing to sell yet: the original's no-server banner.
    copyText(r.gameName, sizeof(r.gameName), wifi ? "Server Ping Failed" : "Network Issue");
    copyText(r.price, sizeof(r.price), "Wait!");
    return r;
  }
  if (config->status != RideConfig::kStatusReady && config->status != RideConfig::kStatusWait) {
    r.unavailable = true;
    r.error = errorScreen("Connection Error", kSupportName, 0);
    return r;
  }
  copyText(r.gameName, sizeof(r.gameName), config->gameName);
  copyText(r.unit, sizeof(r.unit), config->unit);
  if (config->status == RideConfig::kStatusWait) {
    copyText(r.price, sizeof(r.price), "Wait!");
  } else {
    formatWholeUnits(r.price, sizeof(r.price), config->priceMinor);
  }
  // The original blocked play while offline; this firmware keeps selling to
  // known cards and only flags it.
  const char* status = outOfTicket ? "Out Of Ticket" : (online ? "" : "Offline");
  copyText(r.status, sizeof(r.status), status);
  return r;
}

Screen pleaseWaitScreen() { return screen(Page::Ticket, "Please Wait!", "", "", 0); }

Screen tapAgainScreen() { return screen(Page::Ticket, "Tap Again!", "", "", kTapAgainMs); }

}  // namespace wp
