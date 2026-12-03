// RadioPort.h - tiny ESP-NOW wrapper shared by the bridge and the nodes.
//
// The bridge owns the "master" side: it remembers the MAC of each node that
// said hello and answers with a unicast. Nodes are as simple as possible: they
// broadcast to the bridge and accept anything addressed to them.
#pragma once

#include <stdint.h>

#include "Config.h"
#include "RadioPacket.h"

class RadioPort {
 public:
  bool begin();

  // Non-blocking: returns true and fills `out` when a frame is queued.
  bool receive(RadioPacket* out);

  const uint8_t* lastSender() const { return lastSender_; }

  // Bridge side.
  void registerNode(uint8_t slot, const uint8_t* mac);
  void sendToNode(uint8_t slot, const RadioPacket* pkt);

  // Node side (broadcast to the bridge).
  void sendToBridge(const RadioPacket* pkt);
  int lastError() const { return lastError_; }
  

 private:
 int lastError_ = 0;
  uint8_t lastSender_[6] = {0};
  uint8_t peerMac_[MAX_PLAYER_SLOTS][6] = {};
  bool peerKnown_[MAX_PLAYER_SLOTS] = {false};
};

extern RadioPort radio;
