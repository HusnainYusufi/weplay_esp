// Host tests for lib/core: pio test -e native
#include <string.h>
#include <unity.h>

#include "CardFrame.h"
#include "Clock.h"
#include "Codec.h"
#include "ConfigRev.h"
#include "OfflinePolicy.h"
#include "Plans.h"
#include "Protocol.h"
#include "PulseTrain.h"
#include "Records.h"
#include "RideConfig.h"
#include "Settings.h"
#include "SetupGate.h"
#include "TapGate.h"
#include "Text.h"

using namespace wp;

void setUp() {}
void tearDown() {}

namespace {

CardFrameParser::Event feedAll(CardFrameParser& p, const char* bytes, size_t n) {
  CardFrameParser::Event last = CardFrameParser::Event::None;
  for (size_t i = 0; i < n; ++i) {
    CardFrameParser::Event e = p.feed(static_cast<uint8_t>(bytes[i]));
    if (e != CardFrameParser::Event::None) last = e;
  }
  return last;
}

CardId card(const char* number) {
  CardId c;
  copyText(c.number, sizeof(c.number), number);
  return c;
}

RideConfig validConfig() {
  RideConfig c = defaultPulseSettings();
  c.itemId = 1271;
  c.status = RideConfig::kStatusReady;
  copyText(c.gameName, sizeof(c.gameName), "Bumper Cars");
  copyText(c.unit, sizeof(c.unit), "Rs.");
  c.priceMinor = 15000;
  return c;
}

}  // namespace

// ---- card frames ---------------------------------------------------------

void test_frame_valid_gives_legacy_number() {
  CardFrameParser p;
  const char frame[] = "\x02" "0F0016D8C3" "02" "\x03";
  TEST_ASSERT_EQUAL(static_cast<int>(CardFrameParser::Event::Card),
                    static_cast<int>(feedAll(p, frame, sizeof(frame) - 1)));
  TEST_ASSERT_EQUAL_STRING("24870484849546856675113103", p.card().number);
  TEST_ASSERT_EQUAL_UINT(CardId::kLen, strlen(p.card().number));
}

void test_frame_bad_checksum_rejected() {
  CardFrameParser p;
  const char frame[] = "\x02" "0F0016D8C3" "03" "\x03";
  TEST_ASSERT_EQUAL(static_cast<int>(CardFrameParser::Event::BadFrame),
                    static_cast<int>(feedAll(p, frame, sizeof(frame) - 1)));
}

void test_frame_crlf_without_checksum_gives_legacy_number() {
  // The E-Red terminals' reader: CR LF in place of the checksum.
  CardFrameParser p;
  const char frame[] = "\x02" "0F0016D8C3" "\r\n" "\x03";
  TEST_ASSERT_EQUAL(static_cast<int>(CardFrameParser::Event::Card),
                    static_cast<int>(feedAll(p, frame, sizeof(frame) - 1)));
  TEST_ASSERT_EQUAL_STRING("24870484849546856675113103", p.card().number);
}

void test_frame_broken_line_end_rejected() {
  CardFrameParser p;
  const char crOnly[] = "\x02" "0F0016D8C3" "\r" "0" "\x03";
  TEST_ASSERT_EQUAL(static_cast<int>(CardFrameParser::Event::BadFrame),
                    static_cast<int>(feedAll(p, crOnly, sizeof(crOnly) - 1)));
  const char lfFirst[] = "\x02" "0F0016D8C3" "\n\r" "\x03";
  TEST_ASSERT_EQUAL(static_cast<int>(CardFrameParser::Event::BadFrame),
                    static_cast<int>(feedAll(p, lfFirst, sizeof(lfFirst) - 1)));
}

void test_frame_lowercase_and_missing_etx_rejected() {
  CardFrameParser p;
  const char lower[] = "\x02" "0f0016d8c3" "02" "\x03";
  TEST_ASSERT_EQUAL(static_cast<int>(CardFrameParser::Event::BadFrame),
                    static_cast<int>(feedAll(p, lower, sizeof(lower) - 1)));
  const char noEtx[] = "\x02" "0F0016D8C3" "02" "X";
  TEST_ASSERT_EQUAL(static_cast<int>(CardFrameParser::Event::BadFrame),
                    static_cast<int>(feedAll(p, noEtx, sizeof(noEtx) - 1)));
}

void test_frame_resyncs_on_stx_and_ignores_noise() {
  CardFrameParser p;
  // Noise, then a frame cut short by a new STX, then a full frame.
  const char stream[] = "zz\x03" "\x02" "0F00" "\x02" "0F0016D8C3" "02" "\x03";
  TEST_ASSERT_EQUAL(static_cast<int>(CardFrameParser::Event::Card),
                    static_cast<int>(feedAll(p, stream, sizeof(stream) - 1)));
  TEST_ASSERT_EQUAL_STRING("24870484849546856675113103", p.card().number);
}

// ---- tap gate --------------------------------------------------------------

void test_tap_held_card_is_one_tap() {
  TapGate g({600, 2500});
  CardId a = card("A");
  TEST_ASSERT_TRUE(g.onRead(a, 1000, true));
  g.onHandled(a, 1000);
  // The reader repeats the card while it stays on the reader.
  for (uint32_t t = 1100; t < 9000; t += 100) TEST_ASSERT_FALSE(g.onRead(a, t, true));
}

void test_tap_retap_needs_removal_and_cooldown() {
  TapGate g({600, 2500});
  CardId a = card("A");
  TEST_ASSERT_TRUE(g.onRead(a, 0, true));
  g.onHandled(a, 500);
  TEST_ASSERT_FALSE(g.onRead(a, 2000, true));  // removed and back, within cooldown
  TEST_ASSERT_TRUE(g.onRead(a, 3700, true));   // removed again, after cooldown
}

