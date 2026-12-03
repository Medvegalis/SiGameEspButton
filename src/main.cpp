// main.cpp - BRIDGE firmware (PlatformIO env: bridge).
//
// The bridge is the only board wired to the PC. It does two things:
//
//   PC  -> nodes : relays every `state` snapshot from the host to each node
//                  (verbatim when it fits in an ESP-NOW frame, otherwise as the
//                  compact summary the nodes also understand).
//   nodes -> PC  : forwards each received button press as a protocol `press`
//                  frame, with the node's eventId untouched so the host can
//                  dedupe retransmits (protocol section 7.1).
//
// It deliberately implements no game rules (section 7.3): no scoring, no
// first-press-wins, no blocking. The PC decides, the bridge relays, and the
// slot LEDs + optional local buttons are just convenience.
//
// Wiring lives in src/BridgePins.h / platformio.ini.

#include <Arduino.h>

#include <ArduinoJson.h>
#include <stdio.h>
#include <string.h>
#include <WiFi.h>
#include <esp_wifi.h>

#include "BridgeUi.h"
#include "Config.h"
#include "HostLink.h"
#include "ProtocolLogic.h"
#include "RadioPacket.h"
#include "RadioPort.h"
#include "RadioPeers.h"
#include "RosterCodec.h"

static_assert(MAX_PLAYER_SLOTS == 6,
              "The protocol defines exactly six player slots (0..5)");

// ---------------------------------------------------------------------------
// Globals
// ---------------------------------------------------------------------------

static HostLink hostLink;
static BridgeUi ui;

// One reusable frame buffer for everything the bridge sends: header + payload +
// a spare byte so the payload can also be read as a C string.
static uint8_t packetBuffer[RADIO_PACKET_BYTES + 1];
// Scratch space for the compact state summary (only used when the host's own
// line does not fit in one ESP-NOW frame).
static char compactState[RADIO_PAYLOAD_MAX + 1];
static_assert(RADIO_PACKET_BYTES + 1 >= RADIO_HEADER_BYTES + STATE_COMPACT_RESERVE,
              "frame buffer must hold a compact state packet");

// Roster payload: built by RosterCodec and sent as kMsgRoster (internal frame).
static char rosterPayload[ROSTER_PAYLOAD_MAX + 1];
static uint32_t appliedRosterRevision = 0;
static bool hasAppliedRoster = false;

// eventId allocation for the bridge's own local buttons. Seeded from the
// hardware RNG so a bridge reboot cannot make the host treat new presses as
// retransmits of ones it already saw (section 7.1).
static protocol::EventIdAllocator localIds[MAX_PLAYER_SLOTS];

static uint32_t appliedRevision = 0;
static bool hasApplied = false;
static bool radioOk = false;

// --- optional local buttons on the bridge ----------------------------------
struct LocalButton {
  uint8_t slot;
  uint8_t pin;
  bool wasDown;
  bool stable;
  uint32_t changedAtMs;
};

static LocalButton localButtons[MAX_LOCAL_BUTTONS];
static uint8_t localButtonCount = 0;

// ---------------------------------------------------------------------------
// PC -> nodes: relay the latest state
// ---------------------------------------------------------------------------

// Builds {"type":"state","version":1,...} without the roster's names/scores,
// for the rare case where the host's own line does not fit in one ESP-NOW
// frame. Everything a node needs to drive its LED is included.
static uint16_t buildCompactState(const HostState &state, char *out,
                                 uint16_t capacity) {
  if (out == nullptr || capacity < STATE_COMPACT_RESERVE) {
    return 0;
  }

  JsonDocument doc;
  doc["type"] = "state";
  doc["version"] = PROTOCOL_VERSION;
  doc["sequence"] = state.sequence;
  doc["canPress"] = state.canPress;
  if (state.selectedPlayer < 0) {
    doc["selectedPlayer"] = nullptr;
  } else {
    doc["selectedPlayer"] = state.selectedPlayer;
  }

  JsonArray players = doc["players"].to<JsonArray>();
  for (uint8_t slot = 0; slot < MAX_PLAYER_SLOTS; slot++) {
    if (!state.slots[slot].present) {
      continue;
    }
    JsonObject entry = players.add<JsonObject>();
    entry["index"] = slot;
    entry["selected"] = state.slots[slot].selected;
  }

  const size_t written = serializeJson(doc, out, capacity);
  if (written == 0 || written >= capacity) {
    return 0;  // does not fit: never send half a frame
  }
  return (uint16_t)written;
}

