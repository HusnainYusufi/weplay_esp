#include "Store.h"

#include <LittleFS.h>
#include <string.h>

#include "Log.h"
#include "config.h"

using wp::CardEntry;
using wp::TxnRecord;

namespace {

constexpr uint8_t kSlots = 16;
constexpr char kSettingsPath[] = "/settings";
constexpr char kBootsPath[] = "/boots";
constexpr char kConfigPath[] = "/config";
constexpr char kMetaPath[] = "/meta";
constexpr char kJournalDir[] = "/j";
constexpr char kCardDir[] = "/c";

// One group file at a time is held here (the larger of the two kinds).
uint8_t gGroup[kSlots * wp::kTxnRecordSize];

// Writes `size` bytes and reads them back: LittleFS reports no error from
// close(), so a write is only trusted once it reads back the same.
bool writeVerified(const char* path, const uint8_t* data, size_t size) {
  File f = LittleFS.open(path, "w");
  if (!f) return false;
  size_t written = f.write(data, size);
  f.close();
  if (written != size) return false;
  f = LittleFS.open(path, "r");
  if (!f || f.size() != size) return false;
  uint8_t chunk[64];
  size_t pos = 0;
  bool same = true;
  while (same && pos < size) {
    size_t n = size - pos < sizeof(chunk) ? size - pos : sizeof(chunk);
    same = static_cast<size_t>(f.read(chunk, n)) == n && memcmp(chunk, data + pos, n) == 0;
    pos += n;
  }
  f.close();
  return same;
}

// Reads a whole file of exactly `size` bytes. A missing or damaged file
// reads as zeros (all slots empty).
bool readExact(const char* path, uint8_t* data, size_t size) {
  memset(data, 0, size);
  File f = LittleFS.open(path, "r");
  if (!f) return false;
  bool ok = f.size() == size && static_cast<size_t>(f.read(data, size)) == size;
  f.close();
  if (!ok) memset(data, 0, size);
  return ok;
}

bool slotUsed(const uint8_t* slot) { return slot[0] != 0; }  // version byte

// Writes the group back, or deletes it once every slot is empty.
bool storeGroup(const char* path, size_t slotSize) {
  for (uint8_t i = 0; i < kSlots; ++i) {
    if (slotUsed(gGroup + i * slotSize)) return writeVerified(path, gGroup, kSlots * slotSize);
  }
  return !LittleFS.exists(path) || LittleFS.remove(path);
}

void journalPath(char* out, size_t n, uint32_t group) {
  snprintf(out, n, "%s/%08lx", kJournalDir, static_cast<unsigned long>(group));
}

void cardPath(char* out, size_t n, const wp::CardId& card) {
  uint32_t h = 2166136261u;  // FNV-1a
  for (const char* p = card.number; *p != '\0'; ++p) h = (h ^ static_cast<uint8_t>(*p)) * 16777619u;
  snprintf(out, n, "%s/%x", kCardDir, static_cast<unsigned>(h & 0x0F));
}

bool decodeJournalSlot(uint32_t group, uint8_t slot, TxnRecord& out) {
  const uint8_t* image = gGroup + slot * wp::kTxnRecordSize;
  if (!slotUsed(image) || !wp::decodeTxn(image, wp::kTxnRecordSize, out)) return false;
  return out.seq / kSlots == group && out.seq % kSlots == slot;
}

// The group number from a journal file name, which may come with or
// without its directory.
bool groupFromName(const String& name, uint32_t& group) {
  const char* base = strrchr(name.c_str(), '/');
  base = base != nullptr ? base + 1 : name.c_str();
  char* end = nullptr;
  unsigned long value = strtoul(base, &end, 16);
  if (end == base || *end != '\0') return false;
  group = static_cast<uint32_t>(value);
  return true;
}

}  // namespace

bool Store::begin() {
  if (!LittleFS.begin()) {
    // Only an unreadable filesystem is formatted: its records are already lost.
    LOGF("LittleFS mount failed; formatting");
    if (!LittleFS.format() || !LittleFS.begin()) return false;
  }
  return scanJournal();
}