void test_tap_other_card_immediately_and_busy_reads_dropped() {
  TapGate g({600, 2500});
  CardId a = card("A");
  CardId b = card("B");
  TEST_ASSERT_TRUE(g.onRead(a, 0, true));
  TEST_ASSERT_FALSE(g.onRead(b, 100, false));  // busy: dropped, not queued
  g.onHandled(a, 300);
  TEST_ASSERT_FALSE(g.onRead(b, 400, true));   // b never left the field
  TEST_ASSERT_TRUE(g.onRead(b, 1200, true));   // b presented again
}

// ---- offline policy --------------------------------------------------------

void test_offline_decisions() {
  OfflineLimits lim{24 * 3600, 3};
  CardEntry e;
  e.card = card("A");
  e.balanceMinor = 30000;
  e.onlineEpoch = 1000000;
  e.offlineEligible = true;
  const uint32_t now = 1000000 + 3600;

  TEST_ASSERT_EQUAL(static_cast<int>(OfflineDecision::NoClock),
                    static_cast<int>(decideOffline(&e, 15000, false, now, lim)));
  TEST_ASSERT_EQUAL(static_cast<int>(OfflineDecision::UnknownCard),
                    static_cast<int>(decideOffline(nullptr, 15000, true, now, lim)));
  TEST_ASSERT_EQUAL(static_cast<int>(OfflineDecision::Approve),
                    static_cast<int>(decideOffline(&e, 15000, true, now, lim)));
  TEST_ASSERT_EQUAL(static_cast<int>(OfflineDecision::Stale),
                    static_cast<int>(decideOffline(&e, 15000, true, now + 24 * 3600, lim)));

  applyOfflinePlay(e, 15000);
  TEST_ASSERT_EQUAL_INT32(15000, e.availableMinor());
  applyOfflinePlay(e, 15000);
  TEST_ASSERT_EQUAL(static_cast<int>(OfflineDecision::LowBalance),
                    static_cast<int>(decideOffline(&e, 15000, true, now, lim)));

  e.pendingMinor = 0;
  e.offlinePlays = 3;
  TEST_ASSERT_EQUAL(static_cast<int>(OfflineDecision::PlayLimit),
                    static_cast<int>(decideOffline(&e, 15000, true, now, lim)));
  e.offlineEligible = false;
  TEST_ASSERT_EQUAL(static_cast<int>(OfflineDecision::NotEligible),
                    static_cast<int>(decideOffline(&e, 15000, true, now, lim)));
}

void test_offline_clock_behind_entry_counts_as_fresh() {
  OfflineLimits lim{24 * 3600, 3};
  CardEntry e;
  e.balanceMinor = 100;
  e.onlineEpoch = 5000;
  e.offlineEligible = true;
  TEST_ASSERT_EQUAL(static_cast<int>(OfflineDecision::Approve),
                    static_cast<int>(decideOffline(&e, 100, true, 4000, lim)));
}

// The owner's offline_grace_plays is the per-card limit: 0 turns offline
// play off, 10 allows ten plays before the card must be seen online.
void test_offline_limit_from_config() {
  RideConfig config = validConfig();
  TEST_ASSERT_EQUAL_UINT8(3, config.offlinePlays);  // a hub that does not send it

  CardEntry e;
  e.balanceMinor = 1000000;
  e.onlineEpoch = 1000;
  e.offlineEligible = true;

  config.offlinePlays = 0;
  OfflineLimits off{24 * 3600, config.offlinePlays};
  TEST_ASSERT_EQUAL(static_cast<int>(OfflineDecision::PlayLimit),
                    static_cast<int>(decideOffline(&e, 100, true, 2000, off)));

  config.offlinePlays = 10;
  OfflineLimits ten{24 * 3600, config.offlinePlays};
  for (int i = 0; i < 10; ++i) {
    TEST_ASSERT_EQUAL(static_cast<int>(OfflineDecision::Approve),
                      static_cast<int>(decideOffline(&e, 100, true, 2000, ten)));
    applyOfflinePlay(e, 100);
  }
  TEST_ASSERT_EQUAL(static_cast<int>(OfflineDecision::PlayLimit),
                    static_cast<int>(decideOffline(&e, 100, true, 2000, ten)));
}

// ---- records ---------------------------------------------------------------

void test_txn_roundtrip_and_crc() {
  TxnRecord r;
  r.seq = 0x12345;
  r.kind = TxnRecord::Kind::Play;
  r.state = TxnRecord::State::Committed;
  r.synced = true;
  copyText(r.txnId, sizeof(r.txnId), "0f8fad5b-d9cb-469f-a165-70867728950e");
  r.card = card("24870484849546856675113103");
  r.itemId = 1271;
  r.amountMinor = 15000;
  r.createdEpoch = 1765800000;
  uint8_t buf[kTxnRecordSize];
  TEST_ASSERT_EQUAL_UINT(kTxnRecordSize, encodeTxn(r, buf, sizeof(buf)));
  TxnRecord out;
  TEST_ASSERT_TRUE(decodeTxn(buf, sizeof(buf), out));
  TEST_ASSERT_EQUAL_UINT32(r.seq, out.seq);
  TEST_ASSERT_TRUE(out.state == TxnRecord::State::Committed);
  TEST_ASSERT_TRUE(out.synced);
  TEST_ASSERT_EQUAL_STRING(r.txnId, out.txnId);
  TEST_ASSERT_EQUAL_STRING(r.card.number, out.card.number);
  TEST_ASSERT_EQUAL_INT32(15000, out.amountMinor);

  buf[40] ^= 0x01;  // one flipped bit
  TEST_ASSERT_FALSE(decodeTxn(buf, sizeof(buf), out));
  uint8_t zeros[kTxnRecordSize] = {};
  TEST_ASSERT_FALSE(decodeTxn(zeros, sizeof(zeros), out));  // empty slot
  TEST_ASSERT_EQUAL_UINT(0, encodeTxn(r, buf, kTxnRecordSize - 1));  // too small
}

