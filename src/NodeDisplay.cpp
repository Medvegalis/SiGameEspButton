// NodeDisplay.cpp - optional 128x64 I2C OLED standings display for a node.
//
// Rendering rules (plan B3/B4):
//   - roster valid and not armed  -> END OF GAME standings, winner inverted
//   - canPress                    -> GET READY + the present slots
//   - accepted feedback (3 s)     -> WINNER + name + score
//   - otherwise                   -> waiting for the host
// The panel blanks after 60 s with no change and wakes on the next change.
//
// This file is excluded from [env:bridge]; with NODE_OLED_ENABLE=0 it compiles
// to no-ops, so no U8g2 dependency reaches the bridge.
#include "NodeDisplay.h"

#include "Config.h"
#include "NodeRoster.h"

#if NODE_OLED_ENABLE

#include <Arduino.h>
#include <U8g2lib.h>
#include <Wire.h>
#include <stdio.h>
#include <string.h>

namespace {

// Page mode keeps the RAM buffer at 128 bytes (H5). One flush is ~20 ms of
// blocking I2C, which is why tick() - not pollRadio() - does the drawing.
//
// SH1106, not SSD1306: this panel ACKs at 0x3C but stayed dark under the
// SSD1306 init (SH1106 wants 0xAD/0x8B for its charge pump; without it the
// glass draws nothing). Sold-as-SSD1306 modules are routinely SH1106.
// If a genuine SSD1306 is fitted later and the image shifts or garbles, this
// is the one line to swap back to U8G2_SSD1306_128X64_NONAME_1_HW_I2C.
U8G2_SH1106_128X64_NONAME_1_HW_I2C display(U8G2_R0, U8X8_PIN_NONE,
                                           NODE_OLED_SCL, NODE_OLED_SDA);

constexpr uint8_t kWidth = 128;
constexpr uint8_t kTitleY = 7;
constexpr uint8_t kFirstRowY = 16;
constexpr uint8_t kLineHeight = 9;  // 7 rows of 6x10 fit in 64 px
constexpr uint8_t kNameX = 12;      // after "1 "
constexpr size_t kMaxNameChars = 12;
constexpr int kCharWidth = 6;  // u8g2_font_6x10_tf advance

// Prints what is actually on the I2C bus at boot. The panel must ACK at
// NODE_OLED_ADDR, otherwise the image can never appear.
void logBus() {
  Serial.printf("OLED sda=%d scl=%d addr=0x%02X\n", NODE_OLED_SDA, NODE_OLED_SCL,
                (unsigned)NODE_OLED_ADDR);
  uint8_t found = 0;
  for (uint8_t addr = 1; addr < 0x7F; addr++) {
    Wire.beginTransmission(addr);
    if (Wire.endTransmission() == 0) {
      Serial.printf("I2C ACK 0x%02X\n", (unsigned)addr);
      found++;
    }
  }
  if (found == 0) {
    Serial.println("I2C no devices: check SDA/SCL, 3V3 and GND");
  }
}

void drawCentered(const char* text, uint8_t y) {
  const int width = display.getStrWidth(text);
  int x = (kWidth - width) / 2;
  if (x < 0) {
    x = 0;
  }
  display.drawStr((u8g2_uint_t)x, y, text);
}

// Copies a display name into `dst`, capped at `fieldChars` bytes and cut on a
// UTF-8 boundary. When it does not fit, the last byte becomes '>' (the 6x10
// font has no ellipsis glyph). Names are expected to be ASCII (H4).
void truncateName(const char* src, char* dst, size_t dstSize,
                  size_t fieldChars) {
  if (dstSize == 0) {
    return;
  }

  const size_t length = strlen(src);
  if (length <= fieldChars) {
    const size_t take = (length < dstSize) ? length : dstSize - 1;
    memcpy(dst, src, take);
    dst[take] = '\0';
    return;
  }

  size_t take = (fieldChars > 0) ? fieldChars - 1 : 0;
  if (take >= dstSize) {
    take = dstSize - 1;
  }
  while (take > 0 && (((unsigned char)src[take]) & 0xC0) == 0x80) {
    take--;  // never split a multi-byte sequence
  }
  memcpy(dst, src, take);
  if (take + 1 < dstSize) {
    dst[take++] = '>';
  }
  dst[take] = '\0';
}

void drawPlayerRow(uint8_t slot, uint8_t y, bool inverted) {
  const char* name = rosterName(slot);
  if (name == nullptr) {
    return;
  }
  const int32_t sum = rosterSum(slot);

  if (inverted) {
    display.drawBox(0, (u8g2_uint_t)(y - 7), kWidth, 10);
    display.setDrawColor(0);  // black text on the filled row
  }

  char score[12];
  snprintf(score, sizeof(score), "%ld", (long)sum);
  const int scoreWidth = display.getStrWidth(score);

  char slotText[4];
  snprintf(slotText, sizeof(slotText), "%u", (unsigned)(slot + 1));
  display.drawStr(0, y, slotText);

  int available = (int)kWidth - (int)kNameX - scoreWidth - 2;
  if (available < 0) {
    available = 0;
  }
  size_t fieldChars = (size_t)(available / kCharWidth);
  if (fieldChars > kMaxNameChars) {
    fieldChars = kMaxNameChars;
  }

  char shortName[PLAYER_NAME_MAX + 2];
  truncateName(name, shortName, sizeof(shortName), fieldChars);
  display.drawStr(kNameX, y, shortName);

  display.drawStr((u8g2_uint_t)(kWidth - scoreWidth), y, score);

  if (inverted) {
    display.setDrawColor(1);
  }
}

void drawStandings() {
  display.drawStr(0, kTitleY, "END OF GAME");

  int8_t winner = -1;
  int32_t best = 0;
  for (uint8_t slot = 0; slot < MAX_PLAYER_SLOTS; slot++) {
    if (rosterName(slot) == nullptr) {
      continue;
    }
    const int32_t sum = rosterSum(slot);
    if (winner < 0 || sum > best) {
      winner = (int8_t)slot;
      best = sum;
    }
  }

  uint8_t row = 0;
  for (uint8_t slot = 0; slot < MAX_PLAYER_SLOTS; slot++) {
    if (rosterName(slot) == nullptr) {
      continue;
    }
    drawPlayerRow(slot, (uint8_t)(kFirstRowY + row * kLineHeight),
                  (int8_t)slot == winner);
    row++;
  }

  if (row == 0) {
    drawCentered("NO PLAYERS", 34);
  }
}

void drawReady() {
  drawCentered("GET READY", 8);

  uint8_t row = 0;
  for (uint8_t slot = 0; slot < MAX_PLAYER_SLOTS; slot++) {
    const char* name = rosterName(slot);
    if (name == nullptr) {
      continue;
    }

    char line[PLAYER_NAME_MAX + 8];
    const char marker = (slot == BUTTON_SLOT) ? '>' : ' ';
    snprintf(line, sizeof(line), "%c%u ", marker, (unsigned)(slot + 1));
    const size_t prefix = strlen(line);
    truncateName(name, line + prefix, sizeof(line) - prefix, 14);
    display.drawStr(0, (u8g2_uint_t)(17 + row * kLineHeight), line);
    row++;
  }

  if (row == 0) {
    drawCentered("WAITING FOR ROSTER", 34);
  }
}

void drawWinner(uint8_t slot) {
  drawCentered("WINNER", 14);

  const char* name = rosterName(slot);
  char fallback[16];
  if (name == nullptr) {
    snprintf(fallback, sizeof(fallback), "PLAYER %u", (unsigned)(slot + 1));
    name = fallback;
  }

  char shortName[PLAYER_NAME_MAX + 2];
  truncateName(name, shortName, sizeof(shortName), 20);
  drawCentered(shortName, 34);

  char score[16];
  snprintf(score, sizeof(score), "%ld", (long)rosterSum(slot));
  drawCentered(score, 48);
}

void drawWaiting() {
  drawCentered("WAITING FOR HOST", 34);
}

void render(uint32_t now) {
  display.firstPage();
  do {
    display.setDrawColor(1);
    if (nodeAcceptedFeedback(now)) {
      drawWinner(nodeAcceptedSlot());
    } else if (nodeCanPress()) {
      drawReady();
    } else if (rosterReady()) {
      drawStandings();
    } else {
      drawWaiting();
    }
  } while (display.nextPage());
}

}  // namespace

