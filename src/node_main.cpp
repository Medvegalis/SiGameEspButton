// node_main.cpp - NODE firmware (PlatformIO env: node).
//
// One node per physical button. It does exactly what the protocol expects of a
// node: send `hello` until the bridge acknowledges, forward every debounced
// press as a `press` with a fresh eventId (retrying until the bridge acks), and
// mirror `state`/`feedback` onto a single status LED. No game rules live here
// (protocol section 7.3).
//
// The Arduino framework's setup()/loop() are supplied by arduino_main_stub.cpp,
// which calls nodeSetup()/nodeLoop() below.

#include <Arduino.h>
#include <ArduinoJson.h>
#include <string.h>
#include <Wifi.h>
#include <esp_wifi.h>

#include "Config.h"
#include "NodeDisplay.h"
#include "NodeRoster.h"
#include "ProtocolLogic.h"
#include "RadioPacket.h"
#include "RadioPort.h"

namespace {

constexpr uint8_t kPressMaxAttempts = 3;
constexpr uint32_t kPressRetryIntervalMs = 150;
constexpr uint32_t kHelloIntervalMs = 500;
constexpr uint32_t kMacLogIntervalMs = 5000;

protocol::EventIdAllocator eventIds;
protocol::PressRetry pressRetry;

bool bridgeKnown = false;
uint32_t lastHelloMs = 0;

// LED state.
bool baseLedOn = false;
uint32_t flashUntil = 0;
uint32_t lastToggle = 0;
uint32_t blinkPeriod = 80;
bool blinkOn = false;
static bool radioOk = false;

// Button state (active-low with pull-up).
bool buttonStable = false;
bool buttonWasDown = false;
uint32_t buttonChangedAt = 0;
uint32_t buttonDownSince = 0;

// Reusable frame buffer (header + payload + spare byte).
uint8_t frameBuffer[RADIO_PACKET_BYTES + 1];

// Roster cache from the internal kMsgRoster frame. Only ever replaced by a
// fully valid snapshot (commit-on-success), so a truncated frame cannot
// partially overwrite good names.
char rosterNames[MAX_PLAYER_SLOTS][PLAYER_NAME_MAX];
int32_t rosterSums[MAX_PLAYER_SLOTS];
bool rosterPresent[MAX_PLAYER_SLOTS];
bool rosterValid = false;

// Signals the optional OLED renderer reads (see NodeRoster.h).
bool canPressState = false;
uint8_t acceptedSlot = 0xFF;
uint32_t acceptedAtMs = 0;
bool acceptedSeen = false;

void sendHelloNow() {
  packetPack(frameBuffer, kMsgHello, BUTTON_SLOT, 0, nullptr, 0);
  radio.sendToBridge(reinterpret_cast<RadioPacket*>(frameBuffer));
  lastHelloMs = millis();
}

void sendPressNow(uint32_t eventId) {
  // Serial.printf("SEND press id=%lu slot=%d\n", (unsigned long)eventId, BUTTON_SLOT);
  packetPack(frameBuffer, kMsgPress, BUTTON_SLOT, eventId, nullptr, 0);
  radio.sendToBridge(reinterpret_cast<RadioPacket*>(frameBuffer));
}

void handleState(const char* payload) {
  JsonDocument doc;
  if (deserializeJson(doc, payload) != DeserializationError::Ok) {
    return;
  }
  if (!doc.is<JsonObject>()) {
    return;
  }
  if (strcmp(doc["type"] | "", "state") != 0) {
    return;
  }

  bridgeKnown = true;

  const bool canPress = doc["canPress"] | false;
  const int selectedPlayer =
      doc["selectedPlayer"].isNull() ? -1 : (int)(doc["selectedPlayer"] | -1);
  canPressState = canPress;

  bool present = false;
  bool selected = false;
  const JsonArray players = doc["players"].as<JsonArray>();
  for (JsonObject entry : players) {
    if ((entry["index"] | -1) == BUTTON_SLOT) {
      present = true;
      selected = entry["selected"] | false;
    }
  }
  if (selectedPlayer == BUTTON_SLOT) {
    selected = true;
  }

  baseLedOn = present && (canPress || selected);
  if (flashUntil == 0) {
    digitalWrite(NODE_LED_PIN, baseLedOn ? HIGH : LOW);
  }

  nodeDisplay.notifyChanged();
}

void handleFeedback(const char* payload) {
  JsonDocument doc;
  if (deserializeJson(doc, payload) != DeserializationError::Ok) {
    return;
  }
  if (!doc.is<JsonObject>()) {
    return;
  }
  if (strcmp(doc["type"] | "", "feedback") != 0) {
    return;
  }

  const FeedbackKind kind = protocol::feedbackKindFromString(doc["kind"] | "");
  const int player = doc["player"] | -1;
  const uint32_t now = millis();

  switch (kind) {
    case FeedbackKind::kAccepted:
      blinkPeriod = 80;
      flashUntil = now + 500;
      acceptedSlot = (player >= 0 && player < MAX_PLAYER_SLOTS)
                         ? (uint8_t)player
                         : (uint8_t)BUTTON_SLOT;
      acceptedAtMs = now;
      acceptedSeen = true;
      nodeDisplay.notifyChanged();  // show the winner screen
      break;
    case FeedbackKind::kRejected:
    case FeedbackKind::kOutOfRange:
      blinkPeriod = 200;
      flashUntil = now + 600;
      break;
    default:
      return;  // duplicate / unknown: ignore
  }

  blinkOn = true;
  lastToggle = now;
  digitalWrite(NODE_LED_PIN, HIGH);
}

// Internal kMsgRoster payload: {"r":[[slot,"name",sum],...]} (present players
// only, ascending slot). Parse into temporaries and commit only when the whole
// frame is valid, so a truncated frame cannot partially overwrite good data.
void handleRoster(const char* payload) {
  JsonDocument doc;
  if (deserializeJson(doc, payload) != DeserializationError::Ok) {
    return;
  }
  if (!doc.is<JsonObject>()) {
    return;
  }
  const JsonArray entries = doc["r"].as<JsonArray>();
  if (entries.isNull()) {
    return;
  }

  char names[MAX_PLAYER_SLOTS][PLAYER_NAME_MAX] = {};
  int32_t sums[MAX_PLAYER_SLOTS] = {};
  bool present[MAX_PLAYER_SLOTS] = {};
  uint8_t count = 0;

  for (JsonVariant value : entries) {
    if (!value.is<JsonArray>()) {
      return;
    }
    const JsonArray entry = value.as<JsonArray>();
    if (entry.size() != 3u) {
      return;
    }

    const int slot = entry[0] | -1;
    if (slot < 0 || slot >= MAX_PLAYER_SLOTS || present[slot]) {
      return;  // out-of-range or duplicate slot: reject the whole frame
    }

    const char* name = entry[1] | "";
    if (name == nullptr) {
      return;
    }
    const size_t nameLength = strlen(name);
    if (nameLength >= PLAYER_NAME_MAX) {
      return;  // over-long name: reject the whole frame
    }

    memcpy(names[slot], name, nameLength + 1);
    sums[slot] = (int32_t)(entry[2] | 0);
    present[slot] = true;
    count++;
  }

  // Commit the complete snapshot.
  for (uint8_t slot = 0; slot < MAX_PLAYER_SLOTS; slot++) {
    memcpy(rosterNames[slot], names[slot], PLAYER_NAME_MAX);
    rosterSums[slot] = sums[slot];
    rosterPresent[slot] = present[slot];
  }
  rosterValid = true;
  Serial.printf("ROSTER players=%u\n", (unsigned)count);
  nodeDisplay.notifyChanged();
}

void pollRadio() {
  RadioPacket* pkt = reinterpret_cast<RadioPacket*>(frameBuffer);
  while (radio.receive(pkt)) {
    Serial.printf("RX msg=%d slot=%d ev=%lu\n", pkt->msgId, pkt->slot,
                (unsigned long)pkt->eventId);
    const char* payload = reinterpret_cast<const char*>(pkt->payload);
    switch (pkt->msgId) {
      case kMsgHelloAck:
        bridgeKnown = true;
        break;
      case kMsgPressAck:
        pressRetry.complete(pkt->eventId);
        break;
      case kMsgState:
        handleState(payload);
        break;
      case kMsgFeedback:
        handleFeedback(payload);
        break;
      case kMsgRoster:
        handleRoster(payload);
        break;
      default:
        break;
    }
  }
}

void pollButton(uint32_t now) {
  const bool down = (digitalRead(NODE_BUTTON_PIN) == LOW);

  if (down != buttonStable) {
    buttonStable = down;
    buttonChangedAt = now;
    return;  // still bouncing
  }
  if (!elapsedSince(now, buttonChangedAt, BUTTON_DEBOUNCE_MS)) {
    return;
  }

  if (down && !buttonWasDown) {
    buttonWasDown = true;
    buttonDownSince = now;
    const uint32_t id = eventIds.allocate();
    sendPressNow(id);
    pressRetry.begin(id, now, kPressMaxAttempts, kPressRetryIntervalMs);
  } else if (!down && buttonWasDown) {
    buttonWasDown = false;
    buttonDownSince = 0;
  }
}

void pollHello(uint32_t now) {
  // Hold the button to force a hello burst for link testing; otherwise hello
  // until the bridge has acknowledged us.
  const bool held = buttonWasDown && (digitalRead(NODE_BUTTON_PIN) == LOW) &&
                    buttonDownSince != 0 &&
                    elapsedSince(now, buttonDownSince, NODE_HELLO_HOLD_MS);

  if (held || !bridgeKnown) {
    if (elapsedSince(now, lastHelloMs, kHelloIntervalMs)) {
      sendHelloNow();
    }
  }
}

void tickLed(uint32_t now) {
  if (flashUntil == 0) {
    return;
  }
  if ((int32_t)(now - flashUntil) >= 0) {
    flashUntil = 0;
    digitalWrite(NODE_LED_PIN, baseLedOn ? HIGH : LOW);
  } else if (elapsedSince(now, lastToggle, blinkPeriod)) {
    lastToggle = now;
    blinkOn = !blinkOn;
    digitalWrite(NODE_LED_PIN, blinkOn ? HIGH : LOW);
  }
}

}  // namespace