void test_card_and_meta_roundtrip() {
  CardEntry e;
  e.card = card("24870484849546856675113103");
  e.balanceMinor = -500;
  e.pendingMinor = 15000;
  e.onlineEpoch = 1765800000;
  e.offlinePlays = 2;
  e.offlineEligible = true;
  uint8_t buf[kCardEntrySize];
  TEST_ASSERT_EQUAL_UINT(kCardEntrySize, encodeCard(e, buf, sizeof(buf)));
  CardEntry out;
  TEST_ASSERT_TRUE(decodeCard(buf, sizeof(buf), out));
  TEST_ASSERT_EQUAL_INT32(-500, out.balanceMinor);
  TEST_ASSERT_EQUAL_INT32(15000, out.pendingMinor);
  TEST_ASSERT_EQUAL_UINT8(2, out.offlinePlays);
  TEST_ASSERT_TRUE(out.offlineEligible);
  TEST_ASSERT_TRUE(out.card == e.card);

  Meta m;
  m.lastEpoch = 1765800123;
  uint8_t mb[kMetaSize];
  TEST_ASSERT_EQUAL_UINT(kMetaSize, encodeMeta(m, mb, sizeof(mb)));
  Meta mo;
  TEST_ASSERT_TRUE(decodeMeta(mb, sizeof(mb), mo));
  TEST_ASSERT_EQUAL_UINT32(1765800123, mo.lastEpoch);
}

void test_crc32_known_value() {
  const char* s = "123456789";
  TEST_ASSERT_EQUAL_HEX32(0xCBF43926, crc32(reinterpret_cast<const uint8_t*>(s), 9));
}

// ---- ride config -----------------------------------------------------------

void test_ride_config_validation() {
  const char* why = nullptr;
  RideConfig c = validConfig();
  TEST_ASSERT_TRUE(validateRideConfig(c, &why));

  RideConfig bad = c;
  bad.pulsePin1 = 2;  // the card reader's pin
  TEST_ASSERT_FALSE(validateRideConfig(bad, &why));
  TEST_ASSERT_EQUAL_STRING("pulse_pin_1", why);
  bad = c;
  bad.pulsePin2 = bad.pulsePin1;
  TEST_ASSERT_FALSE(validateRideConfig(bad, &why));
  bad = c;
  bad.pulseMs = 5;
  TEST_ASSERT_FALSE(validateRideConfig(bad, &why));
  bad = c;
  bad.pulses = 0;
  TEST_ASSERT_FALSE(validateRideConfig(bad, &why));
  bad = c;
  bad.pulsePin2 = kNoPin;  // a single coin line is allowed
  TEST_ASSERT_TRUE(validateRideConfig(bad, &why));
  bad = c;
  bad.offlinePlays = 0;
  TEST_ASSERT_TRUE(validateRideConfig(bad, &why));
  bad.offlinePlays = kMaxOfflinePlays;
  TEST_ASSERT_TRUE(validateRideConfig(bad, &why));
  bad.offlinePlays = kMaxOfflinePlays + 1;
  TEST_ASSERT_FALSE(validateRideConfig(bad, &why));
  TEST_ASSERT_EQUAL_STRING("offline_grace_plays", why);
}

void test_ride_config_roundtrip() {
  RideConfig c = validConfig();
  c.redemptionInfo = kRedemptionTicketRide;
  uint8_t buf[kRideConfigSize];
  TEST_ASSERT_EQUAL_UINT(kRideConfigSize, encodeRideConfig(c, buf, sizeof(buf)));
  RideConfig out;
  TEST_ASSERT_TRUE(decodeRideConfig(buf, sizeof(buf), out));
  TEST_ASSERT_EQUAL_STRING("Bumper Cars", out.gameName);
  TEST_ASSERT_EQUAL_INT32(15000, out.priceMinor);
  TEST_ASSERT_EQUAL_UINT16(kRedemptionTicketRide, out.redemptionInfo);
  TEST_ASSERT_EQUAL_UINT8(14, out.pulsePin1);
  TEST_ASSERT_EQUAL_UINT8(kDefaultOfflinePlays, out.offlinePlays);

  c.offlinePlays = 0;
  encodeRideConfig(c, buf, sizeof(buf));
  TEST_ASSERT_TRUE(decodeRideConfig(buf, sizeof(buf), out));
  TEST_ASSERT_EQUAL_UINT8(0, out.offlinePlays);
  c.offlinePlays = 7;
  encodeRideConfig(c, buf, sizeof(buf));
  TEST_ASSERT_TRUE(decodeRideConfig(buf, sizeof(buf), out));
  TEST_ASSERT_EQUAL_UINT8(7, out.offlinePlays);
  TEST_ASSERT_FALSE(decodeRideConfig(buf, sizeof(buf) - 1, out));
  TEST_ASSERT_EQUAL_UINT(0, encodeRideConfig(c, buf, sizeof(buf) - 1));
}

