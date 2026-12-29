#include "Terminal.h"

#include <Arduino.h>
#include <user_interface.h>

#include "Log.h"
#include "OfflinePolicy.h"
#include "Discovery.h"
#include "Protocol.h"
#include "SetupMode.h"
#include "config.h"

using wp::CardId;
using wp::Outcome;
using wp::TxnRecord;

namespace {

Terminal* gTerminal = nullptr;

constexpr uint32_t kBadFrameGraceMs = 300;  // a good frame this soon means the read was fine
constexpr uint32_t kReadyRefreshMs = 60000;  // keeps the RSSI figure current
constexpr uint32_t kBootScreenMs = 10000;
constexpr uint32_t kBootCountClearMs = 10000;  // a start this long ago was not a quick one
constexpr uint8_t kUnansweredBeforeSearch = 3;
constexpr uint32_t kDiscoverSpacingMs = 60000;
constexpr uint32_t kDiscoverTimeoutMs = 1500;

// Signed difference: a `now` read before `last` was stamped counts as not
// due, instead of wrapping to ~49 days.
bool due(uint32_t now, uint32_t last, uint32_t interval) {
  return static_cast<int32_t>(now - last) >= static_cast<int32_t>(interval);
}

// Only power-on and reset-pin starts can be someone asking for setup: a
// crash or a restart after an update must never open setup by itself.
wp::StartKind startKind() {
  switch (ESP.getResetInfoPtr()->reason) {
    case REASON_DEFAULT_RST:
      return wp::StartKind::PowerOn;
    case REASON_EXT_SYS_RST:
      return wp::StartKind::ResetButton;
    default:
      return wp::StartKind::Other;
  }
}

uint32_t nextBackoff(uint32_t current) {
  if (current == 0) return 2000;
  return current >= cfg::kRetryBackoffMaxMs / 2 ? cfg::kRetryBackoffMaxMs : current * 2;
}

}  // namespace

Terminal::Terminal()
    : api_(clock_), gate_(wp::TapGate::Config{cfg::kPresenceGapMs, cfg::kTapCooldownMs}) {}

void Terminal::begin() {
  gTerminal = this;
  // Coin lines low before anything else: they float until claimed.
  wp::RideConfig pins = wp::defaultPulseSettings();
  pulser_.attach(pins.pulsePin1, pins.pulsePin2);

  hmi_.begin();
  hmi_.showBrand(cfg::kBrandName, cfg::kBrandUrl);
  const uint32_t brandShownMs = millis();

  storeOk_ = store_.begin();
  if (!storeOk_) LOGF("storage unavailable: plays cannot be recorded");
  enterSetupIfAsked(storeOk_ && store_.loadSettings(settings_));
  if (storeOk_ && store_.loadConfig(config_)) applyConfig(config_);
  wp::Meta meta;
  if (storeOk_ && store_.loadMeta(meta) && meta.lastEpoch != 0) {
    // There is no RTC: how long the power was off is unknown. Each start
    // without the server moves the clock on by kRestartClockStepS, saved at
    // once, so switching off and on cannot keep a cached balance fresh for
    // offline play. The server's time replaces it at the first answer.
    meta.lastEpoch += cfg::kRestartClockStepS;
    clock_.restore(meta.lastEpoch, millis());
    store_.saveMeta(meta);
  }

  io_.begin();
  reader_.begin();
  api_.begin(settings_);
  if (settings_.hubPort == 0) unanswered_ = kUnansweredBeforeSearch;  // search at once
  net_.begin(settings_, []() { gTerminal->pulser_.abort(); });  // joins Wi-Fi meanwhile

  while (millis() - brandShownMs < cfg::kBrandMs) delay(10);
  hmi_.showBoot(settings_.ssid, haveConfig_ ? config_.itemId : 0);
  lastPersistMs_ = millis();
  LOGF("%s ready", cfg::kFirmwareVersion);
}