// Sends the current snapshot to one node.
static void publishStateTo(uint8_t slot) {
  if (!hostLink.hasState()) {
    return;  // nothing to mirror yet: the node keeps its LEDs dark
  }

  const char *line = hostLink.stateLine();
  uint16_t length = hostLink.stateLineLength();
  if (length > RADIO_PAYLOAD_MAX) {
    // A full roster with long names does not fit in one ESP-NOW frame; the
    // compact form carries everything a node's LED needs.
    length = buildCompactState(hostLink.state(), compactState,
                               sizeof(compactState));
    if (length == 0) {
      return;
    }
    line = compactState;
  }

  packetPack(packetBuffer, kMsgState, slot, 0, line, length);
  radio.sendToNode(slot, reinterpret_cast<RadioPacket *>(packetBuffer));
}

static void publishStateToAll() {
  for (uint8_t slot = 0; slot < MAX_PLAYER_SLOTS; slot++) {
    publishStateTo(slot);
  }
}

// Sends the current roster snapshot (names + summed scores) to one node. This
// is an internal bridge -> node frame; the PC protocol is untouched.
static void publishRosterTo(uint8_t slot) {
  if (!hostLink.hasState()) {
    return;  // nothing to mirror yet
  }

  const size_t length = roster::encode(hostLink.state(), rosterPayload,
                                       sizeof(rosterPayload));
  if (length == 0) {
    return;  // could not render a frame that fits: send nothing
  }

  // Reuse packetBuffer for one pack/send at a time (H2: never nest builds).
  packetPack(packetBuffer, kMsgRoster, slot, 0, rosterPayload,
             (uint16_t)length);
  radio.sendToNode(slot, reinterpret_cast<RadioPacket *>(packetBuffer));
}

static void publishRosterToAll() {
  for (uint8_t slot = 0; slot < MAX_PLAYER_SLOTS; slot++) {
    publishRosterTo(slot);
  }
}

// A `hello` is answered with three frames in a row (ack, state, roster). The
// node stages only one received frame at a time, so sending all three
// back-to-back can drop the roster. Defer it by a short hop; it is idempotent.
static constexpr uint32_t kRosterAfterHelloDelayMs = 50;
static bool rosterPending[MAX_PLAYER_SLOTS] = {false};
static uint32_t rosterScheduledAt[MAX_PLAYER_SLOTS] = {0};

static void scheduleRoster(uint8_t slot, uint32_t now) {
  if (slot >= MAX_PLAYER_SLOTS) {
    return;
  }
  rosterPending[slot] = true;
  rosterScheduledAt[slot] = now;
}

static void pollDeferredRoster(uint32_t now) {
  for (uint8_t slot = 0; slot < MAX_PLAYER_SLOTS; slot++) {
    if (!rosterPending[slot]) {
      continue;
    }
    if (!elapsedSince(now, rosterScheduledAt[slot],
                      kRosterAfterHelloDelayMs)) {
      continue;
    }
    rosterPending[slot] = false;
    publishRosterTo(slot);
  }
}

// ---------------------------------------------------------------------------
// Presses
// ---------------------------------------------------------------------------

static void sendPress(uint8_t slot, uint32_t eventId) {
  if (!protocol::isValidSlot(slot, MAX_PLAYER_SLOTS)) {
    return;  // never emit an out of range frame
  }
  hostLink.sendPress(slot, eventId);
}

static void ackPress(uint8_t slot, uint32_t eventId) {
  packetPack(packetBuffer, kMsgPressAck, slot, eventId, nullptr, 0);
  radio.sendToNode(slot, reinterpret_cast<RadioPacket *>(packetBuffer));
}