// A config saved by firmware before 1.3.0 (version 1, no offline limit)
// still loads after the update, with the limit terminals always had.
void test_ride_config_v1_record_still_loads() {
  RideConfig c = validConfig();
  uint8_t v1[kRideConfigSizeV1];
  ByteWriter w(v1, sizeof(v1));
  w.u8(1);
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
  w.u16(kRedemptionTicketRide);
  TEST_ASSERT_EQUAL_UINT(kRideConfigSizeV1, w.finishWithCrc());

  RideConfig out;
  out.offlinePlays = 9;
  TEST_ASSERT_TRUE(decodeRideConfig(v1, sizeof(v1), out));
  TEST_ASSERT_EQUAL_STRING("Bumper Cars", out.gameName);
  TEST_ASSERT_EQUAL_INT32(15000, out.priceMinor);
  TEST_ASSERT_EQUAL_UINT16(kRedemptionTicketRide, out.redemptionInfo);
  TEST_ASSERT_EQUAL_UINT8(kDefaultOfflinePlays, out.offlinePlays);

  // A version 1 record must have version 1's length.
  uint8_t longer[kRideConfigSize];
  ByteWriter w2(longer, sizeof(longer));
  for (size_t i = 0; i < kRideConfigSizeV1 - 4; ++i) w2.u8(v1[i]);
  w2.u8(kDefaultOfflinePlays);
  TEST_ASSERT_EQUAL_UINT(kRideConfigSize, w2.finishWithCrc());
  TEST_ASSERT_FALSE(decodeRideConfig(longer, sizeof(longer), out));
}

// ---- pulse train -----------------------------------------------------------

void test_pulse_sequence_two_pins() {
  PulseTrain t;
  t.start(14, 12, 200, 1, 0);
  TEST_ASSERT_EQUAL_UINT8(14, t.highPin());
  TEST_ASSERT_TRUE(t.tick(199));
  TEST_ASSERT_EQUAL_UINT8(14, t.highPin());
  TEST_ASSERT_TRUE(t.tick(200));
  TEST_ASSERT_EQUAL_UINT8(kNoPin, t.highPin());
  TEST_ASSERT_TRUE(t.tick(400));
  TEST_ASSERT_EQUAL_UINT8(12, t.highPin());
  TEST_ASSERT_TRUE(t.tick(600));
  TEST_ASSERT_EQUAL_UINT8(kNoPin, t.highPin());
  TEST_ASSERT_FALSE(t.tick(800));
  TEST_ASSERT_EQUAL_UINT8(kNoPin, t.highPin());
}

void test_pulse_stall_stretches_never_skips() {
  PulseTrain t;
  t.start(14, kNoPin, 100, 2, 0);
  int highPhases = 0;
  uint8_t last = kNoPin;
  // A 5 s stall in the middle: every pulse must still appear in full.
  uint32_t times[] = {0, 50, 100, 5100, 5150, 5200, 5300, 5400, 5500};
  for (uint32_t now : times) {
    t.tick(now);
    uint8_t high = t.highPin();
    if (high == 14 && last != 14) ++highPhases;
    last = high;
  }
  TEST_ASSERT_EQUAL_INT(2, highPhases);
  TEST_ASSERT_FALSE(t.running());
}

void test_pulse_stale_now_does_not_cut_first_pulse() {
  PulseTrain t;
  t.start(14, 12, 200, 1, 10000);
  TEST_ASSERT_TRUE(t.tick(6000));  // a `now` read before the train started
  TEST_ASSERT_EQUAL_UINT8(14, t.highPin());
  TEST_ASSERT_TRUE(t.tick(10199));
  TEST_ASSERT_EQUAL_UINT8(14, t.highPin());
}

// ---- clock -----------------------------------------------------------------

void test_clock_sync_restore_and_wrap() {
  Clock c;
  TEST_ASSERT_FALSE(c.valid());
  TEST_ASSERT_EQUAL_UINT32(0, c.now(0));
  c.restore(1000, 0);
  TEST_ASSERT_TRUE(c.valid());
  TEST_ASSERT_FALSE(c.synced());
  TEST_ASSERT_EQUAL_UINT32(1005, c.now(5000));
  c.sync(2000, 0xFFFFF000u);  // just before millis() wraps
  TEST_ASSERT_EQUAL_UINT32(2010, c.now(0xFFFFF000u + 10000u));  // wrapped
  c.restore(1, 0);  // a stale estimate never overrides the server's time
  TEST_ASSERT_EQUAL_UINT32(2010, c.now(0xFFFFF000u + 10000u));
  c.sync(3000, 50000);
  TEST_ASSERT_EQUAL_UINT32(3000, c.now(40000));  // stale `now`: no jump forward
  TEST_ASSERT_EQUAL_UINT32(3001, c.now(51000));
}

// ---- plans -----------------------------------------------------------------

void test_plan_approved() {
  PlayResult r;
  r.code = PlayResult::Approved;
  r.balanceMinor = 12599;
  Outcome o = planPlay(r, 3000);
  TEST_ASSERT_TRUE(o.ride);
  TEST_ASSERT_EQUAL_HEX8(i2c::kRedemptionNoTickets, o.redemptionCmd);
  TEST_ASSERT_EQUAL_HEX8(i2c::kIndicatorOk, o.indicatorCmd);
  TEST_ASSERT_EQUAL_UINT8(1, o.screenCount);
  TEST_ASSERT_TRUE(o.screens[0].page == Page::Balance);
  TEST_ASSERT_EQUAL_STRING("Card Balance", o.screens[0].line1);
  TEST_ASSERT_EQUAL_STRING("Rs. 125", o.screens[0].line2);
  TEST_ASSERT_EQUAL_UINT16(3000, o.screens[0].holdMs);

  r.redemptionInfo = kRedemptionTicketRide;
  TEST_ASSERT_EQUAL_HEX8(0, planPlay(r, 3000).redemptionCmd);  // module stays armed
  r.promo = true;
  TEST_ASSERT_EQUAL_HEX8(i2c::kRedemptionPromo, planPlay(r, 3000).redemptionCmd);
}

