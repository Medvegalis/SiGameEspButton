// test_roster_codec.cpp - host tests for the internal kMsgRoster encoder.
//
//   pio test -e native
//
// The encoder is pure header-only C++ (RosterCodec.h) so the wire budget,
// escaping and UTF-8 truncation rules can be verified without hardware.
#include <unity.h>

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "RosterCodec.h"

namespace {

constexpr size_t kBufCapacity = ROSTER_PAYLOAD_MAX + 1;

void setSlot(HostState& state, uint8_t slot, const char* name, int32_t sum) {
  state.slots[slot].present = true;
  state.slots[slot].selected = false;
  snprintf(state.slots[slot].name, sizeof(state.slots[slot].name), "%s", name);
  state.slots[slot].sum = sum;
}

bool isValidUtf8(const char* text) {
  const unsigned char* s = reinterpret_cast<const unsigned char*>(text);
  size_t i = 0;
  while (s[i] != 0) {
    if (s[i] < 0x80) {
      i++;
      continue;
    }
    size_t length = 0;
    if ((s[i] & 0xE0) == 0xC0) {
      length = 2;
    } else if ((s[i] & 0xF0) == 0xE0) {
      length = 3;
    } else if ((s[i] & 0xF8) == 0xF0) {
      length = 4;
    } else {
      return false;  // lone continuation or invalid lead byte
    }
    for (size_t k = 1; k < length; k++) {
      if ((s[i + k] & 0xC0) != 0x80) {
        return false;
      }
    }
    i += length;
  }
  return true;
}

size_t countChar(const char* text, char needle) {
  size_t count = 0;
  for (; *text != '\0'; text++) {
    if (*text == needle) {
      count++;
    }
  }
  return count;
}

}  // namespace

void setUp() {}
void tearDown() {}

// T1: 3 present slots -> exact string, length 48.
void test_three_present_slots() {
  HostState state;
  setSlot(state, 0, "Ana", 100);
  setSlot(state, 1, "Ben", -5);
  setSlot(state, 3, "Chloe", 0);

  char out[kBufCapacity];
  const size_t len = roster::encode(state, out, sizeof(out));

  TEST_ASSERT_EQUAL_UINT32(48u, (uint32_t)len);
  TEST_ASSERT_EQUAL_STRING(
      "{\"r\":[[0,\"Ana\",100],[1,\"Ben\",-5],[3,\"Chloe\",0]]}", out);
}

// T2: quote/backslash escaping and control bytes as \u00XX.
void test_escaping() {
  HostState state;
  setSlot(state, 0, "A\"B\\C", 0);  // A " B \ C
  setSlot(state, 1, "\x01", 0);

  char out[kBufCapacity];
  const size_t len = roster::encode(state, out, sizeof(out));

  TEST_ASSERT_TRUE(len > 0);
  TEST_ASSERT_EQUAL_STRING(
      "{\"r\":[[0,\"A\\\"B\\\\C\",0],[1,\"\\u0001\",0]]}", out);
}

// T3: 6 players, 23-char names, INT32_MIN sums -> <= 240, all slots present.
void test_six_long_names_and_min_sums_fit() {
  HostState state;
  char name[PLAYER_NAME_MAX];
  memset(name, 'A', PLAYER_NAME_MAX - 1);
  name[PLAYER_NAME_MAX - 1] = '\0';

  for (uint8_t slot = 0; slot < MAX_PLAYER_SLOTS; slot++) {
    setSlot(state, slot, name, INT32_MIN);
  }

  char out[kBufCapacity];
  const size_t len = roster::encode(state, out, sizeof(out));

  TEST_ASSERT_TRUE(len > 0);
  TEST_ASSERT_TRUE(len <= (size_t)ROSTER_PAYLOAD_MAX);
  TEST_ASSERT_EQUAL_INT(0, (int)out[len]);  // NUL-terminated
  TEST_ASSERT_TRUE(isValidUtf8(out));

  // The prefix contributes one '['; every present slot contributes another.
  TEST_ASSERT_EQUAL_UINT32((uint32_t)(MAX_PLAYER_SLOTS + 1),
                           (uint32_t)countChar(out, '['));
  for (uint8_t slot = 0; slot < MAX_PLAYER_SLOTS; slot++) {
    char needle[8];
    snprintf(needle, sizeof(needle), "[%u,\"", (unsigned)slot);
    TEST_ASSERT_NOT_NULL(strstr(out, needle));
  }
}

// T4: absent slots are omitted; an empty roster renders as {"r":[]}.
void test_absent_slots_and_empty_roster() {
  HostState state;
  setSlot(state, 2, "Zed", 7);

  char out[kBufCapacity];
  size_t len = roster::encode(state, out, sizeof(out));
  TEST_ASSERT_EQUAL_STRING("{\"r\":[[2,\"Zed\",7]]}", out);

  HostState empty;
  len = roster::encode(empty, out, sizeof(out));
  TEST_ASSERT_EQUAL_UINT32(8u, (uint32_t)len);
  TEST_ASSERT_EQUAL_STRING("{\"r\":[]}", out);
}

// T5: capacity too small -> returns 0 and leaves the buffer untouched.
void test_too_small_capacity_leaves_buffer_untouched() {
  HostState state;
  setSlot(state, 0, "Ana", 1);

  char out[32];
  memset(out, 0xAA, sizeof(out));

  TEST_ASSERT_EQUAL_UINT32(0u, (uint32_t)roster::encode(state, out, 4));
  for (size_t i = 0; i < sizeof(out); i++) {
    TEST_ASSERT_EQUAL_INT(0xAA, (int)(unsigned char)out[i]);
  }

  TEST_ASSERT_EQUAL_UINT32(0u, (uint32_t)roster::encode(state, nullptr,
                                                      sizeof(out)));
  TEST_ASSERT_EQUAL_UINT32(0u, (uint32_t)roster::encode(state, out, 0));
}

// T6: a 2-byte UTF-8 sequence straddling the truncation point is never split.
void test_truncation_never_splits_utf8() {
  HostState state;

  char name[PLAYER_NAME_MAX];
  size_t pos = 0;
  for (int i = 0; i < 11; i++) {  // 11 * 2 bytes + 'A' = 23 bytes
    name[pos++] = (char)0xC3;
    name[pos++] = (char)0xA9;
  }
  name[pos++] = 'A';
  name[pos] = '\0';

  for (uint8_t slot = 0; slot < MAX_PLAYER_SLOTS; slot++) {
    setSlot(state, slot, name, INT32_MIN);
  }

  char out[kBufCapacity];
  const size_t len = roster::encode(state, out, sizeof(out));

  TEST_ASSERT_TRUE(len > 0);
  TEST_ASSERT_TRUE(len <= (size_t)ROSTER_PAYLOAD_MAX);
  TEST_ASSERT_EQUAL_INT(0, (int)out[len]);
  TEST_ASSERT_TRUE(isValidUtf8(out));  // no lone lead/continuation byte
}

int main(int, char**) {
  UNITY_BEGIN();
  RUN_TEST(test_three_present_slots);
  RUN_TEST(test_escaping);
  RUN_TEST(test_six_long_names_and_min_sums_fit);
  RUN_TEST(test_absent_slots_and_empty_roster);
  RUN_TEST(test_too_small_capacity_leaves_buffer_untouched);
  RUN_TEST(test_truncation_never_splits_utf8);
  return UNITY_END();
}

void setup() {}
void loop() {}
