#include <Arduino.h>

#include "PinProbe.h"
#include "Terminal.h"

namespace {
Terminal terminal;
}

void setup() {
  terminal.begin();
  PINPROBE_BEGIN();
}

void loop() {
  terminal.loop();
  PINPROBE_POLL();
}