// Indexes the journal and applies boot recovery:
//   Pending           -> Cancelled, unsynced: power was lost while a debit
//                        request may have been in flight, and no ride was
//                        given, so the server must void it.
//   Committed, synced -> removed: the server has it and the ride was given
//                        (or was being given when power was lost).
bool Store::scanJournal() {
  // Collect the group files first: files are rewritten or deleted below,
  // which must not happen under an open directory iterator. Every group
  // holds at least one open record, so there are at most kJournalMaxOpen.
  static uint32_t groups[cfg::kJournalMaxOpen];
  size_t groupCount = 0;
  {
    Dir dir = LittleFS.openDir(kJournalDir);
    while (dir.next() && groupCount < cfg::kJournalMaxOpen) {
      uint32_t group = 0;
      if (groupFromName(dir.fileName(), group)) groups[groupCount++] = group;
    }
  }
  uint32_t maxSeq = 0;
  openCount_ = 0;
  for (size_t g = 0; g < groupCount; ++g) {
    uint32_t group = groups[g];
    char path[24];
    journalPath(path, sizeof(path), group);
    readExact(path, gGroup, sizeof(gGroup));
    bool changed = false;
    for (uint8_t slot = 0; slot < kSlots; ++slot) {
      uint8_t* image = gGroup + slot * wp::kTxnRecordSize;
      TxnRecord r;
      if (!decodeJournalSlot(group, slot, r)) {
        if (slotUsed(image)) {
          LOGF("journal %s slot %u damaged; dropped", path, slot);
          memset(image, 0, wp::kTxnRecordSize);
          changed = true;
        }
        continue;
      }
      if (r.state == TxnRecord::State::Pending) {
        r.state = TxnRecord::State::Cancelled;
        r.synced = false;
        wp::encodeTxn(r, image, wp::kTxnRecordSize);
        changed = true;
      } else if (r.state == TxnRecord::State::Committed && r.synced) {
        memset(image, 0, wp::kTxnRecordSize);
        changed = true;
        continue;
      }
      ++openCount_;
      if (r.seq > maxSeq) maxSeq = r.seq;
    }
    if (changed && !storeGroup(path, wp::kTxnRecordSize)) return false;
  }
  nextSeq_ = maxSeq + 1;
  LOGF("journal: %u open, next seq %lu", openCount_, static_cast<unsigned long>(nextSeq_));
  return true;
}

bool Store::loadSettings(wp::Settings& out) {
  uint8_t buf[wp::kSettingsSize];
  return readExact(kSettingsPath, buf, sizeof(buf)) && wp::decodeSettings(buf, sizeof(buf), out);
}

bool Store::saveSettings(const wp::Settings& settings) {
  uint8_t buf[wp::kSettingsSize];
  size_t n = wp::encodeSettings(settings, buf, sizeof(buf));
  bool ok = n == sizeof(buf) && writeVerified(kSettingsPath, buf, n);
  memset(buf, 0, sizeof(buf));  // holds the key and the Wi-Fi password
  return ok;
}

void Store::forgetRide() {
  LittleFS.remove(kConfigPath);
  for (unsigned bucket = 0; bucket < kSlots; ++bucket) {
    char path[16];
    snprintf(path, sizeof(path), "%s/%x", kCardDir, bucket);
    LittleFS.remove(path);
  }
}

wp::StartCounts Store::loadStartCounts() {
  uint8_t b[2];
  readExact(kBootsPath, b, sizeof(b));  // missing, or one byte from before 1.3.0: zeros
  wp::StartCounts counts;
  counts.starts = b[0];
  counts.resets = b[1];
  return counts;
}

void Store::saveStartCounts(const wp::StartCounts& counts) {
  if (counts.starts == 0 && counts.resets == 0) {
    clearBootCount();
    return;
  }
  const uint8_t b[2] = {counts.starts, counts.resets};
  writeVerified(kBootsPath, b, sizeof(b));
}

void Store::clearBootCount() {
  if (LittleFS.exists(kBootsPath)) LittleFS.remove(kBootsPath);
}

bool Store::loadConfig(wp::RideConfig& out) {
  uint8_t buf[wp::kRideConfigSize];
  if (readExact(kConfigPath, buf, sizeof(buf))) return wp::decodeRideConfig(buf, sizeof(buf), out);
  // Saved by firmware before 1.3.0: one byte shorter, still good.
  return readExact(kConfigPath, buf, wp::kRideConfigSizeV1) &&
         wp::decodeRideConfig(buf, wp::kRideConfigSizeV1, out);
}

bool Store::saveConfig(const wp::RideConfig& config) {
  uint8_t buf[wp::kRideConfigSize];
  size_t n = wp::encodeRideConfig(config, buf, sizeof(buf));
  return n == sizeof(buf) && writeVerified(kConfigPath, buf, n);
}

bool Store::loadMeta(wp::Meta& out) {
  uint8_t buf[wp::kMetaSize];
  return readExact(kMetaPath, buf, sizeof(buf)) && wp::decodeMeta(buf, sizeof(buf), out);
}

bool Store::saveMeta(const wp::Meta& meta) {
  uint8_t buf[wp::kMetaSize];
  size_t n = wp::encodeMeta(meta, buf, sizeof(buf));
  return n == sizeof(buf) && writeVerified(kMetaPath, buf, n);
}