// Host -> bridge feedback: show it on the LEDs and pass it on to the node,
// which uses the echoed eventId to stop retransmitting that press.
static void onHostFeedback(uint8_t slot, uint32_t eventId, FeedbackKind kind) {
  ui.flash(slot, eventId, kind);

  if (slot >= MAX_PLAYER_SLOTS) {
    return;
  }
  const char *line = hostLink.lastFeedbackLine();
  const uint16_t length = hostLink.lastFeedbackLength();
  if (length == 0) {
    return;
  }

  packetPack(packetBuffer, kMsgFeedback, slot, eventId, line, length);
  radio.sendToNode(slot, reinterpret_cast<RadioPacket *>(packetBuffer));
}

// ---------------------------------------------------------------------------
// ESP-NOW: node announces itself, then sends presses
// ---------------------------------------------------------------------------

static void pollRadio(uint32_t now) {
  RadioPacket *packet = reinterpret_cast<RadioPacket *>(packetBuffer);
  while (radio.receive(packet)) {
      // Serial.printf("BRIDGE RX msg=%d slot=%d ev=%lu\n", packet->msgId,
      //           packet->slot, (unsigned long)packet->eventId);
    if (!protocol::isValidSlot(packet->slot, MAX_PLAYER_SLOTS)) {
      continue;  // never forward a slot the protocol cannot address
    }

    if (packet->msgId == kMsgHello) {
      // A node restarted, or is new: remember its MAC and answer with the
      // current snapshot so it can light its LED and stop broadcasting.
      const uint8_t slot = packet->slot;
      radio.registerNode(slot, radio.lastSender());
      packetPack(packetBuffer, kMsgHelloAck, slot, 0, nullptr, 0);
      radio.sendToNode(slot, reinterpret_cast<RadioPacket *>(packetBuffer));
      publishStateTo(slot);
      scheduleRoster(slot, now);  // rebooted node gets names/scores too
      continue;
    }

    if (packet->msgId == kMsgPress) {
      // Acknowledge first so the node stops retransmitting, then hand it to the
      // PC. A retransmit keeps its eventId, and if the host already processed
      // it the host answers kind:"duplicate" (section 5.3).
      const uint8_t slot = packet->slot;
      const uint32_t eventId = packet->eventId;
      ackPress(slot, eventId);
      sendPress(slot, eventId);
      continue;
    }
    // kMsgPressAck / kMsgState / kMsgFeedback only ever travel bridge -> node.
  }
}

// ---------------------------------------------------------------------------
// Optional local buttons on the bridge
// ---------------------------------------------------------------------------

// Parses BRIDGE_LOCAL_BUTTONS, a comma separated list of "slot:pin" pairs.
static void setupLocalButtons() {
  localButtonCount = 0;
  const char *spec = BRIDGE_LOCAL_BUTTONS;

  while (*spec != '\0' && localButtonCount < MAX_LOCAL_BUTTONS) {
    while (*spec == ' ' || *spec == ',') {
      spec++;
    }
    if (*spec == '\0') {
      break;
    }

    int slot = -1;
    while (*spec >= '0' && *spec <= '9') {
      slot = (slot < 0 ? 0 : slot * 10) + (*spec - '0');
      spec++;
    }

    int pin = -1;
    if (*spec == ':') {
      spec++;
      while (*spec >= '0' && *spec <= '9') {
        pin = (pin < 0 ? 0 : pin * 10) + (*spec - '0');
        spec++;
      }
    }

    if (protocol::isValidSlot(slot, MAX_PLAYER_SLOTS) && pin > 0 && pin <= 30) {
      LocalButton &button = localButtons[localButtonCount++];
      button.slot = (uint8_t)slot;
      button.pin = (uint8_t)pin;
      button.wasDown = false;
      button.stable = false;
      button.changedAtMs = 0;
      pinMode(button.pin, INPUT_PULLUP);
    }

    while (*spec != '\0' && *spec != ',') {
      spec++;  // discard the rest of a malformed entry
    }
  }
}

