// NodeDisplay.h - optional 128x64 I2C OLED standings display for a node.
//
// The whole implementation is compiled only when NODE_OLED_ENABLE is 1 (see
// src/Config.h and [env:node] in platformio.ini). With it at 0 the methods are
// no-ops, so the node firmware is unchanged when no panel is fitted.
#pragma once

#include <stdint.h>

#include "Config.h"

class NodeDisplay {
 public:
  void begin();
  void notifyChanged();
  void tick(uint32_t now);

 private:
  bool dirty_ = false;
  bool powerSave_ = false;
  uint32_t lastRenderMs_ = 0;
  uint32_t lastChangeMs_ = 0;
};

extern NodeDisplay nodeDisplay;
