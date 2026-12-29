#pragma once
#include <stdint.h>

#include "Records.h"
#include "RideConfig.h"
#include "Settings.h"
#include "SetupGate.h"

// Everything kept on flash (LittleFS), with the layout chosen for how
// LittleFS behaves on this chip: a file write is atomic once the file is
// closed (the old content survives a power cut until then), and every file
// costs at least one 8 KB block. Records are therefore grouped, 16 to a
// file, and each change rewrites one small file:
//
//   /settings       Wi-Fi, identity, key and hub address (wireless setup)
//   /boots          quick starts and reset presses in a row, for setup (SetupGate.h)
//   /config         ride config
//   /meta           clock estimate
//   /j/<group>      journal: 16 TxnRecord slots, slot = seq % 16
//   /c/<bucket>     card cache: 16 buckets of 16 CardEntry slots
//
// Every slot carries its own CRC; a damaged slot reads as empty.
class Store {
 public:
  // Mounts (formatting only if mounting fails) and indexes the journal.
  bool begin();

  bool loadSettings(wp::Settings& out);
  bool saveSettings(const wp::Settings& settings);
  // Forgets what belongs to the ride this terminal served (config, card
  // cache) when it takes on another identity. The journal is kept.
  void forgetRide();

  // Starts that may be someone asking for setup (SetupGate.h). Cleared once
  // the terminal has run normally for a while; saving zero counts clears.
  wp::StartCounts loadStartCounts();
  void saveStartCounts(const wp::StartCounts& counts);
  void clearBootCount();

  bool loadConfig(wp::RideConfig& out);
  bool saveConfig(const wp::RideConfig& config);
  bool loadMeta(wp::Meta& out);
  bool saveMeta(const wp::Meta& meta);

  bool findCard(const wp::CardId& card, wp::CardEntry& out);
  // Inserts or replaces; a full bucket drops its least recently confirmed card.
  bool putCard(const wp::CardEntry& entry);
  bool removeCard(const wp::CardId& card);

  // Whether a new record can be written (journal cap and free space).
  bool canAppend();
  // Assigns record.seq and writes it.
  bool append(wp::TxnRecord& record);
  bool update(const wp::TxnRecord& record);
  bool remove(uint32_t seq);
  // The oldest record still in the journal.
  bool oldest(wp::TxnRecord& out);
  uint16_t openCount() const { return openCount_; }

 private:
  bool scanJournal();

  uint32_t nextSeq_ = 1;
  uint16_t openCount_ = 0;
};
