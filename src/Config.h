// Config.h - shared constants and helpers for the button bridge and node
// firmwares. Values that must be overridable per board (pins, slot) are
// guarded with #ifndef so `platformio.ini` build_flags take precedence.
#pragma once

#include <stdint.h>

// Protocol constants (ESP32-Protocol.md).
#define PROTOCOL_VERSION 1
#define MAX_PLAYER_SLOTS 6
#define ESP_HOST_BAUD 115200

// Timing (milliseconds).
#define BUTTON_DEBOUNCE_MS 20
#define LINK_LED_TIMEOUT_MS 3000
#define HOST_HELLO_INTERVAL_MS 500

// ESP-NOW frame sizing. ESP-NOW carries at most 250 bytes per frame; 6 bytes
// are used for the RadioPacket header (msgId, slot, eventId).
#define RADIO_HEADER_BYTES 6
#define RADIO_PAYLOAD_MAX 244
#define RADIO_PACKET_BYTES (RADIO_HEADER_BYTES + RADIO_PAYLOAD_MAX)
// Minimum room a compact 6-player `state` summary needs (JSON text).
#define STATE_COMPACT_RESERVE 128

// ---- Roster (internal bridge -> node frame, kMsgRoster) -------------------
// Names travel as UTF-8. This frame is internal to the bridge <-> node link
// and is NOT part of the PC protocol; ESP32-Protocol.md sections 4-5 are
// unchanged.
#define PLAYER_NAME_MAX 24      // bytes incl. NUL
#define ROSTER_PAYLOAD_MAX 240  // ESP-NOW caps the frame at 250 incl. header+NUL

// ---- Bridge per-slot status LEDs (env:bridge overrides these) --------------
#ifndef LED_SLOT_0
#define LED_SLOT_0 (-1)
#endif
#ifndef LED_SLOT_1
#define LED_SLOT_1 (-1)
#endif
#ifndef LED_SLOT_2
#define LED_SLOT_2 (-1)
#endif
#ifndef LED_SLOT_3
#define LED_SLOT_3 (-1)
#endif
#ifndef LED_SLOT_4
#define LED_SLOT_4 (-1)
#endif
#ifndef LED_SLOT_5
#define LED_SLOT_5 (-1)
#endif
#ifndef LED_LINK_PIN
#define LED_LINK_PIN (-1)
#endif

// ---- Node wiring (env:node overrides these) --------------------------------
#ifndef NODE_BUTTON_PIN
#define NODE_BUTTON_PIN 9
#endif
#ifndef NODE_LED_PIN
#define NODE_LED_PIN 21
#endif
#ifndef NODE_HELLO_HOLD_MS
#define NODE_HELLO_HOLD_MS 3000
#endif
#ifndef BUTTON_SLOT
#define BUTTON_SLOT 0
#endif

// ---- Optional node OLED (128x64 I2C SSD1306 / SH1106) ----------------------
// Off by default; set NODE_OLED_ENABLE=1 in [env:node] when a panel is fitted.
#ifndef NODE_OLED_ENABLE
#define NODE_OLED_ENABLE 0
#endif
#ifndef NODE_OLED_SDA
#define NODE_OLED_SDA 4
#endif
#ifndef NODE_OLED_SCL
#define NODE_OLED_SCL 5
#endif
#ifndef NODE_OLED_ADDR
#define NODE_OLED_ADDR 0x3C
#endif
#define NODE_DISPLAY_REFRESH_MS 250
#define NODE_DISPLAY_BLANK_MS 60000
#define NODE_ACCEPTED_HOLD_MS 3000

// Optional local buttons on the bridge itself live in BridgePins.h.
#include "BridgePins.h"

// True when `now` is at least `interval` ms past `since`, wrapping safely.
inline bool elapsedSince(uint32_t now, uint32_t since, uint32_t interval) {
  return (uint32_t)(now - since) >= interval;
}