// Setup mode when there is nothing to run on, or when someone asks for it
// with quick starts in a row, each within kBootCountClearMs of the last
// (SetupGate.h): three power cycles open setup for the Wi-Fi only; full
// setup, where a setup code can give the terminal a new identity, takes
// three presses of the reset button inside the case.
void Terminal::enterSetupIfAsked(bool haveSettings) {
  wp::SetupAccess access = haveSettings ? wp::SetupAccess::None : wp::SetupAccess::Full;
  if (storeOk_) {
    wp::StartCounts counts = store_.loadStartCounts();
    access = wp::countStart(counts, startKind(), haveSettings);
    store_.saveStartCounts(counts);
    LOGF("start reason %u: %u quick starts, %u reset presses",
         static_cast<unsigned>(ESP.getResetInfoPtr()->reason), static_cast<unsigned>(counts.starts),
         static_cast<unsigned>(counts.resets));
  }
  if (access == wp::SetupAccess::None) return;
  if (storeOk_) store_.clearBootCount();
  SetupMode setup(hmi_, store_, haveSettings ? &settings_ : nullptr, access == wp::SetupAccess::Full);
  setup.run();  // ends in a restart
}

void Terminal::loop() {
  if (!bootCountCleared_ && millis() > kBootCountClearMs) {
    bootCountCleared_ = true;
    if (storeOk_) store_.clearBootCount();
  }
  handleReader(millis());
  // Read the time again: a tap handled above may have blocked for seconds.
  uint32_t now = millis();
  if (state_ == State::Presenting) {
    tickPresentation(now);
    return;
  }

  // Idle.
  if (badFramePending_ && due(now, badFrameMs_, kBadFrameGraceMs)) {
    badFramePending_ = false;
    Outcome o;
    o.screens[0] = wp::tapAgainScreen();
    o.screenCount = 1;
    present(o, nullptr, 0);
    return;
  }
  if (online_ && !net_.connected()) setOnline(false);
  if (due(now, lastRedemptionPollMs_, cfg::kRedemptionPollMs)) {
    lastRedemptionPollMs_ = now;
    wp::RedemptionCounts counts;
    if (io_.pollRedemption(counts)) {
      onGameFinished(counts);
      return;
    }
  }
  if (readyDirty_ || due(now, lastReadyMs_, kReadyRefreshMs)) showReady();
  net_.handleOta();
  background(now);
}

// ---- taps ---------------------------------------------------------------

void Terminal::handleReader(uint32_t now) {
  auto event = reader_.poll();
  if (event == wp::CardFrameParser::Event::BadFrame) {
    if (state_ == State::Idle && !badFramePending_) {
      badFramePending_ = true;
      badFrameMs_ = now;
    }
    return;
  }
  if (event != wp::CardFrameParser::Event::Card) return;
  badFramePending_ = false;  // the card read fine after all
  CardId card = reader_.card();
  if (gate_.onRead(card, now, state_ == State::Idle)) {
    lastTapMs_ = now;
    onTap(card);
  }
}

void Terminal::onTap(const CardId& card) {
  LOGF("tap %s", card.number);
  presentScreen(wp::pleaseWaitScreen());
  uint32_t removeAfterRide = 0;
  Outcome outcome = authorize(card, removeAfterRide);
  if (outcome.ride) lastRideCard_ = card;
  present(outcome, &card, removeAfterRide);
}

Outcome Terminal::authorize(const CardId& card, uint32_t& removeAfterRideSeq) {
  removeAfterRideSeq = 0;
  if (!haveConfig_) return wp::planRideUnavailable();
  if (!storeOk_ || !store_.canAppend()) return wp::planTransactionError();

  TxnRecord record = newRecord(TxnRecord::Kind::Play);
  record.card = card;
  record.amountMinor = config_.priceMinor;

  if (!online_) return settleOffline(record, false);

  record.state = TxnRecord::State::Pending;
  if (!store_.append(record)) return wp::planTransactionError();
  Api::PlayReply reply;
  Api::Reply r = api_.postPlay(record, false, cfg::kPlayTimeoutMs, reply);
  noteReply(r);
  switch (r) {
    case Api::Reply::Ok:
      return settleOnline(record, reply, removeAfterRideSeq);
    case Api::Reply::Rejected:
      // The server refused the request itself (signed): nothing was charged.
      store_.remove(record.seq);
      return wp::planTransactionError();
    case Api::Reply::Unauthorized:
      // Unsigned, so it may not be the server's answer: the play may have
      // been charged on the way. No ride; keep the record as cancelled so
      // the server is told to void it once it answers signed.
      record.state = TxnRecord::State::Cancelled;
      record.synced = false;
      if (!store_.update(record)) LOGF("journal update failed for %s", record.txnId);
      return wp::planTransactionError();
    case Api::Reply::Unknown:
    default:
      // The server may have charged the card or not. Decide offline; the
      // record settles it later under the same transaction id.
      return settleOffline(record, true);
  }
}

