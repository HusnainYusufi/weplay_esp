#include "SetupGate.h"

namespace wp {

namespace {
void bump(uint8_t& n) {
  if (n < 0xFF) ++n;
}
}  // namespace

SetupAccess countStart(StartCounts& counts, StartKind kind, bool haveSettings) {
  switch (kind) {
    case StartKind::PowerOn:
      bump(counts.starts);
      counts.resets = 0;
      break;
    case StartKind::ResetButton:
      bump(counts.starts);
      bump(counts.resets);
      break;
    case StartKind::Other:
      counts = StartCounts();
      return haveSettings ? SetupAccess::None : SetupAccess::Full;
  }
  if (!haveSettings || counts.resets >= kSetupStarts) return SetupAccess::Full;
  if (counts.starts >= kSetupStarts) return SetupAccess::WifiOnly;
  return SetupAccess::None;
}

}  // namespace wp