void test_plan_errors_and_low_balance() {
  PlayResult r;
  r.code = PlayResult::CardDisabled;
  Outcome o = planPlay(r, 3000);
  TEST_ASSERT_FALSE(o.ride);
  TEST_ASSERT_EQUAL_HEX8(0, o.redemptionCmd);
  TEST_ASSERT_EQUAL_HEX8(i2c::kIndicatorError, o.indicatorCmd);
  TEST_ASSERT_EQUAL_STRING("Card Disabled", o.screens[0].line1);
  TEST_ASSERT_EQUAL_STRING("Contact", o.screens[0].line2);
  TEST_ASSERT_EQUAL_STRING("Admin", o.screens[0].line3);

  r.code = PlayResult::InvalidCard;
  o = planPlay(r, 3000);
  TEST_ASSERT_EQUAL_HEX8(i2c::kRedemptionNoTickets, o.redemptionCmd);
  TEST_ASSERT_EQUAL_STRING("Tritech Technology", o.screens[0].line3);

  r.code = PlayResult::LowBalance;
  r.balanceMinor = 5000;
  o = planPlay(r, 3000);
  TEST_ASSERT_EQUAL_UINT8(2, o.screenCount);
  TEST_ASSERT_EQUAL_STRING("Low Balance", o.screens[0].line1);
  TEST_ASSERT_EQUAL_UINT16(2000, o.screens[0].holdMs);
  TEST_ASSERT_EQUAL_STRING("Rs. 50", o.screens[1].line3);

  r.code = 42;  // unknown to this firmware
  o = planPlay(r, 3000);
  TEST_ASSERT_FALSE(o.ride);
  TEST_ASSERT_EQUAL_STRING("Transaction Error", o.screens[0].line1);
}

void test_plan_attempts_and_offline() {
  PlayResult r;
  r.code = PlayResult::AttemptsRemaining;
  r.attempts = 4;
  Outcome o = planPlay(r, 3000);
  TEST_ASSERT_TRUE(o.ride);
  TEST_ASSERT_EQUAL_STRING("Attempts Remaining", o.screens[0].line1);
  TEST_ASSERT_EQUAL_STRING("4", o.screens[0].line2);

  o = planOffline(OfflineDecision::Approve, 7000, 0, 3000);
  TEST_ASSERT_TRUE(o.ride);
  TEST_ASSERT_EQUAL_STRING("Rs. 70", o.screens[0].line2);
  o = planOffline(OfflineDecision::UnknownCard, 0, 0, 3000);
  TEST_ASSERT_FALSE(o.ride);
  TEST_ASSERT_EQUAL_STRING("Network Issue", o.screens[0].line1);
}

void test_plan_redemption_branches() {
  RedemptionReply none;
  RedemptionPlan p = planRedemption({10, 10}, none, true, 3000);
  TEST_ASSERT_EQUAL_UINT8(1, p.screenCount);
  TEST_ASSERT_EQUAL_STRING("Ticket Win", p.screens[0].line1);
  TEST_ASSERT_EQUAL_STRING("10", p.screens[0].line2);
  TEST_ASSERT_FALSE(p.outOfTicket);

  RedemptionReply reply;
  reply.received = true;
  reply.eticketsCount = 3;
  reply.ticketBalance = 120;
  p = planRedemption({10, 7}, reply, true, 3000);
  TEST_ASSERT_TRUE(p.outOfTicket);
  TEST_ASSERT_EQUAL_UINT8(4, p.screenCount);
  TEST_ASSERT_EQUAL_STRING("Ticket END", p.screens[0].line1);
  TEST_ASSERT_EQUAL_STRING("7", p.screens[1].line2);
  TEST_ASSERT_EQUAL_STRING("E-Ticket Win", p.screens[2].line1);
  TEST_ASSERT_EQUAL_STRING("120", p.screens[3].line2);

  p = planRedemption({10, 0}, none, false, 3000);
  TEST_ASSERT_TRUE(p.outOfTicket);
  TEST_ASSERT_EQUAL_STRING("Ticket Trans. Error", p.screens[0].line1);
  TEST_ASSERT_EQUAL_STRING("Out Of Ticket", p.screens[1].line1);
}

void test_plan_ready_screen() {
  RideConfig c = validConfig();
  ReadyScreen r = planReady(&c, true, true, false);
  TEST_ASSERT_FALSE(r.unavailable);
  TEST_ASSERT_EQUAL_STRING("150", r.price);
  TEST_ASSERT_EQUAL_STRING("", r.status);
  TEST_ASSERT_EQUAL_STRING("Offline", planReady(&c, false, true, false).status);
  TEST_ASSERT_EQUAL_STRING("Out Of Ticket", planReady(&c, false, true, true).status);
  c.status = RideConfig::kStatusWait;
  TEST_ASSERT_EQUAL_STRING("Wait!", planReady(&c, true, true, false).price);
  c.status = 7;
  TEST_ASSERT_TRUE(planReady(&c, true, true, false).unavailable);
  TEST_ASSERT_EQUAL_STRING("Network Issue", planReady(nullptr, false, false, false).gameName);
}

// ---- protocol --------------------------------------------------------------

void test_strings_to_sign() {
  char out[256];
  size_t n = requestStringToSign(out, sizeof(out), "POST", "/v1/plays", 1765800000,
                                 "00112233445566778899aabbccddeeff", "abc");
  TEST_ASSERT_EQUAL_STRING("POST\n/v1/plays\n1765800000\n00112233445566778899aabbccddeeff\nabc",
                           out);
  TEST_ASSERT_EQUAL_UINT(strlen(out), n);
  responseStringToSign(out, sizeof(out), "sig", 200, "def");
  TEST_ASSERT_EQUAL_STRING("RESP\nsig\n200\ndef", out);
  TEST_ASSERT_EQUAL_UINT(0, requestStringToSign(out, 8, "POST", "/v1/plays", 1, "n", "h"));
}

