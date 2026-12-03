// HostLink.cpp - bridge <-> PC serial transport and protocol framing.
#include "HostLink.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <string.h>

namespace {

// Copies `src` into `dst`, truncating to at most dstSize-1 bytes without
// splitting a UTF-8 sequence (the cut never lands on a continuation byte
// 0x80..0xBF). Names are Lithuanian in practice, so this matters (H3).
void copyNameUtf8Safe(char* dst, size_t dstSize, const char* src) {
  if (dstSize == 0) {
    return;
  }
  if (src == nullptr) {
    dst[0] = '\0';
    return;
  }

  size_t len = strlen(src);
  if (len >= dstSize) {
    len = dstSize - 1;
    while (len > 0 && (((unsigned char)src[len]) & 0xC0) == 0x80) {
      len--;
    }
  }
  memcpy(dst, src, len);
  dst[len] = '\0';
}

}  // namespace

HostLink::HostLink()
    : hasState_(false),
      stateRevision_(0),
      rosterRevision_(0),
      stateLineLength_(0),
      lastFeedbackLength_(0),
      lastRxMs_(0),
      lastHelloMs_(0),
      rxLen_(0),
      feedbackHandler_(nullptr) {
  memset(stateLine_, 0, sizeof(stateLine_));
  memset(lastFeedbackLine_, 0, sizeof(lastFeedbackLine_));
  memset(rxBuf_, 0, sizeof(rxBuf_));
}

void HostLink::begin(unsigned long baud) {
  Serial.begin(baud);

  rxLen_ = 0;
  lastRxMs_ = 0;
  lastHelloMs_ = 0;
  hasState_ = false;
  stateRevision_ = 0;
  rosterRevision_ = 0;
  stateLineLength_ = 0;
  lastFeedbackLength_ = 0;
  state_ = HostState();
}

void HostLink::sendHello() {
  JsonDocument doc;
  doc["type"] = "hello";
  doc["version"] = PROTOCOL_VERSION;
  serializeJson(doc, Serial);
  Serial.print('\n');
  lastHelloMs_ = millis();
}

void HostLink::sendPress(uint8_t slot, uint32_t eventId) {
  JsonDocument doc;
  doc["type"] = "press";
  doc["player"] = slot;
  doc["eventId"] = eventId;
  serializeJson(doc, Serial);
  Serial.print('\n');
}

// Resend `hello` until the host answers with a `state` (section 7.5).
void HostLink::handshakeTick(uint32_t now) {
  if (hasState_) {
    return;
  }
  if (!elapsedSince(now, lastHelloMs_, HOST_HELLO_INTERVAL_MS)) {
    return;
  }
  sendHello();
}

void HostLink::poll() {
  while (Serial.available() > 0) {
    const int c = Serial.read();
    if (c < 0) {
      break;
    }

    if (c == '\n') {
      rxBuf_[rxLen_] = '\0';
      processLine(rxBuf_);
      rxLen_ = 0;
    } else if (c != '\r') {
      if (rxLen_ < sizeof(rxBuf_) - 1) {
        rxBuf_[rxLen_++] = (char)c;
      }
      // else: line too long; drop bytes until the next newline.
    }
  }
}

void HostLink::copyStateLine(const char* raw) {
  const size_t len = strlen(raw);
  stateLineLength_ =
      (uint16_t)(len < sizeof(stateLine_) ? len : sizeof(stateLine_) - 1);
  memcpy(stateLine_, raw, stateLineLength_);
  stateLine_[stateLineLength_] = '\0';
}

void HostLink::copyFeedbackLine(const char* raw) {
  const size_t len = strlen(raw);
  lastFeedbackLength_ =
      (uint16_t)(len < sizeof(lastFeedbackLine_) ? len
                                                 : sizeof(lastFeedbackLine_) - 1);
  memcpy(lastFeedbackLine_, raw, lastFeedbackLength_);
  lastFeedbackLine_[lastFeedbackLength_] = '\0';
}

void HostLink::processLine(char* line) {
  // Trim leading spaces/tabs and trailing spaces/tabs/CR (section 2).
  char* start = line;
  while (*start == ' ' || *start == '\t') {
    start++;
  }
  char* end = start + strlen(start);
  while (end > start && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r')) {
    end--;
  }
  *end = '\0';
  if (*start == '\0') {
    return;  // empty line
  }

  JsonDocument doc;
  if (deserializeJson(doc, start) != DeserializationError::Ok) {
    return;  // malformed JSON: silently ignored (section 2)
  }
  if (!doc.is<JsonObject>()) {
    return;  // non-object root: silently ignored
  }

  const char* type = doc["type"] | "";
  if (type == nullptr || *type == '\0') {
    return;  // missing type: silently ignored
  }

  lastRxMs_ = millis();  // any valid frame proves the link is alive

  if (strcmp(type, "state") == 0) {
    copyStateLine(start);

    // Build the new snapshot aside first: roster changes must be detected
    // before the previous names/scores are overwritten.
    HostState next = state_;
    next.sequence = doc["sequence"] | 0u;
    next.canPress = doc["canPress"] | false;
    if (doc["selectedPlayer"].isNull()) {
      next.selectedPlayer = -1;
    } else {
      next.selectedPlayer = (int8_t)(doc["selectedPlayer"] | -1);
    }

    for (uint8_t i = 0; i < MAX_PLAYER_SLOTS; i++) {
      next.slots[i].present = false;
      next.slots[i].selected = false;
      next.slots[i].name[0] = '\0';
      next.slots[i].sum = 0;
    }
    const JsonArray players = doc["players"].as<JsonArray>();
    for (JsonObject entry : players) {
      const int index = entry["index"] | -1;
      if (index < 0 || index >= MAX_PLAYER_SLOTS) {
        continue;
      }
      next.slots[index].present = true;
      next.slots[index].selected = entry["selected"] | false;
      copyNameUtf8Safe(next.slots[index].name,
                       sizeof(next.slots[index].name), entry["name"] | "");
      next.slots[index].sum = (int32_t)(entry["sum"] | 0);
    }

    // Only a name/sum (or presence) change bumps the roster revision. A state
    // tick that only flips canPress/selected must not resend kMsgRoster.
    bool rosterChanged = false;
    for (uint8_t i = 0; i < MAX_PLAYER_SLOTS; i++) {
      if (next.slots[i].present != state_.slots[i].present ||
          next.slots[i].sum != state_.slots[i].sum ||
          strcmp(next.slots[i].name, state_.slots[i].name) != 0) {
        rosterChanged = true;
        break;
      }
    }

    state_ = next;
    if (rosterChanged) {
      rosterRevision_++;
    }

    hasState_ = true;
    stateRevision_++;
  } else if (strcmp(type, "feedback") == 0) {
    copyFeedbackLine(start);

    const int slot = doc["player"] | -1;
    const uint32_t eventId = doc["eventId"] | 0u;
    const FeedbackKind kind = protocol::feedbackKindFromString(doc["kind"] | "");
    if (feedbackHandler_ != nullptr) {
      // (uint8_t)(-1) == 255, which the bridge treats as "no such slot".
      feedbackHandler_((uint8_t)slot, eventId, kind);
    }
  }
  // `hello` or anything else: only lastRxMs_ is refreshed.
}
