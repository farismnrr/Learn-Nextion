#include <stdio.h>
#include <string.h>
#include <unity.h>

#include "devlog.h"

using devlog::Entry;
using devlog::Level;
using devlog::Ring;

void setUp() {}
void tearDown() {}

static void add(Ring &ring, const char *message) { ring.add(1000, Level::Info, "TEST", message); }

void test_empty_ring_has_nothing() {
  Ring ring;
  Entry e;
  TEST_ASSERT_FALSE(ring.next(0, e));
  TEST_ASSERT_EQUAL_UINT32(1, ring.first());
  TEST_ASSERT_EQUAL_UINT32(1, ring.end());
}

void test_lines_are_numbered_and_read_from_a_cursor() {
  Ring ring;
  add(ring, "one");
  ring.add(2000, Level::Error, "UART", "two");
  Entry e;
  TEST_ASSERT_TRUE(ring.next(0, e));
  TEST_ASSERT_EQUAL_UINT32(1, e.seq);
  TEST_ASSERT_EQUAL_STRING("one", e.message);
  TEST_ASSERT_TRUE(ring.next(2, e));
  TEST_ASSERT_EQUAL_UINT32(2000, e.ms);
  TEST_ASSERT_EQUAL_STRING("ERROR", devlog::levelName(e.level));
  TEST_ASSERT_EQUAL_STRING("UART", e.source);
  TEST_ASSERT_FALSE(ring.next(ring.end(), e));
}

void test_the_oldest_lines_are_overwritten() {
  Ring ring;
  char text[16];
  for (int i = 1; i <= static_cast<int>(Ring::CAPACITY) + 5; i++) {
    snprintf(text, sizeof(text), "line %d", i);
    add(ring, text);
  }
  TEST_ASSERT_EQUAL_UINT32(6, ring.first());
  Entry e;
  TEST_ASSERT_TRUE(ring.next(1, e));  // a reader that fell behind gets the oldest kept line
  TEST_ASSERT_EQUAL_UINT32(6, e.seq);
  TEST_ASSERT_EQUAL_STRING("line 6", e.message);
}

void test_long_text_is_cut_between_characters() {
  Ring ring;
  std::string text(94, 'a');
  text += "\xC2\xB7tail";  // the two-byte "·" straddles the limit
  add(ring, text.c_str());
  ring.add(0, Level::Warn, "A-VERY-LONG-SOURCE", "x");
  Entry e;
  ring.next(1, e);
  TEST_ASSERT_EQUAL_UINT32(94, strlen(e.message));
  ring.next(2, e);
  TEST_ASSERT_EQUAL_STRING("A-VERY-", e.source);
}

void test_text_that_is_not_utf8_is_still_bounded() {
  Ring ring;
  add(ring, std::string(200, '\x80').c_str());  // continuation bytes only: nowhere to cut
  Entry e;
  ring.next(1, e);
  TEST_ASSERT_EQUAL_UINT32(0, strlen(e.message));
  TEST_ASSERT_EQUAL_STRING("INFO", devlog::levelName(e.level));
}

void test_json_strings_are_escaped() {
  TEST_ASSERT_EQUAL_STRING("\"a\\\"b\\\\c\"", devlog::jsonString("a\"b\\c").c_str());
  TEST_ASSERT_EQUAL_STRING("\"ab\"", devlog::jsonString("a\n\x01" "b").c_str());
  TEST_ASSERT_EQUAL_STRING("\"\xC2\xB7\"", devlog::jsonString("\xC2\xB7").c_str());
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_empty_ring_has_nothing);
  RUN_TEST(test_lines_are_numbered_and_read_from_a_cursor);
  RUN_TEST(test_the_oldest_lines_are_overwritten);
  RUN_TEST(test_long_text_is_cut_between_characters);
  RUN_TEST(test_text_that_is_not_utf8_is_still_bounded);
  RUN_TEST(test_json_strings_are_escaped);
  return UNITY_END();
}
