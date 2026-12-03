// NodeRoster.h - read-only view of the node's roster cache and display signals.
//
// Implemented by node_main.cpp and used by the optional NodeDisplay renderer.
// Keeping it in its own header lets NodeDisplay.cpp stay independent of the
// node firmware's internals.
#pragma once

#include <stdint.h>

// nullptr when the slot has no player in the last good kMsgRoster snapshot.
const char* rosterName(uint8_t slot);

// 0 when the slot has no player.
int32_t rosterSum(uint8_t slot);

// True after the first fully valid kMsgRoster frame.
bool rosterReady();

// Latest `canPress` from the host state snapshot.
bool nodeCanPress();

// True for NODE_ACCEPTED_HOLD_MS after feedback kind:"accepted".
bool nodeAcceptedFeedback(uint32_t now);
uint8_t nodeAcceptedSlot();
