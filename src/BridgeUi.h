// BridgeUi.h - per-slot status LEDs and the optional PC-link LED.
#pragma once

#include <stdint.h>

#include "ProtocolLogic.h"

class BridgeUi {
 public:
  void begin();
  void applyState(const HostState& state);
  void flash(uint8_t slot, uint32_t eventId, FeedbackKind kind);
  void setLinkConnected(bool connected);
  void tick(uint32_t now);

 private:
  struct SlotLed {
    int8_t pin;
    bool baseOn;
    uint32_t flashUntil;
    uint32_t lastToggle;
    uint32_t blinkPeriod;
    bool blinkOn;
  };

  SlotLed slots_[MAX_PLAYER_SLOTS];
  int8_t linkPin_;
};