void test_uuid_and_compare() {
  uint8_t ff[16];
  memset(ff, 0xFF, sizeof(ff));
  char id[37];
  formatUuidV4(id, ff);
  TEST_ASSERT_EQUAL_STRING("ffffffff-ffff-4fff-bfff-ffffffffffff", id);
  TEST_ASSERT_TRUE(constantTimeEqual("abcd", "abcd", 4));
  TEST_ASSERT_FALSE(constantTimeEqual("abcd", "abce", 4));
}

void test_money_formatting() {
  char out[16];
  formatMoney(out, sizeof(out), "Rs. ", 1299);
  TEST_ASSERT_EQUAL_STRING("Rs. 12", out);  // truncated, as the original showed it
  formatWholeUnits(out, sizeof(out), -150);
  TEST_ASSERT_EQUAL_STRING("-1", out);
}

void test_settings_roundtrip_and_checks() {
  Settings s;
  copyText(s.ssid, sizeof(s.ssid), "Park WiFi");
  copyText(s.pass, sizeof(s.pass), "secret pass");
  copyText(s.deviceId, sizeof(s.deviceId), "ride-01");
  for (int i = 0; i < 32; ++i) s.key[i] = static_cast<uint8_t>(i);
  s.hubIp[0] = 192; s.hubIp[1] = 168; s.hubIp[2] = 1; s.hubIp[3] = 20;
  s.hubPort = 8080;
  uint8_t buf[kSettingsSize];
  TEST_ASSERT_EQUAL(kSettingsSize, encodeSettings(s, buf, sizeof(buf)));
  Settings back;
  TEST_ASSERT_TRUE(decodeSettings(buf, sizeof(buf), back));
  TEST_ASSERT_EQUAL_STRING("Park WiFi", back.ssid);
  TEST_ASSERT_EQUAL_STRING("secret pass", back.pass);
  TEST_ASSERT_EQUAL_STRING("ride-01", back.deviceId);
  TEST_ASSERT_EQUAL_UINT8_ARRAY(s.key, back.key, 32);
  TEST_ASSERT_EQUAL_UINT8(20, back.hubIp[3]);
  TEST_ASSERT_EQUAL_UINT16(8080, back.hubPort);

  buf[10] ^= 1;  // damaged
  TEST_ASSERT_FALSE(decodeSettings(buf, sizeof(buf), back));
  TEST_ASSERT_FALSE(decodeSettings(buf, sizeof(buf) - 1, back));
  copyText(s.deviceId, sizeof(s.deviceId), "bad id!");
  encodeSettings(s, buf, sizeof(buf));
  TEST_ASSERT_FALSE(decodeSettings(buf, sizeof(buf), back));
  TEST_ASSERT_TRUE(validDeviceId("terminal-0001_A"));
  TEST_ASSERT_FALSE(validDeviceId(""));
}

void test_setup_protocol() {
  uint16_t port = 0;
  const char ok[] = "WEPLAY-HUB 1 8080";
  TEST_ASSERT_TRUE(parseHubAnnouncement(ok, strlen(ok), port));
  TEST_ASSERT_EQUAL_UINT16(8080, port);
  const char* bad[] = {"WEPLAY-HUB 1 ", "WEPLAY-HUB 1 0", "WEPLAY-HUB 1 70000", "WEPLAY-HUB 2 8080",
                       "WEPLAY-HUB 1 80x0", "WEPLAY-HUB 1 123456"};
  for (const char* b : bad) TEST_ASSERT_FALSE(parseHubAnnouncement(b, strlen(b), port));

  uint8_t ip[4] = {};
  TEST_ASSERT_TRUE(parseHubAddress("192.168.1.20:8080", ip, port));
  TEST_ASSERT_EQUAL_UINT8(192, ip[0]);
  TEST_ASSERT_EQUAL_UINT8(20, ip[3]);
  TEST_ASSERT_EQUAL_UINT16(8080, port);
  const char* badAddr[] = {"", "192.168.1.20", "192.168.1.20:", "192.168.1:8080", "256.1.1.1:80",
                           "1.2.3.4:0", "1.2.3.4:65536", "1.2.3.4:80x", "1.2.3.4.5:80", "a.b.c.d:80",
                           "001234.1.1.1:80", "1.2.3.4:123456"};
  for (const char* b : badAddr) TEST_ASSERT_FALSE(parseHubAddress(b, ip, port));

  char code[kSetupCodeDigits + 1];
  TEST_ASSERT_TRUE(normalizeSetupCode(code, "1234 5678-9012 3456"));
  TEST_ASSERT_EQUAL_STRING("1234567890123456", code);
  TEST_ASSERT_FALSE(normalizeSetupCode(code, "1234 5678 9012"));
  TEST_ASSERT_FALSE(normalizeSetupCode(code, "1234 5678 9012 345"));
  TEST_ASSERT_FALSE(normalizeSetupCode(code, "1234 5678 9012 34567"));
  TEST_ASSERT_FALSE(normalizeSetupCode(code, "1234a5678901 3456"));

  char out[200];
  setupRequestToSign(out, sizeof(out), "aa");
  TEST_ASSERT_EQUAL_STRING("SETUP1\naa", out);
  setupPadToSign(out, sizeof(out), "aa", "bb");
  TEST_ASSERT_EQUAL_STRING("SETUP1-KEY\naa\nbb", out);
  setupReplyToSign(out, sizeof(out), "aa", "bb", "ride-01", "cc");
  TEST_ASSERT_EQUAL_STRING("SETUP1-REPLY\naa\nbb\nride-01\ncc", out);
  TEST_ASSERT_EQUAL(0, setupReplyToSign(out, 8, "aa", "bb", "ride-01", "cc"));

  // Real lengths: 64-digit keys and box, the longest device id. The first
  // terminal set up was turned away when this did not fit in 200 bytes.
  char hex[65];
  memset(hex, 'a', 64);
  hex[64] = '\0';
  char big[kSetupTextCap];
  TEST_ASSERT_EQUAL(kSetupTextCap - 1, setupReplyToSign(big, sizeof(big), hex, hex, hex, hex));
  TEST_ASSERT_EQUAL(0, setupReplyToSign(big, sizeof(big) - 1, hex, hex, hex, hex));
  TEST_ASSERT_TRUE(setupPadToSign(big, sizeof(big), hex, hex) > 0);
  TEST_ASSERT_TRUE(setupRequestToSign(big, sizeof(big), hex) > 0);
}