#endif  // NODE_OLED_ENABLE

NodeDisplay nodeDisplay;

void NodeDisplay::begin() {
#if NODE_OLED_ENABLE
  Wire.begin(NODE_OLED_SDA, NODE_OLED_SCL);
  logBus();

  // TEMP diagnostic: 0xAF = display on, 0xA5 = entire display ON, which ignores
  // RAM contents. If the glass stays dark through this, no driver can draw on
  // it and the fault is power/reset/glass. A non-zero rc means the panel NACKed
  // the write even though it ACKed its address.
  Wire.beginTransmission(NODE_OLED_ADDR);
  Wire.write(0x00);  // control byte: following bytes are commands
  Wire.write(0xAF);
  Wire.write(0xA5);
  const uint8_t rc = Wire.endTransmission();
  Serial.printf("OLED all-on 2s rc=%u\n", (unsigned)rc);
  delay(2000);

  display.setI2CAddress((uint8_t)(NODE_OLED_ADDR << 1));
  display.begin();
  display.setFont(u8g2_font_6x10_tf);
  display.setPowerSave(0);

  const uint32_t now = millis();
  powerSave_ = false;
  dirty_ = true;
  lastChangeMs_ = now;
  lastRenderMs_ = now;
  render(now);
  dirty_ = false;
#endif
}

void NodeDisplay::notifyChanged() {
#if NODE_OLED_ENABLE
  dirty_ = true;
  lastChangeMs_ = millis();
#endif
}

void NodeDisplay::tick(uint32_t now) {
#if NODE_OLED_ENABLE
  // Blank after a minute with no changes. A change calls notifyChanged(), which
  // refreshes lastChangeMs_ and marks the panel dirty again.
  if (!powerSave_ &&
      elapsedSince(now, lastChangeMs_, NODE_DISPLAY_BLANK_MS)) {
    display.setPowerSave(1);
    powerSave_ = true;
    dirty_ = false;
    return;
  }

  if (!dirty_) {
    return;
  }
  if (!elapsedSince(now, lastRenderMs_, NODE_DISPLAY_REFRESH_MS)) {
    return;  // coalesce bursts; never flush more than every 250 ms
  }

  if (powerSave_) {
    display.setPowerSave(0);
    powerSave_ = false;
  }
  render(now);
  dirty_ = false;
  lastRenderMs_ = now;
#endif
}
