#include <unity.h>

#include "httputil.h"

using httputil::basicAuthMatches;
using httputil::httpsLocation;

void setUp() {}
void tearDown() {}

void test_only_the_right_credentials_pass() {
  // "admin:correct-horse"
  const char *good = "Basic YWRtaW46Y29ycmVjdC1ob3JzZQ==";
  TEST_ASSERT_TRUE(basicAuthMatches(good, "admin", "correct-horse"));
  TEST_ASSERT_FALSE(basicAuthMatches(good, "admin", "correct-horse!"));
  TEST_ASSERT_FALSE(basicAuthMatches("Basic YWRtaW46Y29ycmVjdC1ob3JzZQ", "admin", "correct-horse"));
  TEST_ASSERT_FALSE(basicAuthMatches("Basic YWRtaW46Y29ycmVjdC1ob3JzZQ==x", "admin", "correct-horse"));
  TEST_ASSERT_FALSE(basicAuthMatches("", "admin", "correct-horse"));
}

void test_plain_http_goes_to_the_same_place_over_https() {
  TEST_ASSERT_EQUAL_STRING("https://fullfill.local/status", httpsLocation("fullfill.local", "10.0.0.2", "/status").c_str());
  TEST_ASSERT_EQUAL_STRING("https://192.168.4.1/", httpsLocation("192.168.4.1:80", "10.0.0.2", "/").c_str());
  TEST_ASSERT_EQUAL_STRING("https://my-board.lan/", httpsLocation("my-board.lan", "10.0.0.2", "*").c_str());
}

void test_an_odd_host_header_is_not_echoed() {
  TEST_ASSERT_EQUAL_STRING("https://10.0.0.2/", httpsLocation("", "10.0.0.2", "/").c_str());
  TEST_ASSERT_EQUAL_STRING("https://10.0.0.2/", httpsLocation("evil.example/@x", "10.0.0.2", "/").c_str());
  TEST_ASSERT_EQUAL_STRING("https://10.0.0.2/", httpsLocation("a@evil.example", "10.0.0.2", "/").c_str());
  TEST_ASSERT_EQUAL_STRING("https://fullfill.local/", httpsLocation("fullfill.local", "10.0.0.2", "@evil").c_str());
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_only_the_right_credentials_pass);
  RUN_TEST(test_plain_http_goes_to_the_same_place_over_https);
  RUN_TEST(test_an_odd_host_header_is_not_echoed);
  return UNITY_END();
}
