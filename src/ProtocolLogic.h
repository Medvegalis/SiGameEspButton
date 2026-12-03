// ProtocolLogic.h - pure protocol rules from ESP32-Protocol.md.
//
// This header is deliberately free of Arduino and JSON dependencies so the
// fiddly rules (eventId uniqueness, press retries, slot ranges) can be unit
// tested on the host with `pio test -e native`.
#pragma once

#include <stdint.h>
#include <string.h>

#include "Config.h"

// Host answer to a `press` (ESP32-Protocol.md section 5.3).
enum class FeedbackKind : uint8_t {
  kUnknown = 0,
  kAccepted = 1,
  kRejected = 2,
  kOutOfRange = 3,
  kDuplicate = 4,
};

// What the bridge keeps about one roster slot (state snapshot, section 5.1).
// `name` and `sum` are mirrored from the host's `players[]` entries and are
// also the source of the internal kMsgRoster frame sent to the nodes.
struct PlayerSlotState {
  bool present;
  bool selected;
  char name[PLAYER_NAME_MAX];
  int32_t sum;

  PlayerSlotState() : present(false), selected(false), sum(0) { name[0] = '\0'; }
};

// The bridge's working copy of the last `state` snapshot from the host.
struct HostState {
  uint32_t sequence;
  bool canPress;
  int8_t selectedPlayer;  // -1 means null

  PlayerSlotState slots[MAX_PLAYER_SLOTS];

  HostState() : sequence(0), canPress(false), selectedPlayer(-1) {}
};

namespace protocol {

// Sections 4.2 / 7.2: only slots 0..5 are addressable.
inline bool isValidSlot(int slot, int maxSlots) {
  return slot >= 0 && slot < maxSlots;
}

inline FeedbackKind feedbackKindFromString(const char* s) {
  if (s == nullptr) {
    return FeedbackKind::kUnknown;
  }
  if (strcmp(s, "accepted") == 0) return FeedbackKind::kAccepted;
  if (strcmp(s, "rejected") == 0) return FeedbackKind::kRejected;
  if (strcmp(s, "out_of_range") == 0) return FeedbackKind::kOutOfRange;
  if (strcmp(s, "duplicate") == 0) return FeedbackKind::kDuplicate;
  return FeedbackKind::kUnknown;
}

// Section 7.1: hands out unique, non-zero eventIds. Seed from the hardware RNG
// so a reboot cannot make new presses look like retransmits to the host.
class EventIdAllocator {
 public:
  EventIdAllocator() : next_(1) {}

  void seed(uint32_t value) {
    next_ = value;
    if (next_ == 0) {
      next_ = 1;
    }
  }

  uint32_t allocate() {
    const uint32_t id = next_;
    next_++;
    if (next_ == 0) {
      next_ = 1;  // never hand out zero
    }
    return id;
  }

 private:
  uint32_t next_;
};

// Section 7.1 / 9.6: retransmit the same eventId until acknowledged, then give
// up. The caller makes the first transmission; this only schedules the retries.
class PressRetry {
 public:
  PressRetry() : eventId_(0), nextDue_(0), maxAttempts_(0), intervalMs_(0), sent_(0) {}

  void begin(uint32_t eventId, uint32_t now, uint8_t maxAttempts,
             uint32_t intervalMs) {
    eventId_ = eventId;
    nextDue_ = now + intervalMs;
    maxAttempts_ = maxAttempts;
    intervalMs_ = intervalMs;
    sent_ = 1;  // the caller already sent the first attempt
  }

  uint32_t eventId() const { return eventId_; }

  // True when a retry is due; writes the eventId to reuse into `out`.
  bool pollDue(uint32_t now, uint32_t* out) {
    if (eventId_ == 0 || sent_ >= maxAttempts_) {
      return false;
    }
    if ((int32_t)(now - nextDue_) < 0) {
      return false;  // not due yet (wrap-safe)
    }
    if (out != nullptr) {
      *out = eventId_;
    }
    sent_++;
    nextDue_ = now + intervalMs_;
    return true;
  }

  // An ack for exactly this press stops retransmission.
  void complete(uint32_t eventId) {
    if (eventId_ != 0 && eventId_ == eventId) {
      eventId_ = 0;
      sent_ = 0;
      maxAttempts_ = 0;
    }
  }

  bool abandoned() const { return eventId_ != 0 && sent_ >= maxAttempts_; }

 private:
  uint32_t eventId_;
  uint32_t nextDue_;
  uint8_t maxAttempts_;
  uint32_t intervalMs_;
  uint8_t sent_;
};

}  // namespace protocol
