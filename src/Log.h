#pragma once
// Debug log on UART0, which the Nextion display also listens to. Off unless
// built with -DWP_LOG=1 (the esp8266-debug environment). Every line ends
// with FF FF FF so the display treats it as one invalid command and ignores
// it, as the original firmware did.

#if defined(WP_LOG) && WP_LOG
#include <Arduino.h>
#define LOGF(fmt, ...)                                   \
  do {                                                   \
    Serial.printf_P(PSTR(fmt), ##__VA_ARGS__);           \
    Serial.write("\xFF\xFF\xFF", 3);                     \
  } while (0)
#else
// Type-checks the arguments and compiles to nothing.
inline void logDiscard(const char*, ...) {}
#define LOGF(fmt, ...)                                \
  do {                                                \
    if (false) logDiscard(fmt, ##__VA_ARGS__);        \
  } while (0)
#endif
