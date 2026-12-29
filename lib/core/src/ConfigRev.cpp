#include "ConfigRev.h"

#include <string.h>

namespace wp {

bool validConfigRev(const char* text) {
  if (text == nullptr) return false;
  size_t n = 0;
  for (; text[n] != '\0'; ++n) {
    char c = text[n];
    bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    if (!hex || n >= ConfigRev::kLen) return false;
  }
  return n == ConfigRev::kLen;
}

bool ConfigRev::onTime(const char* rev) {
  if (!validConfigRev(rev)) {
    seen_[0] = '\0';
    return false;
  }
  memcpy(seen_, rev, kLen + 1);
  if (strcmp(seen_, fetched_) == 0) {
    asked_[0] = '\0';  // the two agree: nothing to hold back any more
    return false;
  }
  return strcmp(seen_, asked_) != 0;
}

void ConfigRev::onFetched(const char* replyRev) {
  memcpy(asked_, seen_, sizeof(asked_));
  memcpy(fetched_, validConfigRev(replyRev) ? replyRev : seen_, sizeof(fetched_));
}

}  // namespace wp
