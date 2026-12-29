#pragma once
#include <stdint.h>

// Board wiring and fixed tunables. Everything here matches the existing
// E-Red terminal board (ESP8266EX, 4 MB flash) as the original firmware
// drove it; nothing needs rewiring. Nothing site- or terminal-specific is
// compiled in: wireless setup stores that on the terminal (SetupMode.h).

namespace cfg {

constexpr const char* kFirmwareVersion = "WP2-ESP8266-1.3.0";

// Shown for kBrandMs at every start, after the display's own start-up picture.
constexpr const char* kBrandName = "Tritech Technology";
constexpr const char* kBrandUrl = "tritechtechnology.com";
constexpr uint32_t kBrandMs = 3000;

// Nextion display on UART0 (GPIO1 TX, GPIO3 RX), 9600 baud. Debug logging
// shares this port (see Log.h).
constexpr uint32_t kHmiBaud = 9600;

// 125 kHz card reader on SoftwareSerial. Nothing is sent to it, but GPIO0 is
// its TX pin as in the original firmware, which keeps it driven high: the
// board may use that line for the reader.
constexpr uint8_t kCardRxPin = 2;
constexpr uint8_t kCardTxPin = 0;
constexpr uint32_t kCardBaud = 9600;

// I2C bus to the indicator (address 4) and the redemption module (5).
constexpr uint8_t kI2cSda = 5;
constexpr uint8_t kI2cScl = 4;
constexpr uint32_t kI2cClockStretchUs = 40000;

// Taps.
constexpr uint32_t kPresenceGapMs = 600;   // card counts as removed after this long unseen
constexpr uint32_t kTapCooldownMs = 2500;  // same card ignored this long after its result

// Network.
constexpr uint32_t kPlayTimeoutMs = 4000;        // a player is waiting
constexpr uint32_t kBackgroundTimeoutMs = 2500;  // sync, config: keep the loop responsive
constexpr uint32_t kHealthIntervalMs = 20000;    // the original pinged about every 20 s
constexpr uint32_t kConfigIntervalMs = 30UL * 60 * 1000;  // also sooner, on a new config_rev
constexpr uint32_t kSyncSpacingMs = 500;         // between background calls while answered
constexpr uint32_t kRetryBackoffMaxMs = 60000;
constexpr uint32_t kIdleQuietMs = 1500;          // no background calls this soon after a tap

// Offline play (known cards only). Plays per card come from the ride
// config (offline_grace_plays, RideConfig.h).
constexpr uint32_t kOfflineMaxAgeS = 24UL * 3600;
constexpr uint32_t kRestartClockStepS = 6UL * 3600;  // counted per restart without the server

// Storage.
constexpr uint16_t kJournalMaxOpen = 240;     // unsynced records kept for the server
constexpr uint32_t kFsMinFreeBytes = 64 * 1024;
constexpr uint32_t kClockPersistMs = 5UL * 60 * 1000;

// Redemption module polling while idle.
constexpr uint32_t kRedemptionPollMs = 250;

}  // namespace cfg