// --- roster/state accessors for the optional display (NodeRoster.h) ---------
const char* rosterName(uint8_t slot) {
  if (slot >= MAX_PLAYER_SLOTS || !rosterPresent[slot]) {
    return nullptr;  // slot has no player in the last good snapshot
  }
  return rosterNames[slot];
}

int32_t rosterSum(uint8_t slot) {
  if (slot >= MAX_PLAYER_SLOTS || !rosterPresent[slot]) {
    return 0;
  }
  return rosterSums[slot];
}

bool rosterReady() { return rosterValid; }

bool nodeCanPress() { return canPressState; }

bool nodeAcceptedFeedback(uint32_t now) {
  return acceptedSeen && !elapsedSince(now, acceptedAtMs, NODE_ACCEPTED_HOLD_MS);
}

uint8_t nodeAcceptedSlot() { return acceptedSlot; }

void nodeSetup() {
  Serial.begin(115200);
  delay(200);

  pinMode(NODE_BUTTON_PIN, INPUT_PULLUP);
  pinMode(NODE_LED_PIN, OUTPUT);
  digitalWrite(NODE_LED_PIN, LOW);

  memset(rosterNames, 0, sizeof(rosterNames));
  memset(rosterSums, 0, sizeof(rosterSums));
  memset(rosterPresent, 0, sizeof(rosterPresent));
  rosterValid = false;
  nodeDisplay.begin();

  eventIds.seed(esp_random());
  radioOk = radio.begin();
  // Print the STA MAC the bridge must target; this is the value that belongs in
  // src/RadioPeers.h as NODE_MAC_SLOT_<n>.
  Serial.printf("NODE MAC=%s slot=%d radioOk=%d\n", WiFi.macAddress().c_str(),
                BUTTON_SLOT, (int)radioOk);

  sendHelloNow();
}

void nodeLoop() {
  const uint32_t now = millis();

  // Repeat the boot MAC line: on USB CDC the monitor usually attaches after the
  // board has already booted, so the setup() print is missed.
  // static uint32_t lastMacLog = 0;
  // if (elapsedSince(now, lastMacLog, kMacLogIntervalMs)) {
  //   lastMacLog = now;
  //   Serial.printf("NODE MAC=%s slot=%d\n", WiFi.macAddress().c_str(), BUTTON_SLOT);
  // }

  pollRadio();
  pollButton(now);
  pollHello(now);

  uint32_t retryId = 0;
  if (pressRetry.pollDue(now, &retryId)) {
    sendPressNow(retryId);
  }
  tickLed(now);
  nodeDisplay.tick(now);
}
