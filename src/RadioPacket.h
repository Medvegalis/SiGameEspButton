// RadioPacket.h - fixed ESP-NOW frame shared by the bridge and the nodes.
//
// Layout (little-endian, packed):
//   byte 0      msgId   (see RadioMsgId)
//   byte 1      slot    (zero-based player slot 0..5)
//   bytes 2..5  eventId (uint32_t, echo of the press event)
//   bytes 6..   payload (NUL-terminated JSON text for state/feedback, empty
//                        otherwise)
#pragma once

#include <stdint.h>
#include <string.h>

#include "Config.h"

enum RadioMsgId : uint8_t {
  kMsgHello = 1,     // node  -> bridge : "I am here"
  kMsgHelloAck = 2,  // bridge -> node   : "I see you"
  kMsgPress = 3,     // node  -> bridge : physical button press
  kMsgPressAck = 4,  // bridge -> node   : press received, stop retrying
  kMsgState = 5,     // bridge -> node   : state snapshot (JSON)
  kMsgFeedback = 6,  // bridge -> node   : press outcome (JSON)
  kMsgRoster = 7,    // bridge -> node   : names/scores snapshot (internal JSON)
};

#pragma pack(push, 1)
struct RadioPacket {
  uint8_t msgId;
  uint8_t slot;
  uint32_t eventId;
  uint8_t payload[RADIO_PAYLOAD_MAX];
};
#pragma pack(pop)

// Writes one frame into `buf` (at least RADIO_PACKET_BYTES + 1 bytes). The
// payload is NUL-terminated so receivers can treat it as a C string.
inline void packetPack(uint8_t* buf, uint8_t msgId, uint8_t slot,
                       uint32_t eventId, const char* payload,
                       uint16_t payloadLen) {
  RadioPacket* pkt = reinterpret_cast<RadioPacket*>(buf);
  pkt->msgId = msgId;
  pkt->slot = slot;
  pkt->eventId = eventId;

  if (payloadLen > RADIO_PAYLOAD_MAX) {
    payloadLen = RADIO_PAYLOAD_MAX;
  }
  if (payload != nullptr && payloadLen > 0) {
    memcpy(pkt->payload, payload, payloadLen);
  }
  pkt->payload[payloadLen] = '\0';


}
