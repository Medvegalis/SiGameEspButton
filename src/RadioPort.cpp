// RadioPort.cpp - ESP-NOW transport used by both firmware roles.
#include "RadioPort.h"
#include "RadioPeers.h"

#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <string.h>

namespace {

constexpr uint8_t kChannel = 1;
constexpr uint8_t kBroadcast[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
constexpr uint8_t kBridgeMac[6] = { BRIDGE_MAC_BYTES };

// The receive callback runs in the WiFi task, so it only stages the frame; the
// main loop picks it up via receive().
volatile bool s_hasFrame = false;
RadioPacket s_rxFrame;
uint8_t s_rxMac[6] = {0};

void onDataRecv(const uint8_t* mac, const uint8_t* data, int len) {
  // Debug: proves whether the ESP-NOW RX callback fires at all. If this never
  // prints while the peer's onDataSent() reports SUCCESS, the frame was ACKed
  // by the MAC but never handed to the callback.
  // Serial.printf("RX cb len=%d from=%02X:%02X:%02X:%02X:%02X:%02X\n", len, mac[0],
  //               mac[1], mac[2], mac[3], mac[4], mac[5]);
  if (s_hasFrame) {
    return;  // main loop has not consumed the previous frame yet
  }
  memset(&s_rxFrame, 0, sizeof(s_rxFrame));
  const size_t n =
      (len > (int)sizeof(s_rxFrame)) ? sizeof(s_rxFrame) : (size_t)len;
  memcpy(&s_rxFrame, data, n);
  memcpy(s_rxMac, mac, 6);
  s_hasFrame = true;
}

void onDataSent(const uint8_t* mac, esp_now_send_status_t status) {
  // For a UNICAST destination this status is a real delivery indicator: SUCCESS
  // means the receiver ACKed the frame at the MAC layer. (For broadcast there
  // is no ACK, so SUCCESS is meaningless.)
  // Serial.printf("TX status=%s to=%02X:%02X:%02X:%02X:%02X:%02X\n",
  //               status == ESP_NOW_SEND_SUCCESS ? "OK" : "FAIL", mac[0], mac[1],
  //               mac[2], mac[3], mac[4], mac[5]);
}

void addPeer(const uint8_t* mac) {
  if (esp_now_is_peer_exist(mac)) {
    return;
  }
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, mac, 6);
  peer.channel = kChannel;
  peer.encrypt = false;
  // `ifidx` stays 0, which is the STA interface in every esp-idf version.
  esp_now_add_peer(&peer);
}

// Header + JSON text + its NUL terminator. packetPack() always NUL-terminates
// the payload, so scanning for NUL is safe even for short frames.
size_t frameBytes(const RadioPacket* pkt) {
  const char* payload = reinterpret_cast<const char*>(pkt->payload);
  size_t n = 0;
  while (n < RADIO_PAYLOAD_MAX && payload[n] != '\0') {
    n++;
  }
  return RADIO_HEADER_BYTES + n + 1;
}

}  // namespace

// Single shared instance used by both main.cpp (bridge) and node_main.cpp.
RadioPort radio;

bool RadioPort::begin() {
  memset(peerMac_, 0, sizeof(peerMac_));
  memset(peerKnown_, 0, sizeof(peerKnown_));

  WiFi.mode(WIFI_STA);
  // Stay off any AP: joining one would move us to its channel and ESP-NOW would
  // then talk on the wrong frequency.
  WiFi.disconnect();
  delay(100);

  // Configure the radio BEFORE esp_now_init(). On ESP32-S2/S3/C3 the channel
  // and power-save state are only applied reliably to the ESP-NOW RX filter
  // when they are in place before the ESP-NOW module initialises; setting the
  // channel afterwards can leave RX silently dead while TX still reports OK.
  const esp_err_t psErr = esp_wifi_set_ps(WIFI_PS_NONE);
  const esp_err_t chErr = esp_wifi_set_channel(kChannel, WIFI_SECOND_CHAN_NONE);

  const esp_err_t err = esp_now_init();
  lastError_ = (int)err;

  // Serial.printf("RADIO init=%s ps=%s ch=%s\n", esp_err_to_name(err),
  //               esp_err_to_name(psErr), esp_err_to_name(chErr));

  if (err != ESP_OK) {
    return false;
  }

  esp_now_register_recv_cb(onDataRecv);
  esp_now_register_send_cb(onDataSent);
  // Keep the broadcast peer so legacy broadcast senders still work.
  addPeer(kBroadcast);
#if defined(ROLE_NODE)
  // Only the node unicasts to the bridge; adding the bridge MAC as a peer on
  // the bridge itself would just be a self-reference.
  addPeer(kBridgeMac);
#endif
  return true;
}

bool RadioPort::receive(RadioPacket* out) {
  if (!s_hasFrame) {
    return false;
  }
  if (out != nullptr) {
    memcpy(out, &s_rxFrame, sizeof(RadioPacket));
  }
  memcpy(lastSender_, s_rxMac, 6);
  s_hasFrame = false;
  return true;
}

void RadioPort::registerNode(uint8_t slot, const uint8_t* mac) {
  if (slot >= MAX_PLAYER_SLOTS) {
    return;
  }
  memcpy(peerMac_[slot], mac, 6);
  peerKnown_[slot] = true;
  addPeer(mac);
}

void RadioPort::sendToNode(uint8_t slot, const RadioPacket* pkt) {
  if (slot >= MAX_PLAYER_SLOTS || !peerKnown_[slot]) {
    return;
  }
  esp_now_send(peerMac_[slot], reinterpret_cast<const uint8_t*>(pkt),
               frameBytes(pkt));
}

void RadioPort::sendToBridge(const RadioPacket* pkt) {
  esp_err_t err = esp_now_send(kBridgeMac, reinterpret_cast<const uint8_t*>(pkt),
               frameBytes(pkt));
    // Serial.printf("esp_now_send err=%d (%s)\n", (int)err, esp_err_to_name(err));

}