Outcome Terminal::settleOnline(TxnRecord& record, const Api::PlayReply& reply,
                               uint32_t& removeAfterRideSeq) {
  cacheOnlineResult(record.card, reply);
  // The price on screen is one the ride no longer has (nothing was
  // charged): fetch the config now, so the next tap shows the right one. A
  // failed fetch retries at the usual pace.
  if (reply.result.code == wp::PlayResult::PriceNotAvailable) configDue_ = true;
  if (wp::givesRide(reply.result.code)) {
    // The server has the play. Mark it so a power cut during the ride does
    // not void it at the next boot; drop it once the ride has been given.
    record.state = TxnRecord::State::Committed;
    record.synced = true;
    if (!store_.update(record)) LOGF("journal update failed for %s", record.txnId);
    removeAfterRideSeq = record.seq;
  } else {
    store_.remove(record.seq);
  }
  return wp::planPlay(reply.result, config_.settleMs);
}

Outcome Terminal::settleOffline(TxnRecord& record, bool recordWritten) {
  wp::CardEntry entry;
  bool known = store_.findCard(record.card, entry);
  // The owner's limit (offline_grace_plays); 0: no offline play at all.
  const wp::OfflineLimits limits{cfg::kOfflineMaxAgeS, config_.offlinePlays};
  wp::OfflineDecision decision =
      wp::decideOffline(known ? &entry : nullptr, config_.priceMinor, clock_.valid(),
                        clock_.now(millis()), limits);
  // A ride the server has paused or closed is not sold offline either.
  if (decision == wp::OfflineDecision::Approve && config_.status != wp::RideConfig::kStatusReady) {
    decision = wp::OfflineDecision::NotEligible;
  }
  LOGF("offline decision %u", static_cast<unsigned>(decision));

  if (decision == wp::OfflineDecision::Approve) {
    record.state = TxnRecord::State::Committed;
    record.synced = false;
    bool stored = recordWritten ? store_.update(record) : store_.append(record);
    if (!stored) {
      // No durable record, no ride. A Pending record left behind is voided
      // by the sync.
      return wp::planTransactionError();
    }
    wp::applyOfflinePlay(entry, config_.priceMinor);
    if (!store_.putCard(entry)) LOGF("card cache write failed");
    return wp::planOffline(decision, entry.availableMinor(), config_.redemptionInfo,
                           config_.settleMs);
  }
  if (recordWritten) {
    // No ride: the server must void anything it may have charged.
    record.state = TxnRecord::State::Cancelled;
    record.synced = false;
    if (!store_.update(record)) LOGF("journal update failed; stays pending, voided later");
  }
  return wp::planOffline(decision, known ? entry.availableMinor() : 0, config_.redemptionInfo,
                         config_.settleMs);
}

void Terminal::cacheOnlineResult(const CardId& card, const Api::PlayReply& reply) {
  const wp::PlayResult& r = reply.result;
  switch (r.code) {
    case wp::PlayResult::Approved:
    case wp::PlayResult::LowBalance: {
      if (!reply.offlineEligible) {
        store_.removeCard(card);
        return;
      }
      wp::CardEntry entry;
      if (!store_.findCard(card, entry)) entry.card = card;
      entry.balanceMinor = r.balanceMinor;
      entry.onlineEpoch = clock_.now(millis());
      entry.offlinePlays = 0;
      entry.offlineEligible = true;
      if (!store_.putCard(entry)) LOGF("card cache write failed");
      return;
    }
    case wp::PlayResult::AttemptsRemaining:  // plays, not money: never offline
    case wp::PlayResult::CardDisabled:
    case wp::PlayResult::InvalidCard:
    case wp::PlayResult::AccountNotAvailable:
      store_.removeCard(card);
      return;
    default:
      // About this ride, not the card; but a card the server says may not
      // play offline comes off the offline list whatever the reply.
      if (!reply.offlineEligible) store_.removeCard(card);
      return;
  }
}