// ---- setup access ----------------------------------------------------------

void test_setup_gate_power_cycles_open_wifi_only() {
  StartCounts n;
  TEST_ASSERT_EQUAL(static_cast<int>(SetupAccess::None),
                    static_cast<int>(countStart(n, StartKind::PowerOn, true)));
  TEST_ASSERT_EQUAL(static_cast<int>(SetupAccess::None),
                    static_cast<int>(countStart(n, StartKind::PowerOn, true)));
  TEST_ASSERT_EQUAL(static_cast<int>(SetupAccess::WifiOnly),
                    static_cast<int>(countStart(n, StartKind::PowerOn, true)));
  // Any more power cycles still only reach Wi-Fi setup.
  for (int i = 0; i < 300; ++i) {
    TEST_ASSERT_EQUAL(static_cast<int>(SetupAccess::WifiOnly),
                      static_cast<int>(countStart(n, StartKind::PowerOn, true)));
  }
  // Mixed with reset presses: still Wi-Fi only.
  n = StartCounts();
  countStart(n, StartKind::ResetButton, true);
  countStart(n, StartKind::ResetButton, true);
  TEST_ASSERT_EQUAL(static_cast<int>(SetupAccess::WifiOnly),
                    static_cast<int>(countStart(n, StartKind::PowerOn, true)));
  TEST_ASSERT_EQUAL(static_cast<int>(SetupAccess::WifiOnly),
                    static_cast<int>(countStart(n, StartKind::ResetButton, true)));
}

void test_setup_gate_reset_presses_open_full_setup() {
  StartCounts n;
  TEST_ASSERT_EQUAL(static_cast<int>(SetupAccess::None),
                    static_cast<int>(countStart(n, StartKind::ResetButton, true)));
  TEST_ASSERT_EQUAL(static_cast<int>(SetupAccess::None),
                    static_cast<int>(countStart(n, StartKind::ResetButton, true)));
  TEST_ASSERT_EQUAL(static_cast<int>(SetupAccess::Full),
                    static_cast<int>(countStart(n, StartKind::ResetButton, true)));

  // A power-on breaks the run of presses.
  n = StartCounts();
  countStart(n, StartKind::ResetButton, true);
  countStart(n, StartKind::ResetButton, true);
  countStart(n, StartKind::PowerOn, true);
  TEST_ASSERT_EQUAL(0, n.resets);
  TEST_ASSERT_EQUAL(static_cast<int>(SetupAccess::WifiOnly),
                    static_cast<int>(countStart(n, StartKind::ResetButton, true)));

  // A crash or software restart clears everything and opens nothing.
  n = StartCounts();
  countStart(n, StartKind::ResetButton, true);
  countStart(n, StartKind::ResetButton, true);
  TEST_ASSERT_EQUAL(static_cast<int>(SetupAccess::None),
                    static_cast<int>(countStart(n, StartKind::Other, true)));
  TEST_ASSERT_EQUAL(0, n.starts);
  TEST_ASSERT_EQUAL(0, n.resets);
}

void test_setup_gate_no_settings_is_full_setup() {
  StartCounts n;
  TEST_ASSERT_EQUAL(static_cast<int>(SetupAccess::Full),
                    static_cast<int>(countStart(n, StartKind::PowerOn, false)));
  TEST_ASSERT_EQUAL(static_cast<int>(SetupAccess::Full),
                    static_cast<int>(countStart(n, StartKind::Other, false)));
}

// ---- config revision -------------------------------------------------------

void test_config_rev_fetches_on_change_only() {
  TEST_ASSERT_TRUE(validConfigRev("0123456789abcdef"));
  TEST_ASSERT_TRUE(validConfigRev("0123456789ABCDEF"));
  TEST_ASSERT_FALSE(validConfigRev(nullptr));
  TEST_ASSERT_FALSE(validConfigRev(""));
  TEST_ASSERT_FALSE(validConfigRev("0123456789abcde"));
  TEST_ASSERT_FALSE(validConfigRev("0123456789abcdef0"));
  TEST_ASSERT_FALSE(validConfigRev("0123456789abcdeg"));

  ConfigRev rev;
  TEST_ASSERT_TRUE(rev.onTime("00000000000000aa"));  // nothing fetched yet (after every start)
  rev.onFetched("00000000000000aa");
  TEST_ASSERT_FALSE(rev.onTime("00000000000000aa"));
  TEST_ASSERT_FALSE(rev.onTime("00000000000000aa"));
  TEST_ASSERT_TRUE(rev.onTime("00000000000000bb"));  // changed in the portal
  TEST_ASSERT_TRUE(rev.onTime("00000000000000bb"));  // still due until a fetch is answered
  rev.onFetched("00000000000000bb");
  TEST_ASSERT_FALSE(rev.onTime("00000000000000bb"));

  // An older hub sends none: nothing is due on its account.
  TEST_ASSERT_FALSE(rev.onTime(""));
  TEST_ASSERT_FALSE(rev.onTime(nullptr));
  TEST_ASSERT_FALSE(rev.onTime("not a revision!!"));
}

void test_config_rev_change_during_fetch() {
  // The config changes after /v1/time said 1 and before the fetch: the
  // fetch brings revision 2, and 2 is not fetched again.
  ConfigRev rev;
  TEST_ASSERT_TRUE(rev.onTime("1111111111111111"));
  rev.onFetched("2222222222222222");
  TEST_ASSERT_FALSE(rev.onTime("2222222222222222"));
  TEST_ASSERT_TRUE(rev.onTime("3333333333333333"));
}

