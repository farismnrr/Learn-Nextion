#include <unity.h>

#include "FakeDisplay.h"
#include "logs.h"
#include "nextion.h"

// Built on first use, after main.cpp's own display, so fake::uart is this one's.
static Nextion &theNextion() {
  static Nextion instance;
  return instance;
}
#define nextion theNextion()
static FakeDisplay display;

void setUp() {
  display = FakeDisplay();
  display.attach();
  fake::uart->rx.clear();
  fake::uart->tx.clear();
  nextion.detect();
}
void tearDown() {}

void test_a_reply_that_is_cut_short_is_not_a_display() {
  display.comok = "comok 1,101,NX8048";  // no terminator yet
  TEST_ASSERT_FALSE(nextion.detect());
}

void test_a_cut_short_theme_answer_means_dark() {
  display.lightReply = std::string("q\x01", 2);
  nextion.detect();
  TEST_ASSERT_EQUAL_INT(2, nextion.art(2));
}

void test_noise_is_drained_before_asking_and_before_the_upload_ack() {
  display.comok = "comok 1,101,NX8048P050_011R,52\xff\xff\xffnoise-q";
  display.light = 1;
  TEST_ASSERT_TRUE(nextion.detect());
  TEST_ASSERT_EQUAL_INT(48, nextion.art(2));
  display.ack = std::string("\x00\x05", 2);
  TEST_ASSERT_TRUE(nextion.startUpload(10, 115200));
}

static std::string file(size_t size) {
  std::string data(size, ' ');
  for (size_t i = 0; i < size; i++) data[i] = static_cast<char>(i * 7 % 251);
  return data;
}

// Feeds the file in uneven pieces, as the network would.
static bool send(const std::string &data) {
  for (size_t at = 0, step = 1500; at < data.size(); at += step) {
    const size_t n = std::min(step, data.size() - at);
    if (!nextion.writeUpload(reinterpret_cast<const uint8_t *>(data.data()) + at, n)) return false;
  }
  return true;
}

void test_begin_ends_whatever_was_on_the_line() {
  fake::uart->tx.clear();
  nextion.begin(44, 43);
  TEST_ASSERT_EQUAL_STRING("\xff\xff\xff", fake::uart->tx.c_str());
}

void test_detect_finds_the_model_at_its_baud_rate() {
  display.baud = 115200;
  TEST_ASSERT_TRUE(nextion.detect());
  TEST_ASSERT_TRUE(nextion.connected());
  TEST_ASSERT_EQUAL_STRING("NX8048P050_011R", nextion.model().c_str());
  TEST_ASSERT_EQUAL_UINT32(115200, nextion.baud());
}

void test_a_short_identity_is_still_a_display() {
  display.comok = "comok 1\xff\xff\xff";
  TEST_ASSERT_TRUE(nextion.detect());
  TEST_ASSERT_EQUAL_STRING("unknown", nextion.model().c_str());
}

void test_no_display_leaves_the_port_at_9600() {
  display.present = false;
  TEST_ASSERT_FALSE(nextion.detect());
  TEST_ASSERT_FALSE(nextion.connected());
  TEST_ASSERT_EQUAL_UINT32(9600, fake::uart->baud);
}

void test_the_theme_shifts_picture_numbers() {
  display.light = 1;
  nextion.detect();
  TEST_ASSERT_EQUAL_INT(48, nextion.art(2));
  display.light = 0;
  nextion.detect();
  TEST_ASSERT_EQUAL_INT(2, nextion.art(2));
  display.light = -1;  // an HMI without the variable
  nextion.detect();
  TEST_ASSERT_EQUAL_INT(2, nextion.art(2));
}

void test_commands_end_with_three_ff() {
  fake::uart->tx.clear();
  nextion.cmd("page 1");
  nextion.text("t0", "Halo");
  nextion.num("p1.pic", 13);
  TEST_ASSERT_EQUAL_STRING("page 1\xff\xff\xfft0.txt=\"Halo\"\xff\xff\xffp1.pic=13\xff\xff\xff", fake::uart->tx.c_str());
}

void test_buttons_are_the_digit_before_a_line_feed() {
  TEST_ASSERT_EQUAL_INT(-1, nextion.pollButton());
  fake::uart->receive("0\n");
  TEST_ASSERT_EQUAL_INT(0, nextion.pollButton());
  fake::uart->receive("\x1a\xff\xff\xff" "1\n");  // a return code in front does not matter
  TEST_ASSERT_EQUAL_INT(1, nextion.pollButton());
  fake::uart->receive("x\n");
  TEST_ASSERT_EQUAL_INT(-1, nextion.pollButton());
  fake::uart->receive(std::string(70, 'z') + "\n");  // noise does not pile up
  TEST_ASSERT_EQUAL_INT(-1, nextion.pollButton());
}

void test_the_display_reports_a_theme_switch() {
  fake::uart->receive("L\n");
  TEST_ASSERT_EQUAL_INT(2, nextion.pollButton());
  TEST_ASSERT_EQUAL_INT(47, nextion.art(1));
  fake::uart->receive("D\n");
  TEST_ASSERT_EQUAL_INT(2, nextion.pollButton());
  TEST_ASSERT_EQUAL_INT(1, nextion.art(1));
}