bool Store::findCard(const wp::CardId& card, CardEntry& out) {
  char path[16];
  cardPath(path, sizeof(path), card);
  readExact(path, gGroup, kSlots * wp::kCardEntrySize);
  for (uint8_t i = 0; i < kSlots; ++i) {
    CardEntry e;
    const uint8_t* image = gGroup + i * wp::kCardEntrySize;
    if (slotUsed(image) && wp::decodeCard(image, wp::kCardEntrySize, e) && e.card == card) {
      out = e;
      return true;
    }
  }
  return false;
}

bool Store::putCard(const CardEntry& entry) {
  char path[16];
  cardPath(path, sizeof(path), entry.card);
  readExact(path, gGroup, kSlots * wp::kCardEntrySize);
  int target = -1;
  int oldest = -1;
  uint32_t oldestEpoch = UINT32_MAX;
  for (uint8_t i = 0; i < kSlots; ++i) {
    CardEntry e;
    const uint8_t* image = gGroup + i * wp::kCardEntrySize;
    if (!slotUsed(image) || !wp::decodeCard(image, wp::kCardEntrySize, e)) {
      if (target < 0) target = i;  // free (or damaged) slot
      continue;
    }
    if (e.card == entry.card) {
      target = i;
      break;
    }
    if (e.onlineEpoch < oldestEpoch) {
      oldestEpoch = e.onlineEpoch;
      oldest = i;
    }
  }
  if (target < 0) target = oldest >= 0 ? oldest : 0;
  if (wp::encodeCard(entry, gGroup + target * wp::kCardEntrySize, wp::kCardEntrySize) == 0) {
    return false;
  }
  return storeGroup(path, wp::kCardEntrySize);
}

bool Store::removeCard(const wp::CardId& card) {
  char path[16];
  cardPath(path, sizeof(path), card);
  readExact(path, gGroup, kSlots * wp::kCardEntrySize);
  for (uint8_t i = 0; i < kSlots; ++i) {
    CardEntry e;
    uint8_t* image = gGroup + i * wp::kCardEntrySize;
    if (slotUsed(image) && wp::decodeCard(image, wp::kCardEntrySize, e) && e.card == card) {
      memset(image, 0, wp::kCardEntrySize);
      return storeGroup(path, wp::kCardEntrySize);
    }
  }
  return true;
}

bool Store::canAppend() {
  if (openCount_ >= cfg::kJournalMaxOpen) return false;
  FSInfo info;
  if (!LittleFS.info(info)) return false;
  return info.totalBytes - info.usedBytes >= cfg::kFsMinFreeBytes;
}

bool Store::append(TxnRecord& record) {
  record.seq = nextSeq_++;
  char path[24];
  uint32_t group = record.seq / kSlots;
  journalPath(path, sizeof(path), group);
  readExact(path, gGroup, sizeof(gGroup));
  uint8_t* image = gGroup + (record.seq % kSlots) * wp::kTxnRecordSize;
  if (wp::encodeTxn(record, image, wp::kTxnRecordSize) == 0) return false;
  if (!storeGroup(path, wp::kTxnRecordSize)) return false;
  ++openCount_;
  return true;
}

bool Store::update(const TxnRecord& record) {
  char path[24];
  uint32_t group = record.seq / kSlots;
  journalPath(path, sizeof(path), group);
  readExact(path, gGroup, sizeof(gGroup));
  uint8_t* image = gGroup + (record.seq % kSlots) * wp::kTxnRecordSize;
  if (!slotUsed(image)) return false;  // removed meanwhile: nothing to update
  if (wp::encodeTxn(record, image, wp::kTxnRecordSize) == 0) return false;
  return storeGroup(path, wp::kTxnRecordSize);
}

bool Store::remove(uint32_t seq) {
  char path[24];
  uint32_t group = seq / kSlots;
  journalPath(path, sizeof(path), group);
  readExact(path, gGroup, sizeof(gGroup));
  uint8_t* image = gGroup + (seq % kSlots) * wp::kTxnRecordSize;
  if (!slotUsed(image)) return true;
  memset(image, 0, wp::kTxnRecordSize);
  if (!storeGroup(path, wp::kTxnRecordSize)) return false;
  if (openCount_ > 0) --openCount_;
  return true;
}

bool Store::oldest(TxnRecord& out) {
  if (openCount_ == 0) return false;
  uint32_t lowest = UINT32_MAX;
  Dir dir = LittleFS.openDir(kJournalDir);
  while (dir.next()) {
    uint32_t group = 0;
    if (groupFromName(dir.fileName(), group) && group < lowest) lowest = group;
  }
  if (lowest == UINT32_MAX) {
    openCount_ = 0;  // the index had drifted from the files
    return false;
  }
  char path[24];
  journalPath(path, sizeof(path), lowest);
  readExact(path, gGroup, sizeof(gGroup));
  for (uint8_t slot = 0; slot < kSlots; ++slot) {
    if (decodeJournalSlot(lowest, slot, out)) return true;
  }
  // Nothing usable in it: drop the file so the next call moves on.
  LittleFS.remove(path);
  return false;
}
