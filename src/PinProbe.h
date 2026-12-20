#pragma once
// Bench diagnostics, debug builds only: counts signal changes on the board's
// free pins and logs them every few seconds, with the reader pin's level, so
// a card reader wired somewhere unexpected shows up in the log.

#if defined(WP_LOG) && WP_LOG
#include <Arduino.h>

#include "Log.h"

namespace pinprobe {

inline volatile uint32_t gEdges13 = 0;
inline volatile uint32_t gEdges15 = 0;
inline uint32_t gEdges16 = 0;
inline int gLast16 = -1;
inline uint32_t gLastReportMs = 0;
inline uint32_t gReported = 0;

inline void IRAM_ATTR on13() { gEdges13 = gEdges13 + 1; }
inline void IRAM_ATTR on15() { gEdges15 = gEdges15 + 1; }

inline void begin() {
  pinMode(13, INPUT);
  pinMode(15, INPUT);
  pinMode(16, INPUT);
  attachInterrupt(digitalPinToInterrupt(13), on13, CHANGE);
  attachInterrupt(digitalPinToInterrupt(15), on15, CHANGE);
}

inline void poll() {
  const int level16 = digitalRead(16);
  if (gLast16 >= 0 && level16 != gLast16) ++gEdges16;
  gLast16 = level16;
  if (millis() - gLastReportMs < 3000) return;
  gLastReportMs = millis();
  const uint32_t total = gEdges13 + gEdges15 + gEdges16;
  if (total == gReported && gReported != 0) return;
  gReported = total;
  LOGF("pins: gpio2=%d gpio0=%d edges 13:%lu 15:%lu 16:%lu", digitalRead(2), digitalRead(0),
       static_cast<unsigned long>(gEdges13), static_cast<unsigned long>(gEdges15),
       static_cast<unsigned long>(gEdges16));
}

}  // namespace pinprobe
#define PINPROBE_BEGIN() pinprobe::begin()
#define PINPROBE_POLL() pinprobe::poll()
#else
#define PINPROBE_BEGIN() ((void)0)
#define PINPROBE_POLL() ((void)0)
#endif
