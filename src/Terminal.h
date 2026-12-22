#pragma once
#include <stdint.h>

#include "Api.h"
#include "CardReader.h"
#include "Clock.h"
#include "Hmi.h"
#include "Net.h"
#include "Peripherals.h"
#include "Plans.h"
#include "Pulser.h"
#include "Settings.h"
#include "Store.h"
#include "TapGate.h"

// The terminal: turns taps into plays, plays into rides, and keeps the
// server's books right whatever the network or the power does.
//
// Money rule: a ride is given only after it is on flash in the journal or
// the server has approved it, and every journal record ends up at the
// server as either a play or a void. A tap whose server call has an unknown
// outcome is decided by the offline policy and settled later under the
// same transaction id, so the server never counts it twice.
class Terminal {
 public:
  Terminal();
  void begin();
  void loop();

 private:
  enum class State : uint8_t { Idle, Presenting };

  // What is on screen and what happens next, after a tap or a game.
  struct Presentation {
    wp::Screen screens[5];
    uint8_t count = 0;
    uint8_t index = 0;
    uint8_t indicatorCmd = 0;
    bool ride = false;
    bool pulsing = false;
    uint32_t stepStartMs = 0;
    uint32_t removeAfterRideSeq = 0;  // journal record to drop once the ride is given
    bool fromTap = false;
    wp::CardId card;
  };

  void handleReader(uint32_t now);
  void onTap(const wp::CardId& card);
  wp::Outcome authorize(const wp::CardId& card, uint32_t& removeAfterRideSeq);
  wp::Outcome settleOnline(wp::TxnRecord& record, const Api::PlayReply& reply,
                           uint32_t& removeAfterRideSeq);
  wp::Outcome settleOffline(wp::TxnRecord& record, bool recordWritten);
  void cacheOnlineResult(const wp::CardId& card, const Api::PlayReply& reply);
  void releasePending(const wp::TxnRecord& record);
  void onGameFinished(const wp::RedemptionCounts& counts);

  void present(const wp::Outcome& outcome, const wp::CardId* card, uint32_t removeAfterRideSeq);
  void present(const wp::RedemptionPlan& plan);
  void presentScreen(const wp::Screen& screen);
  void tickPresentation(uint32_t now);
  void finishPresentation(uint32_t now);

  void enterSetupIfAsked(bool haveSettings);
  void findHubIfLost(uint32_t now);
  void background(uint32_t now);
  bool syncOne();
  bool refreshConfig();
  void applyConfig(const wp::RideConfig& config);
  void noteReply(Api::Reply reply);
  void setOnline(bool online);
  void showReady();
  void newTxnId(char out[wp::TxnRecord::kIdLen + 1]);
  wp::TxnRecord newRecord(wp::TxnRecord::Kind kind);

  Hmi hmi_;
  CardReader reader_;
  Peripherals io_;
  Pulser pulser_;
  Store store_;
  Net net_;
  wp::Clock clock_;
  Api api_;
  wp::TapGate gate_;

  State state_ = State::Idle;
  Presentation show_;
  wp::Settings settings_;
  wp::RideConfig config_;
  bool haveConfig_ = false;
  bool storeOk_ = false;
  bool online_ = false;
  bool needTime_ = true;
  bool outOfTicket_ = false;
  bool readyDirty_ = true;
  wp::CardId lastRideCard_;  // the player whose game the redemption module reports

  uint32_t lastTapMs_ = 0;
  uint32_t badFrameMs_ = 0;
  bool badFramePending_ = false;
  uint32_t nextBackgroundMs_ = 0;
  uint32_t backoffMs_ = 0;
  uint32_t lastContactMs_ = 0;
  uint32_t lastConfigMs_ = 0;
  bool configDue_ = true;  // fetch as soon as the server answers
  uint32_t lastPersistMs_ = 0;
  uint32_t lastRedemptionPollMs_ = 0;
  uint32_t lastReadyMs_ = 0;
  bool bootCountCleared_ = false;
  uint8_t unanswered_ = 0;       // Unknown replies in a row
  uint32_t lastDiscoverMs_ = 0;
  bool hubMoved_ = false;        // new hub address, saved once it answers signed
};
