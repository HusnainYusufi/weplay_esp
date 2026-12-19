#include <Arduino.h>

#include "Terminal.h"

namespace {
Terminal terminal;
}

void setup() { terminal.begin(); }

void loop() { terminal.loop(); }