void test_config_rev_never_loops() {
  // A config reply without a revision (an error such as 404 no ride yet, or
  // an older hub): /v1/time's revision stands in, so the same error is not
  // fetched every 20 s; a new revision (a ride assigned) is.
  ConfigRev rev;
  TEST_ASSERT_TRUE(rev.onTime("eeeeeeeeeeeeeeee"));
  rev.onFetched("");
  TEST_ASSERT_FALSE(rev.onTime("eeeeeeeeeeeeeeee"));
  TEST_ASSERT_TRUE(rev.onTime("1234567890abcdef"));

  // A hub whose two revisions never agree gets one fetch per change, not
  // one per health check.
  ConfigRev odd;
  TEST_ASSERT_TRUE(odd.onTime("aaaaaaaaaaaaaaaa"));
  odd.onFetched("bbbbbbbbbbbbbbbb");
  TEST_ASSERT_FALSE(odd.onTime("aaaaaaaaaaaaaaaa"));
  TEST_ASSERT_FALSE(odd.onTime("aaaaaaaaaaaaaaaa"));
  TEST_ASSERT_TRUE(odd.onTime("cccccccccccccccc"));
  odd.onFetched("dddddddddddddddd");
  TEST_ASSERT_FALSE(odd.onTime("cccccccccccccccc"));
}

// ---- setup network password -----------------------------------------------

void test_setup_password() {
  uint32_t random[kSetupPassLen];
  for (size_t i = 0; i < kSetupPassLen; ++i) random[i] = 0x9E3779B9u * static_cast<uint32_t>(i + 1);
  char pass[kSetupPassLen + 1];
  memset(pass, 'x', sizeof(pass));
  makeSetupPassword(pass, random);
  TEST_ASSERT_EQUAL_UINT(kSetupPassLen, strlen(pass));
  for (size_t i = 0; i < kSetupPassLen; ++i) {
    TEST_ASSERT_NOT_NULL(strchr(kSetupPassAlphabet, pass[i]));
  }

  // Every character of the alphabet can come out, and nothing else.
  for (size_t i = 0; i < kSetupPassLen; ++i) random[i] = static_cast<uint32_t>(i);
  makeSetupPassword(pass, random);
  TEST_ASSERT_EQUAL_STRING("23456789ABCDE", pass);
  for (size_t i = 0; i < kSetupPassLen; ++i) random[i] = static_cast<uint32_t>(kSetupPassAlphabetLen - 1 + i * kSetupPassAlphabetLen);
  makeSetupPassword(pass, random);
  TEST_ASSERT_EQUAL_STRING("ZZZZZZZZZZZZZ", pass);
  TEST_ASSERT_NULL(strpbrk(kSetupPassAlphabet, "01IOMW"));

  // At least 60 bits: alphabet^length >= 2^60.
  TEST_ASSERT_EQUAL_UINT(30, kSetupPassAlphabetLen);
  uint64_t space = 1;
  for (size_t i = 0; i < kSetupPassLen; ++i) space *= kSetupPassAlphabetLen;
  TEST_ASSERT_TRUE(space >= (uint64_t{1} << 60));
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_frame_valid_gives_legacy_number);
  RUN_TEST(test_frame_bad_checksum_rejected);
  RUN_TEST(test_frame_crlf_without_checksum_gives_legacy_number);
  RUN_TEST(test_frame_broken_line_end_rejected);
  RUN_TEST(test_frame_lowercase_and_missing_etx_rejected);
  RUN_TEST(test_frame_resyncs_on_stx_and_ignores_noise);
  RUN_TEST(test_tap_held_card_is_one_tap);
  RUN_TEST(test_tap_retap_needs_removal_and_cooldown);
  RUN_TEST(test_tap_other_card_immediately_and_busy_reads_dropped);
  RUN_TEST(test_offline_decisions);
  RUN_TEST(test_offline_clock_behind_entry_counts_as_fresh);
  RUN_TEST(test_offline_limit_from_config);
  RUN_TEST(test_txn_roundtrip_and_crc);
  RUN_TEST(test_card_and_meta_roundtrip);
  RUN_TEST(test_crc32_known_value);
  RUN_TEST(test_ride_config_validation);
  RUN_TEST(test_ride_config_roundtrip);
  RUN_TEST(test_ride_config_v1_record_still_loads);
  RUN_TEST(test_pulse_sequence_two_pins);
  RUN_TEST(test_pulse_stall_stretches_never_skips);
  RUN_TEST(test_pulse_stale_now_does_not_cut_first_pulse);
  RUN_TEST(test_clock_sync_restore_and_wrap);
  RUN_TEST(test_plan_approved);
  RUN_TEST(test_plan_errors_and_low_balance);
  RUN_TEST(test_plan_attempts_and_offline);
  RUN_TEST(test_plan_redemption_branches);
  RUN_TEST(test_plan_ready_screen);
  RUN_TEST(test_strings_to_sign);
  RUN_TEST(test_uuid_and_compare);
  RUN_TEST(test_money_formatting);
  RUN_TEST(test_settings_roundtrip_and_checks);
  RUN_TEST(test_setup_protocol);
  RUN_TEST(test_setup_gate_power_cycles_open_wifi_only);
  RUN_TEST(test_setup_gate_reset_presses_open_full_setup);
  RUN_TEST(test_setup_gate_no_settings_is_full_setup);
  RUN_TEST(test_config_rev_fetches_on_change_only);
  RUN_TEST(test_config_rev_change_during_fetch);
  RUN_TEST(test_config_rev_never_loops);
  RUN_TEST(test_setup_password);
  return UNITY_END();
}