void test_a_file_arrives_whole_and_the_display_is_found_again() {
  const std::string data = file(10000);
  TEST_ASSERT_TRUE(nextion.startUpload(data.size(), 512000));
  TEST_CONTAINS("whmi-wris 10000,512000,1", display.log);
  fake::uart->tx.clear();
  nextion.cmd("page 0");  // nothing but file bytes during an upload
  TEST_ASSERT_EQUAL_STRING("", fake::uart->tx.c_str());
  TEST_ASSERT_TRUE(send(data));
  TEST_ASSERT_TRUE(send("more than announced"));  // ignored
  TEST_ASSERT_TRUE(display.received == data);
  TEST_ASSERT_TRUE(nextion.finishUpload());
  TEST_ASSERT_TRUE(nextion.connected());
}

void test_the_display_may_ask_to_skip_ahead() {
  const std::string data = file(16384);
  display.chunkReplies = {std::string("\x08\x00\x30\x00\x00", 5)};  // it already has 12288 bytes
  TEST_ASSERT_TRUE(nextion.startUpload(data.size(), 115200));
  display.expected = 8192;  // the first chunk and the last one
  TEST_ASSERT_TRUE(send(data));
  TEST_ASSERT_TRUE(display.received == data.substr(0, 4096) + data.substr(12288));
  TEST_ASSERT_TRUE(nextion.finishUpload());
}

void test_a_skip_offset_behind_us_is_ignored() {
  const std::string data = file(8192);
  display.chunkReplies = {std::string("\x08\x00\x00\x00\x00", 5)};
  TEST_ASSERT_TRUE(nextion.startUpload(data.size(), 115200));
  TEST_ASSERT_TRUE(send(data));
  TEST_ASSERT_TRUE(display.received == data);
}

void test_stray_bytes_before_an_ack_are_ignored() {
  display.chunkReplies = {std::string("\x00\x05", 2)};
  TEST_ASSERT_TRUE(nextion.startUpload(100, 115200));
  TEST_ASSERT_TRUE(send(file(100)));
}

void test_a_skip_offset_cut_short_fails() {
  display.chunkReplies = {std::string("\x08\x01", 2)};
  TEST_ASSERT_TRUE(nextion.startUpload(8192, 115200));
  TEST_ASSERT_FALSE(send(file(8192)));
  TEST_ASSERT_EQUAL_STRING("incomplete skip offset from display", nextion.error().c_str());
}

void test_a_silent_display_fails_and_keeps_the_first_reason() {
  display.chunkReplies = {""};
  TEST_ASSERT_TRUE(nextion.startUpload(8192, 115200));
  TEST_ASSERT_FALSE(send(file(8192)));
  TEST_CONTAINS("display stopped answering at byte 4096", nextion.error().c_str());
  nextion.abortUpload();
  TEST_CONTAINS("display stopped answering", nextion.error().c_str());
  TEST_ASSERT_FALSE(nextion.connected());
  TEST_ASSERT_FALSE(send(file(10)));
  TEST_ASSERT_FALSE(nextion.finishUpload());
}

void test_an_aborted_upload_says_so() {
  TEST_ASSERT_TRUE(nextion.startUpload(100, 115200));
  nextion.abortUpload();
  TEST_CONTAINS("upload interrupted", nextion.error().c_str());
}

void test_a_file_that_ends_early_fails() {
  TEST_ASSERT_TRUE(nextion.startUpload(100, 115200));
  TEST_ASSERT_TRUE(send(file(40)));
  TEST_ASSERT_FALSE(nextion.finishUpload());
  TEST_CONTAINS("ended early", nextion.error().c_str());
}

void test_uploads_that_cannot_start() {
  TEST_ASSERT_FALSE(nextion.startUpload(0, 115200));
  TEST_ASSERT_EQUAL_STRING("empty file", nextion.error().c_str());

  display.ack = "";
  TEST_ASSERT_FALSE(nextion.startUpload(100, 115200));
  TEST_CONTAINS("no ACK", nextion.error().c_str());
  TEST_ASSERT_EQUAL_UINT32(9600, fake::uart->baud);

  display.present = false;
  TEST_ASSERT_FALSE(nextion.startUpload(100, 115200));
  TEST_CONTAINS("not responding", nextion.error().c_str());
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_begin_ends_whatever_was_on_the_line);
  RUN_TEST(test_detect_finds_the_model_at_its_baud_rate);
  RUN_TEST(test_a_short_identity_is_still_a_display);
  RUN_TEST(test_no_display_leaves_the_port_at_9600);
  RUN_TEST(test_the_theme_shifts_picture_numbers);
  RUN_TEST(test_commands_end_with_three_ff);
  RUN_TEST(test_buttons_are_the_digit_before_a_line_feed);
  RUN_TEST(test_the_display_reports_a_theme_switch);
  RUN_TEST(test_a_file_arrives_whole_and_the_display_is_found_again);
  RUN_TEST(test_the_display_may_ask_to_skip_ahead);
  RUN_TEST(test_a_skip_offset_behind_us_is_ignored);
  RUN_TEST(test_stray_bytes_before_an_ack_are_ignored);
  RUN_TEST(test_a_skip_offset_cut_short_fails);
  RUN_TEST(test_a_silent_display_fails_and_keeps_the_first_reason);
  RUN_TEST(test_an_aborted_upload_says_so);
  RUN_TEST(test_a_file_that_ends_early_fails);
  RUN_TEST(test_uploads_that_cannot_start);
  RUN_TEST(test_a_reply_that_is_cut_short_is_not_a_display);
  RUN_TEST(test_a_cut_short_theme_answer_means_dark);
  RUN_TEST(test_noise_is_drained_before_asking_and_before_the_upload_ack);
  return UNITY_END();
}
