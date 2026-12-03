// test_protocol_logic.cpp - host tests for the pure protocol rules.
//
//   pio test -e native
//
// These cover the rules from ESP32-Protocol.md that are easy to get wrong and
// painful to debug on hardware: eventId uniqueness across reboots, slot ranges,
// and retransmission etiquette.

#include <unity.h>

#include "ProtocolLogic.h"

void setUp() {}
void tearDown() {}

// --- section 4.2 / 7.2: only slots 0..5 are addressable ---------------------
void test_slot_range() {
  TEST_ASSERT_TRUE(protocol::isValidSlot(0, 6));
  TEST_ASSERT_TRUE(protocol::isValidSlot(5, 6));
  TEST_ASSERT_FALSE(protocol::isValidSlot(-1, 6));
  TEST_ASSERT_FALSE(protocol::isValidSlot(6, 6));
  TEST_ASSERT_FALSE(protocol::isValidSlot(42, 6));
}

// --- section 7.1: never a constant eventId ---------------------------------
void test_event_ids_are_unique_and_nonzero() {
  protocol::EventIdAllocator allocator;
  allocator.seed(0);  // worst case seed

  uint32_t previous = allocator.allocate();
  TEST_ASSERT_NOT_EQUAL(0, previous);

  for (int i = 0; i < 1000; i++) {
    const uint32_t next = allocator.allocate();
    TEST_ASSERT_NOT_EQUAL(0, next);
    TEST_ASSERT_NOT_EQUAL(previous, next);
    TEST_ASSERT_EQUAL_UINT32(previous + 1, next);
    previous = next;
  }
}

void test_event_ids_survive_a_reboot() {
  // Two allocators seeded from different random values must not overlap in the
  // first few ids, or a bridge reboot would look like a retransmit to the host.
  protocol::EventIdAllocator first;
  protocol::EventIdAllocator second;
  first.seed(0x12345678u);
  second.seed(0x0ABCDEF0u);

  TEST_ASSERT_NOT_EQUAL(first.allocate(), second.allocate());
}

void test_event_ids_never_hand_out_zero() {
  protocol::EventIdAllocator allocator;
  // A seed of 0x7FFFFFFF puts the counter right at the wrap point.
  allocator.seed(0x7FFFFFFEu);

  for (int i = 0; i < 4; i++) {
    const uint32_t id = allocator.allocate();
    TEST_ASSERT_NOT_EQUAL(0, id);
  }
}

// --- section 7.1 / 9.6: retransmit the same eventId, then give up -----------
void test_press_retry_keeps_the_event_id() {
  protocol::PressRetry retry;
  retry.begin(7, 1000, 3, 150);

  TEST_ASSERT_EQUAL(7, retry.eventId());
  TEST_ASSERT_FALSE(retry.pollDue(1100, nullptr));  // too early

  uint32_t retried = 0;
  TEST_ASSERT_TRUE(retry.pollDue(1150, &retried));
  TEST_ASSERT_EQUAL_UINT32(7, retried);  // same id, not a new one

  TEST_ASSERT_TRUE(retry.pollDue(1300, &retried));
  TEST_ASSERT_EQUAL_UINT32(7, retried);

  // Third attempt was already sent: no fourth.
  TEST_ASSERT_FALSE(retry.pollDue(1450, &retried));
  TEST_ASSERT_TRUE(retry.abandoned());
}

void test_press_retry_ack_stops_retransmission() {
  protocol::PressRetry retry;
  retry.begin(9, 0, 3, 150);
  retry.complete(8);  // a different press: must not clear ours
  TEST_ASSERT_EQUAL(9, retry.eventId());

  uint32_t retried = 0;
  TEST_ASSERT_TRUE(retry.pollDue(150, &retried));

  retry.complete(9);
  TEST_ASSERT_EQUAL(0, retry.eventId());
  TEST_ASSERT_FALSE(retry.pollDue(300, &retried));
  TEST_ASSERT_FALSE(retry.abandoned());
}

void test_press_retry_restarts_on_a_new_press() {
  protocol::PressRetry retry;
  retry.begin(1, 0, 3, 150);
  retry.complete(1);
  retry.begin(2, 500, 3, 150);

  uint32_t retried = 0;
  TEST_ASSERT_FALSE(retry.pollDue(600, &retried));
  TEST_ASSERT_TRUE(retry.pollDue(650, &retried));
  TEST_ASSERT_EQUAL_UINT32(2, retried);
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_slot_range);
  RUN_TEST(test_event_ids_are_unique_and_nonzero);
  RUN_TEST(test_event_ids_survive_a_reboot);
  RUN_TEST(test_event_ids_never_hand_out_zero);
  RUN_TEST(test_press_retry_keeps_the_event_id);
  RUN_TEST(test_press_retry_ack_stops_retransmission);
  RUN_TEST(test_press_retry_restarts_on_a_new_press);
  return UNITY_END();
}

void setup() {}
void loop() {}