static void pollLocalButtons(uint32_t now) {
  for (uint8_t i = 0; i < localButtonCount; i++) {
    LocalButton &button = localButtons[i];
    const bool down = (digitalRead(button.pin) == LOW);

    if (down != button.stable) {
      button.stable = down;
      button.changedAtMs = now;
      continue;  // still bouncing: restart the debounce window
    }
    if (!elapsedSince(now, button.changedAtMs, BUTTON_DEBOUNCE_MS)) {
      continue;
    }

    if (down && !button.wasDown) {
      button.wasDown = true;
      sendPress(button.slot, localIds[button.slot].allocate());
    } else if (!down && button.wasDown) {
      button.wasDown = false;
    }
  }
}

// ---------------------------------------------------------------------------
// setup() / loop()
// ---------------------------------------------------------------------------

void setup() {
  hostLink.begin(ESP_HOST_BAUD);
  ui.begin();
  setupLocalButtons();

  // Seeding from the hardware RNG keeps eventIds unique across bridge reboots.
  for (uint8_t slot = 0; slot < MAX_PLAYER_SLOTS; slot++) {
    localIds[slot].seed(esp_random());
  }

  radioOk = radio.begin();
  Serial.printf("BRIDGE MAC=%s\n", WiFi.macAddress().c_str()); 

  // Pre-register every physically present node so the bridge can unicast to it
  // without waiting for a `hello`. Add one line per board that is actually
  // fitted, using the slot it reports via BUTTON_SLOT.
  static const uint8_t kNode0Mac[6] = { NODE_MAC_SLOT_0 };
  radio.registerNode(0, kNode0Mac);
  static const uint8_t kNode1Mac[6] = { NODE_MAC_SLOT_1 };
  radio.registerNode(1, kNode1Mac);
  static const uint8_t kNode2Mac[6] = { NODE_MAC_SLOT_2 };
  radio.registerNode(2, kNode2Mac);
  static const uint8_t kNode3Mac[6] = { NODE_MAC_SLOT_3 };
  radio.registerNode(3, kNode3Mac);
  Serial.printf("BRIDGE: node slot 0 pre-registered (%02X:%02X:%02X:%02X:%02X:%02X)\n",
                kNode0Mac[0], kNode0Mac[1], kNode0Mac[2], kNode0Mac[3],
                kNode0Mac[4], kNode0Mac[5]);


  hostLink.setFeedbackHandler(&onHostFeedback);

  // Announce ourselves; the host replies with a `state` (section 7.5).
  hostLink.sendHello();
}

void loop() {
  const uint32_t now = millis();

  //  static uint32_t lastDiag = 0;
  // if (elapsedSince(now, lastDiag, 2000)) {
  //   lastDiag = now;
  //   uint8_t prim = 0;
  //   wifi_second_chan_t sec = WIFI_SECOND_CHAN_NONE;
  //   esp_wifi_get_channel(&prim, &sec);
  //   Serial.printf("DIAG radioOk=%d err=%d %s chip=%s ch=%d/%d mac=%s\n",
  //                 (int)radioOk, (int)radio.lastError(),
  //                 esp_err_to_name((esp_err_t)radio.lastError()),
  //                 ESP.getChipModel(), (int)prim, (int)sec,
  //                 WiFi.macAddress().c_str());
  // }

  hostLink.poll();
  hostLink.handshakeTick(now);
  pollRadio(now);
  pollLocalButtons(now);
  ui.setLinkConnected(hostLink.connected() && !elapsedSince(
                                                  now, hostLink.lastRxMs(),
                                                  LINK_LED_TIMEOUT_MS));

  // Mirror a new snapshot locally and push it to the nodes.
  if (hostLink.hasState() &&
      (!hasApplied || hostLink.stateRevision() != appliedRevision)) {
    ui.applyState(hostLink.state());
    appliedRevision = hostLink.stateRevision();
    hasApplied = true;
    publishStateToAll();
  }

  // Names/scores change far less often than canPress/selection, so only push
  // kMsgRoster when HostLink reports that the roster itself changed.
  if (hostLink.hasState() &&
      (!hasAppliedRoster ||
       hostLink.rosterRevision() != appliedRosterRevision)) {
    appliedRosterRevision = hostLink.rosterRevision();
    hasAppliedRoster = true;
    publishRosterToAll();
  }

  // Send the roster for a node that just said hello, after its state frame has
  // had a chance to be consumed.
  pollDeferredRoster(now);

  ui.tick(now);
}
