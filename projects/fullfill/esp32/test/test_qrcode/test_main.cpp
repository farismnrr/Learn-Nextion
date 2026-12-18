#include <unity.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "qrcode.h"
#include "vectors.h"

void setUp() {}
void tearDown() {}

static int nibble(char c) { return c <= '9' ? c - '0' : c - 'a' + 10; }

// Every module of `code` equals the reference's.
static void expect_same(const qr::Code &code, const Vector &want, const char *what) {
  char note[96];
  TEST_ASSERT_EQUAL_INT_MESSAGE(want.version, code.version(), what);
  const int n = code.size();
  for (int y = 0; y < n; y++) {
    for (int x = 0; x < n; x++) {
      const int at = y * n + x;
      const int byte = nibble(want.hex[(at >> 3) * 2]) * 16 + nibble(want.hex[(at >> 3) * 2 + 1]);
      if (code.dark(x, y) != static_cast<bool>((byte >> (at & 7)) & 1)) {
        snprintf(note, sizeof(note), "%s: version %d, module %d,%d differs", what, want.version, x, y);
        TEST_FAIL_MESSAGE(note);
      }
    }
  }
}

void test_every_version_matches_the_reference_encoder() {
  static qr::Code code;
  for (const Vector &v : AUTO) {
    TEST_ASSERT_TRUE(qr::encode(v.text, strlen(v.text), code, v.mask));
    expect_same(code, v, "auto vector, mask forced to the reference's");
  }
}

void test_every_mask_matches_the_reference_encoder() {
  static qr::Code code;
  int index = 0;
  for (const Vector &v : FORCED) {
    TEST_ASSERT_TRUE(qr::encode(v.text, strlen(v.text), code, v.mask));
    TEST_ASSERT_EQUAL_INT(v.mask, code.mask());
    expect_same(code, v, "forced mask");
    index++;
  }
  TEST_ASSERT_EQUAL_INT(24, index);
}

void test_the_mask_is_chosen_like_the_reference() {
  static qr::Code code;
  for (const Vector &v : AUTO) {
    TEST_ASSERT_TRUE(qr::encode(v.text, strlen(v.text), code));
    TEST_ASSERT_EQUAL_INT_MESSAGE(v.mask, code.mask(), v.text);
    expect_same(code, v, "auto mask");
  }
}

void test_what_does_not_fit_or_is_empty_is_refused() {
  static qr::Code code;
  char big[qr::MAX_TEXT + 2];
  memset(big, 'A', sizeof(big));
  TEST_ASSERT_TRUE(qr::encode(big, qr::MAX_TEXT, code));
  TEST_ASSERT_EQUAL_INT(73, code.size());
  TEST_ASSERT_FALSE(qr::encode(big, qr::MAX_TEXT + 1, code));
  TEST_ASSERT_EQUAL_INT(0, code.size());
  TEST_ASSERT_FALSE(qr::encode("", 0, code));
  TEST_ASSERT_FALSE(qr::encode(nullptr, 3, code));
  TEST_ASSERT_FALSE(qr::encode("A", 1, code, 8));
}

void test_the_smallest_version_is_used() {
  static qr::Code code;
  TEST_ASSERT_TRUE(qr::encode("A", 1, code));
  TEST_ASSERT_EQUAL_INT(1, code.version());
  TEST_ASSERT_EQUAL_INT(21, code.size());
  char text[40];
  memset(text, 'B', sizeof(text));
  TEST_ASSERT_TRUE(qr::encode(text, 18, code));  // one byte past version 1
  TEST_ASSERT_EQUAL_INT(2, code.version());
}

void test_outside_the_code_is_light() {
  static qr::Code code;
  TEST_ASSERT_TRUE(qr::encode("A", 1, code));
  TEST_ASSERT_FALSE(code.dark(-1, 0));
  TEST_ASSERT_FALSE(code.dark(0, -1));
  TEST_ASSERT_FALSE(code.dark(21, 0));
  TEST_ASSERT_FALSE(code.dark(0, 21));
  TEST_ASSERT_TRUE(code.dark(0, 0));  // a finder pattern corner
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_every_version_matches_the_reference_encoder);
  RUN_TEST(test_every_mask_matches_the_reference_encoder);
  RUN_TEST(test_the_mask_is_chosen_like_the_reference);
  RUN_TEST(test_what_does_not_fit_or_is_empty_is_refused);
  RUN_TEST(test_the_smallest_version_is_used);
  RUN_TEST(test_outside_the_code_is_light);
  return UNITY_END();
}
