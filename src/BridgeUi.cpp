// BridgeUi.cpp - simple monochrome LED output for the bridge.
//
// Status LEDs are lit while the corresponding slot is armed (canPress) or
// selected. Feedback flashes: accepted -> fast blink, rejected/out_of_range ->
// slow blink, duplicate -> no flash (it is a retransmit, section 5.3).
#include "BridgeUi.h"

#include <Arduino.h>

namespace {

int8_t slotPin(uint8_t slot) {
  switch (slot) {
    case 0:
      return LED_SLOT_0;
    case 1:
      return LED_SLOT_1;
    case 2:
      return LED_SLOT_2;
    case 3:
      return LED_SLOT_3;
    case 4:
      return LED_SLOT_4;
    case 5:
      return LED_SLOT_5;
    default:
      return -1;
  }
}

}  // namespace

void BridgeUi::begin() {
  for (uint8_t i = 0; i < MAX_PLAYER_SLOTS; i++) {
    SlotLed& led = slots_[i];
    led.pin = slotPin(i);
    led.baseOn = false;
    led.flashUntil = 0;
    led.lastToggle = 0;
    led.blinkPeriod = 80;
    led.blinkOn = false;
    if (led.pin >= 0) {
      pinMode(led.pin, OUTPUT);
      digitalWrite(led.pin, LOW);
    }
  }

  linkPin_ = LED_LINK_PIN;
  if (linkPin_ >= 0) {
    pinMode(linkPin_, OUTPUT);
    digitalWrite(linkPin_, LOW);
  }
}

void BridgeUi::applyState(const HostState& state) {
  for (uint8_t i = 0; i < MAX_PLAYER_SLOTS; i++) {
    SlotLed& led = slots_[i];
    led.baseOn =
        state.slots[i].present && (state.canPress || state.slots[i].selected);
    if (led.pin >= 0 && led.flashUntil == 0) {
      digitalWrite(led.pin, led.baseOn ? HIGH : LOW);
    }
  }
}

void BridgeUi::flash(uint8_t slot, uint32_t eventId, FeedbackKind kind) {
  (void)eventId;
  if (slot >= MAX_PLAYER_SLOTS) {
    return;
  }
  SlotLed& led = slots_[slot];
  if (led.pin < 0) {
    return;
  }

  const uint32_t now = millis();
  switch (kind) {
    case FeedbackKind::kAccepted:
      led.blinkPeriod = 80;
      led.flashUntil = now + 500;
      break;
    case FeedbackKind::kRejected:
    case FeedbackKind::kOutOfRange:
      led.blinkPeriod = 200;
      led.flashUntil = now + 600;
      break;
    default:
      return;  // duplicate / unknown: ignore (section 5.3)
  }

  led.blinkOn = true;
  led.lastToggle = now;
  digitalWrite(led.pin, HIGH);
}

void BridgeUi::setLinkConnected(bool connected) {
  if (linkPin_ >= 0) {
    digitalWrite(linkPin_, connected ? HIGH : LOW);
  }
}

void BridgeUi::tick(uint32_t now) {
  for (uint8_t i = 0; i < MAX_PLAYER_SLOTS; i++) {
    SlotLed& led = slots_[i];
    if (led.pin < 0 || led.flashUntil == 0) {
      continue;
    }

    if ((int32_t)(now - led.flashUntil) >= 0) {
      led.flashUntil = 0;
      digitalWrite(led.pin, led.baseOn ? HIGH : LOW);
    } else if (elapsedSince(now, led.lastToggle, led.blinkPeriod)) {
      led.lastToggle = now;
      led.blinkOn = !led.blinkOn;
      digitalWrite(led.pin, led.blinkOn ? HIGH : LOW);
    }
  }
}
