#pragma once
#include <stddef.h>

namespace wp {

// Follows the hub's config revision: the signed GET /v1/time reply and the
// config reply both carry "config_rev", 16 hex digits that change whenever
// this terminal's config would. The health check calls /v1/time every 20 s,
// so a change made in the portal reaches the terminal in seconds instead of
// at the next 30-minute refresh (which stays, for hubs that send no
// revision). Kept in RAM: the terminal fetches its config once at every
// start anyway.
class ConfigRev {
 public:
  static constexpr size_t kLen = 16;

  // The /v1/time reply's config_rev; nullptr, "" or anything but 16 hex
  // digits means the hub sends none. True when the config should be fetched
  // now: the revision is neither the one fetched last nor the one that
  // asked for that fetch (so two revisions that never agree cannot make a
  // fetch at every health check).
  bool onTime(const char* rev);
  // A config fetch was answered (applied, or refused): replyRev is the
  // config reply's config_rev, or "" when it has none (an error reply, an
  // older hub). Without it, the revision /v1/time gave last stands in.
  void onFetched(const char* replyRev);

 private:
  char seen_[kLen + 1] = {};     // from the last /v1/time
  char fetched_[kLen + 1] = {};  // of the config fetched last
  char asked_[kLen + 1] = {};    // /v1/time's when that fetch was answered
};

bool validConfigRev(const char* text);

}  // namespace wp