// An offline play the server has now accepted (or refused for good) no
// longer counts against the card's cached balance.
void Terminal::releasePending(const TxnRecord& record) {
  wp::CardEntry entry;
  if (!store_.findCard(record.card, entry)) return;
  entry.pendingMinor -= record.amountMinor;
  if (entry.pendingMinor < 0) entry.pendingMinor = 0;
  store_.putCard(entry);
}

// ---- redemption ---------------------------------------------------------

void Terminal::onGameFinished(const wp::RedemptionCounts& counts) {
  LOGF("game over: board %ld dispensed %ld", static_cast<long>(counts.board),
       static_cast<long>(counts.dispensed));
  TxnRecord record = newRecord(TxnRecord::Kind::Redemption);
  record.card = lastRideCard_;
  record.board = counts.board;
  record.dispensed = counts.dispensed;
  record.etickets = counts.board > counts.dispensed ? counts.board - counts.dispensed : 0;
  record.state = TxnRecord::State::Committed;
  record.synced = false;
  bool recorded = storeOk_ && store_.canAppend() && store_.append(record);

  wp::RedemptionReply reply;
  if (online_) {
    Api::Reply r = api_.postRedemption(record, cfg::kPlayTimeoutMs, reply);
    noteReply(r);
    if (r == Api::Reply::Ok || r == Api::Reply::Rejected) {
      if (recorded) store_.remove(record.seq);
      if (r == Api::Reply::Rejected) LOGF("redemption %s refused by server", record.txnId);
    }
  }
  wp::RedemptionPlan plan =
      wp::planRedemption(counts, reply, recorded || reply.received,
                         haveConfig_ ? config_.settleMs : wp::defaultPulseSettings().settleMs);
  if (plan.outOfTicket != outOfTicket_) {
    outOfTicket_ = plan.outOfTicket;
    readyDirty_ = true;
  }
  // One game per paid play: a later game (a coin play, say) must not be
  // credited to this card.
  lastRideCard_ = CardId();
  present(plan);
}

// ---- presentation -------------------------------------------------------

void Terminal::presentScreen(const wp::Screen& screen) {
  char rssi[8];
  net_.rssiText(rssi, sizeof(rssi));
  hmi_.showScreen(screen, rssi);
}

void Terminal::present(const Outcome& outcome, const CardId* card, uint32_t removeAfterRideSeq) {
  show_ = Presentation();
  for (uint8_t i = 0; i < outcome.screenCount && i < 2; ++i) show_.screens[i] = outcome.screens[i];
  show_.count = outcome.screenCount;
  show_.indicatorCmd = outcome.indicatorCmd;
  show_.ride = outcome.ride;
  show_.removeAfterRideSeq = removeAfterRideSeq;
  show_.fromTap = card != nullptr;
  if (card != nullptr) show_.card = *card;
  state_ = State::Presenting;

  uint32_t now = millis();
  if (outcome.redemptionCmd != 0) io_.send(wp::i2c::kRedemptionAddr, outcome.redemptionCmd);
  if (show_.count > 0) presentScreen(show_.screens[0]);
  if (show_.indicatorCmd != 0) io_.send(wp::i2c::kIndicatorAddr, show_.indicatorCmd);
  if (show_.ride) {
    pulser_.start(config_.pulseMs, config_.pulses, now);
    show_.pulsing = true;
  }
  show_.stepStartMs = millis();
}

void Terminal::present(const wp::RedemptionPlan& plan) {
  show_ = Presentation();
  for (uint8_t i = 0; i < plan.screenCount; ++i) show_.screens[i] = plan.screens[i];
  show_.count = plan.screenCount;
  state_ = State::Presenting;
  if (show_.count > 0) presentScreen(show_.screens[0]);
  show_.stepStartMs = millis();
}

void Terminal::tickPresentation(uint32_t now) {
  if (show_.pulsing) {
    if (pulser_.tick(now)) return;
    show_.pulsing = false;
    // The ride has been given: an online-approved record is done with.
    if (show_.removeAfterRideSeq != 0) store_.remove(show_.removeAfterRideSeq);
    show_.stepStartMs = now;  // the result screen's hold starts after the last pulse
    return;
  }
  if (show_.index < show_.count && !due(now, show_.stepStartMs, show_.screens[show_.index].holdMs)) {
    return;
  }
  ++show_.index;
  if (show_.index < show_.count) {
    presentScreen(show_.screens[show_.index]);
    show_.stepStartMs = millis();
    return;
  }
  finishPresentation(now);
}

