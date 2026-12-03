// HostLink.h - bridge <-> PC serial link (ESP32-Protocol.md sections 2..5).
//
// The bridge side of the protocol: it sends `hello` / `press`, parses incoming
// `state` / `feedback`, and keeps the raw lines so they can be relayed to the
// nodes over ESP-NOW.
#pragma once

#include <stdint.h>

#include "ProtocolLogic.h"

class HostLink {
 public:
  HostLink();

  void begin(unsigned long baud);
  void poll();
  void handshakeTick(uint32_t now);

  void sendHello();
  void sendPress(uint8_t slot, uint32_t eventId);

  bool hasState() const { return hasState_; }
  const HostState& state() const { return state_; }
  const char* stateLine() const { return stateLine_; }
  uint16_t stateLineLength() const { return stateLineLength_; }
  uint32_t stateRevision() const { return stateRevision_; }

  // Bumped once per `state` frame whose roster names or scores changed. Used to
  // push kMsgRoster without resending it on every canPress/selection tick.
  uint32_t rosterRevision() const { return rosterRevision_; }

  const char* lastFeedbackLine() const { return lastFeedbackLine_; }
  uint16_t lastFeedbackLength() const { return lastFeedbackLength_; }

  bool connected() const { return hasState_ || lastRxMs_ != 0; }
  uint32_t lastRxMs() const { return lastRxMs_; }

  typedef void (*FeedbackHandler)(uint8_t slot, uint32_t eventId,
                                  FeedbackKind kind);
  void setFeedbackHandler(FeedbackHandler handler) { feedbackHandler_ = handler; }

 private:
  void processLine(char* line);
  void copyStateLine(const char* raw);
  void copyFeedbackLine(const char* raw);

  HostState state_;
  bool hasState_;
  uint32_t stateRevision_;
  uint32_t rosterRevision_;
  char stateLine_[1024];
  uint16_t stateLineLength_;
  char lastFeedbackLine_[256];
  uint16_t lastFeedbackLength_;

  uint32_t lastRxMs_;
  uint32_t lastHelloMs_;

  char rxBuf_[1024];
  uint16_t rxLen_;

  FeedbackHandler feedbackHandler_;
};