void Terminal::finishPresentation(uint32_t now) {
  if (show_.fromTap) gate_.onHandled(show_.card, now);
  // Frames read while busy are stale: a card still in the field shows up
  // again within the presence gap and is recognised as the same tap.
  reader_.discard();
  badFramePending_ = false;
  state_ = State::Idle;
  readyDirty_ = true;
}

// ---- background ---------------------------------------------------------

void Terminal::background(uint32_t now) {
  // Leave the terminal free right after a tap: the next player is often
  // already waiting. (Measured from taps, not reads: a card left lying on
  // the reader must not starve the sync.)
  if (!due(now, lastTapMs_, cfg::kIdleQuietMs)) return;

  if (storeOk_ && clock_.valid() && due(now, lastPersistMs_, cfg::kClockPersistMs)) {
    lastPersistMs_ = now;
    wp::Meta meta;
    meta.lastEpoch = clock_.now(now);
    store_.saveMeta(meta);
  }
  if (!net_.connected() || static_cast<int32_t>(now - nextBackgroundMs_) < 0) return;
  findHubIfLost(now);

  // One call per pass, most urgent first. answered = the server replied.
  bool answered;
  if (needTime_ || due(now, lastContactMs_, cfg::kHealthIntervalMs)) {
    char rev[wp::ConfigRev::kLen + 1];
    Api::Reply r = api_.getTime(cfg::kBackgroundTimeoutMs, nullptr, 0, rev, sizeof(rev));
    noteReply(r);
    if (r == Api::Reply::Ok) {
      needTime_ = false;
      // The settings changed in the portal since the last fetch.
      if (configRev_.onTime(rev)) configDue_ = true;
    }
    answered = r == Api::Reply::Ok;
  } else if (configDue_ || due(now, lastConfigMs_, cfg::kConfigIntervalMs)) {
    answered = refreshConfig();
  } else if (storeOk_ && online_ && store_.openCount() > 0) {
    answered = syncOne();
  } else {
    return;
  }
  backoffMs_ = answered ? 0 : nextBackoff(backoffMs_);
  nextBackgroundMs_ = millis() + (answered ? cfg::kSyncSpacingMs : backoffMs_);
}

// The hub may have a new address (a DHCP lease, a new PC): after a few calls
// in a row with no answer, ask the network where it is now. Any host can
// answer the search, so an address is used only once the hub has proved it
// with a signed reply; until then the last proven one stays.
void Terminal::findHubIfLost(uint32_t now) {
  if (unanswered_ < kUnansweredBeforeSearch) return;
  if (lastDiscoverMs_ != 0 && !due(now, lastDiscoverMs_, kDiscoverSpacingMs)) return;
  lastDiscoverMs_ = now == 0 ? 1 : now;
  HubAddress found[kMaxHubAnswers];
  size_t count = discoverHubs(found, kDiscoverTimeoutMs);
  for (size_t i = 0; i < count; ++i) {
    if (!proveHub(api_, found[i], cfg::kBackgroundTimeoutMs)) continue;
    bool moved = memcmp(found[i].ip, settings_.hubIp, sizeof(settings_.hubIp)) != 0 ||
                 found[i].port != settings_.hubPort;
    if (moved) {
      memcpy(settings_.hubIp, found[i].ip, sizeof(settings_.hubIp));
      settings_.hubPort = found[i].port;
      if (storeOk_ && !store_.saveSettings(settings_)) LOGF("hub address save failed");
    }
    noteReply(Api::Reply::Ok);
    backoffMs_ = 0;
    nextBackgroundMs_ = millis();
    return;
  }
  api_.setHub(settings_.hubIp, settings_.hubPort);
}

// Sends the oldest journal record. Returns whether the server answered.
bool Terminal::syncOne() {
  TxnRecord record;
  if (!store_.oldest(record)) return true;  // nothing left after all
  Api::Reply r;
  bool committedPlay = record.kind == TxnRecord::Kind::Play &&
                       record.state == TxnRecord::State::Committed;
  if (record.kind == TxnRecord::Kind::Redemption) {
    wp::RedemptionReply ignored;
    r = api_.postRedemption(record, cfg::kBackgroundTimeoutMs, ignored);
  } else if (committedPlay) {
    Api::PlayReply ignored;
    r = api_.postPlay(record, true, cfg::kBackgroundTimeoutMs, ignored);
  } else {
    // Cancelled, or Pending left behind by a failed write: no ride was given.
    r = api_.voidPlay(record, cfg::kBackgroundTimeoutMs);
  }
  noteReply(r);
  if (r != Api::Reply::Ok && r != Api::Reply::Rejected) return false;
  // Rejected is final (e.g. the id was already voided): retrying cannot
  // change it, and a stuck record would hold up every one behind it.
  if (r == Api::Reply::Rejected) LOGF("record %s refused by server; dropped", record.txnId);
  if (store_.remove(record.seq) && committedPlay) releasePending(record);
  return true;
}

bool Terminal::refreshConfig() {
  wp::RideConfig fresh;
  char rev[wp::ConfigRev::kLen + 1];
  Api::Reply r = api_.getConfig(cfg::kBackgroundTimeoutMs, fresh, rev, sizeof(rev));
  noteReply(r);
  if (r != Api::Reply::Ok && r != Api::Reply::Rejected) return false;  // retried after the backoff
  lastConfigMs_ = millis();
  configDue_ = false;
  // Refused (invalid, or no ride yet) counts too: not fetched again until
  // its revision changes or the 30 minutes are up.
  configRev_.onFetched(rev);
  if (r != Api::Reply::Ok) return true;  // invalid config: keep running the one we have

  uint8_t a[wp::kRideConfigSize];
  uint8_t b[wp::kRideConfigSize];
  bool changed = !haveConfig_ ||
                 wp::encodeRideConfig(fresh, a, sizeof(a)) !=
                     wp::encodeRideConfig(config_, b, sizeof(b)) ||
                 memcmp(a, b, sizeof(a)) != 0;
  if (!changed) return true;
  if (storeOk_ && !store_.saveConfig(fresh)) LOGF("config save failed");
  applyConfig(fresh);
  return true;
}

void Terminal::applyConfig(const wp::RideConfig& config) {
  config_ = config;
  haveConfig_ = true;
  pulser_.attach(config_.pulsePin1, config_.pulsePin2);
  readyDirty_ = true;
}

void Terminal::noteReply(Api::Reply reply) {
  // Only a signed reply shows the hub is where we think it is. A 401 is
  // unsigned: a host that took over the hub's address could send nothing
  // else, and it must not stop the terminal looking for the real hub.
  if (reply == Api::Reply::Unknown || reply == Api::Reply::Unauthorized) {
    if (unanswered_ < 255) ++unanswered_;
  } else {
    unanswered_ = 0;
  }
  switch (reply) {
    case Api::Reply::Ok:
    case Api::Reply::Rejected:
      lastContactMs_ = millis();
      setOnline(true);
      break;
    case Api::Reply::Unauthorized:
      // Most likely our clock drifted out of the server's window.
      lastContactMs_ = millis();
      needTime_ = true;
      break;
    case Api::Reply::Unknown:
      setOnline(false);
      break;
  }
}

void Terminal::setOnline(bool online) {
  if (online == online_) return;
  online_ = online;
  readyDirty_ = true;
  LOGF("server %s", online ? "reachable" : "unreachable");
}

void Terminal::showReady() {
  uint32_t now = millis();
  // Give Wi-Fi a moment at boot before the "no server" banner replaces the
  // boot page, as the original did while it connected.
  if (!haveConfig_ && !net_.connected() && now < kBootScreenMs) return;
  readyDirty_ = false;
  lastReadyMs_ = now;
  char rssi[8];
  net_.rssiText(rssi, sizeof(rssi));
  wp::ReadyScreen ready =
      wp::planReady(haveConfig_ ? &config_ : nullptr, online_, net_.connected(), outOfTicket_);
  hmi_.showReady(ready, rssi);
}

void Terminal::newTxnId(char out[TxnRecord::kIdLen + 1]) {
  uint8_t random[16];
  ESP.random(random, sizeof(random));
  wp::formatUuidV4(out, random);
}

TxnRecord Terminal::newRecord(TxnRecord::Kind kind) {
  TxnRecord record;
  record.kind = kind;
  newTxnId(record.txnId);
  record.itemId = haveConfig_ ? config_.itemId : 0;
  record.createdEpoch = clock_.valid() ? clock_.now(millis()) : 0;
  return record;
}
