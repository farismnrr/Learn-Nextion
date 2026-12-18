#include <string.h>
#include <unity.h>

#include <string>
#include <vector>

#include "txsim.h"

using txsim::Machine;
using txsim::State;

static std::vector<std::string> notes;
static std::vector<int> levels;
static uint32_t clockMs;

static void remember(int level, const char *message) {
  levels.push_back(level);
  notes.push_back(message);
}
static Machine make() { return Machine(remember); }

void setUp() {
  notes.clear();
  levels.clear();
  clockMs = 1000;
}
void tearDown() {}

// Runs the clock forward in 100 ms steps, as the main loop would.
static void run(Machine &m, uint32_t ms) {
  for (uint32_t end = clockMs + ms; clockMs < end;) {
    clockMs += 100;
    m.tick(clockMs);
  }
}
static bool say(Machine &m, const char *name) { return m.command(name, clockMs); }
static void contains(const std::string &text, const char *part) {
  TEST_ASSERT_TRUE_MESSAGE(text.find(part) != std::string::npos, (std::string(part) + " in " + text).c_str());
}

void test_it_starts_idle_with_the_default_choice() {
  Machine m = make();
  TEST_ASSERT_EQUAL(State::Home, m.state());
  const std::string j = m.json();
  contains(j, "\"sim\":true");
  contains(j, "\"key\":\"home\"");
  contains(j, "\"channel\":\"normal\"");
  contains(j, "\"target\":500");
  contains(j, "\"price\":2000");
  contains(j, "\"step\":0");
  contains(j, "\"ir\":false");
  contains(j, "\"payment\":\"—\"");
  contains(j, "\"command\":\"start\"");
}

void test_a_whole_transaction_walks_all_thirteen_scenes_it_can() {
  Machine m = make();
  m.tick(clockMs);
  TEST_ASSERT_TRUE(say(m, "start"));
  contains(m.json(), "\"payment\":\"Menunggu\"");
  contains(m.json(), "\"step\":1");
  run(m, 6000);
  TEST_ASSERT_EQUAL(State::Paid, m.state());
  contains(m.json(), "\"payment\":\"Settlement\"");
  run(m, 2000);
  TEST_ASSERT_EQUAL(State::Place, m.state());
  contains(m.json(), "\"step\":2");
  contains(m.json(), "\"ir\":false");
  run(m, 3000);
  TEST_ASSERT_EQUAL(State::WeighInitial, m.state());
  contains(m.json(), "\"ir\":true");
  contains(m.json(), "\"gross\":350");
  run(m, 2500);
  TEST_ASSERT_EQUAL(State::ReadyFill, m.state());
  contains(m.json(), "\"step\":4");
  run(m, 3000);
  TEST_ASSERT_EQUAL(State::Dispensing, m.state());
  run(m, 18000);
  TEST_ASSERT_EQUAL(State::WeighFinal, m.state());
  contains(m.json(), "\"water\":500");
  contains(m.json(), "\"gross\":850");
  contains(m.json(), "\"valve\":\"STOP\"");
  TEST_ASSERT_FALSE(say(m, "end"));  // nothing to press while weighing
  run(m, 2500);
  TEST_ASSERT_EQUAL(State::Remove, m.state());
  contains(m.json(), "\"command\":\"end\"");
  TEST_ASSERT_TRUE(say(m, "end"));
  TEST_ASSERT_EQUAL(State::Reset, m.state());
  contains(m.json(), "\"gross\":0");
  contains(m.json(), "\"water\":0");
  contains(m.json(), "\"step\":8");
  run(m, 2500);
  TEST_ASSERT_EQUAL(State::Home, m.state());
  TEST_ASSERT_EQUAL_STRING("Otorisasi transaksi · Pindai QR untuk membayar", notes[0].c_str());
}

void test_nobody_taking_the_tumbler_ends_the_transaction_by_itself() {
  Machine m = make();
  say(m, "start");
  run(m, 6000 + 2000 + 3000 + 2500 + 3000 + 18000 + 2500);
  TEST_ASSERT_EQUAL(State::Remove, m.state());
  run(m, 8000);
  TEST_ASSERT_EQUAL(State::Reset, m.state());
}

void test_the_pump_slows_down_as_the_tumbler_fills() {
  Machine m = make();
  say(m, "start");
  run(m, 6000 + 2000 + 3000 + 2500 + 3000);
  TEST_ASSERT_EQUAL(State::Dispensing, m.state());
  contains(m.json(), "\"pwm\":255");
  contains(m.json(), "\"valve\":\"NORMAL\"");
  run(m, 9000);  // some 360 ml, past 70%
  contains(m.json(), "\"pwm\":227");
  contains(m.json(), "\"valve\":\"MEDIUM\"");
  run(m, 4000);  // past 90%
  contains(m.json(), "\"pwm\":180");
  contains(m.json(), "\"valve\":\"SLOW\"");
}

void test_a_pause_stops_the_pump_and_can_resume_or_finish() {
  Machine m = make();
  say(m, "start");
  run(m, 6000 + 2000 + 3000 + 2500 + 3000 + 3000);
  TEST_ASSERT_TRUE(say(m, "pause"));
  const std::string held = m.json();
  contains(held, "\"key\":\"pause\"");
  contains(held, "\"pwm\":0");
  contains(held, "\"alt\":\"Tidak\"");
  run(m, 5000);
  TEST_ASSERT_EQUAL_STRING(held.c_str(), m.json().c_str());  // nothing flows while paused
  TEST_ASSERT_TRUE(say(m, "resume"));
  TEST_ASSERT_EQUAL(State::Dispensing, m.state());
  run(m, 500);
  TEST_ASSERT_TRUE(say(m, "pause"));
  TEST_ASSERT_TRUE(say(m, "end"));  // finish with what was poured
  TEST_ASSERT_EQUAL(State::WeighFinal, m.state());
  contains(m.json(), "\"ir\":true");
}

void test_cancelling_goes_back_to_the_start() {
  Machine m = make();
  say(m, "start");
  TEST_ASSERT_TRUE(say(m, "cancel"));
  TEST_ASSERT_EQUAL(State::Reset, m.state());
  TEST_ASSERT_EQUAL_STRING("Transaksi dibatalkan", notes[1].c_str());
  TEST_ASSERT_EQUAL(1, levels[1]);
  run(m, 2500);
  TEST_ASSERT_EQUAL(State::Home, m.state());
}

void test_an_unpaid_transaction_expires() {
  Machine m = make();
  TEST_ASSERT_FALSE(say(m, "expire"));
  say(m, "start");
  TEST_ASSERT_TRUE(say(m, "expire"));
  TEST_ASSERT_EQUAL(State::Expired, m.state());
  contains(m.json(), "\"payment\":\"Kedaluwarsa\"");
  contains(m.json(), "\"step\":1");
  TEST_ASSERT_EQUAL_STRING("Otorisasi transaksi · Pembayaran kedaluwarsa", notes.back().c_str());
  TEST_ASSERT_EQUAL(1, levels.back());
  run(m, 20000);
  TEST_ASSERT_EQUAL(State::Expired, m.state());  // waits to be restarted
  TEST_ASSERT_TRUE(say(m, "end"));
  TEST_ASSERT_EQUAL(State::Reset, m.state());
}

void test_a_fault_keeps_the_readings_and_stops_the_pump() {
  Machine m = make();
  TEST_ASSERT_FALSE(say(m, "fault"));  // nothing is running yet
  say(m, "start");
  TEST_ASSERT_FALSE(say(m, "fault"));  // not paid yet
  run(m, 6000 + 2000 + 3000 + 2500 + 3000 + 4000);
  TEST_ASSERT_TRUE(say(m, "fault"));
  const std::string j = m.json();
  contains(j, "\"key\":\"device_error\"");
  contains(j, "\"step\":5");
  contains(j, "\"pwm\":0");
  contains(j, "\"ir\":true");
  contains(j, "\"payment\":\"Settlement\"");
  TEST_ASSERT_EQUAL(2, levels.back());
  TEST_ASSERT_FALSE(say(m, "fault"));
  TEST_ASSERT_FALSE(say(m, "pause"));
  run(m, 20000);
  TEST_ASSERT_EQUAL(State::DeviceError, m.state());
  TEST_ASSERT_TRUE(say(m, "end"));
  TEST_ASSERT_EQUAL(State::Reset, m.state());
}

void test_a_fault_is_also_possible_while_paused() {
  Machine m = make();
  say(m, "start");
  run(m, 6000 + 2000 + 3000 + 2500 + 3000 + 1000);
  say(m, "pause");
  TEST_ASSERT_TRUE(say(m, "fault"));
}

void test_commands_that_do_not_fit_the_state_are_refused() {
  Machine m = make();
  const char *none[] = {"cancel", "pause", "resume", "end", "expire", "fault", "dance"};
  for (const char *name : none) TEST_ASSERT_FALSE_MESSAGE(say(m, name), name);
  say(m, "start");
  TEST_ASSERT_FALSE(say(m, "start"));
  TEST_ASSERT_FALSE(say(m, "pause"));
  TEST_ASSERT_FALSE(say(m, "resume"));
  TEST_ASSERT_FALSE(say(m, "end"));
  TEST_ASSERT_EQUAL(State::Payment, m.state());
}

void test_the_channel_can_change_only_while_idle() {
  Machine m = make();
  TEST_ASSERT_TRUE(m.setChannel("dingin"));
  contains(m.json(), "\"channel\":\"dingin\"");
  TEST_ASSERT_EQUAL_STRING("Channel: dingin", notes.back().c_str());
  TEST_ASSERT_FALSE(m.setChannel("suam"));
  say(m, "start");
  TEST_ASSERT_FALSE(m.setChannel("panas"));
  contains(m.json(), "\"channel\":\"dingin\"");
}

void test_the_screens_carry_the_texts_the_display_shows() {
  Machine m = make();
  m.setChannel("dingin");
  say(m, "start");
  txsim::Snapshot pay = m.snapshot();
  TEST_ASSERT_EQUAL_STRING("qr", pay.art);
  TEST_ASSERT_EQUAL_STRING("Pembayaran QRIS", pay.label);
  TEST_ASSERT_EQUAL_STRING("Rp 2.000", pay.body);
  TEST_ASSERT_EQUAL_STRING("Dingin, 500 ml", pay.body2);   // plain ASCII: the display's font is Latin-1
  run(m, 6000 + 2000 + 3000 + 2500 + 3000 + 18000 + 2500);
  txsim::Snapshot done = m.snapshot();
  TEST_ASSERT_EQUAL_STRING("Transaksi selesai", done.label);
  TEST_ASSERT_EQUAL_STRING("Pemakaian air Anda", done.detail);
  TEST_ASSERT_EQUAL_STRING("500 ml", done.value);
  TEST_ASSERT_EQUAL(100, done.percent);
}

void test_the_json_always_fits_and_is_closed() {
  Machine m = make();
  m.setChannel("panas");
  char small[40];
  const size_t cut = m.json(small, sizeof(small));  // too small: cut, never overrun
  TEST_ASSERT_EQUAL(sizeof(small) - 1, cut);
  say(m, "start");
  for (int i = 0; i < 13; i++) {
    const std::string j = m.json();
    TEST_ASSERT_TRUE(j.size() < txsim::JSON_MAX - 1);
    TEST_ASSERT_EQUAL('}', j.back());
    run(m, 30000);
    if (m.state() == State::Dispensing) say(m, "pause");
    if (m.state() == State::Remove) say(m, "fault");
    if (m.state() == State::Home) say(m, "start");
  }
}

void test_a_stalled_loop_does_not_pour_everything_at_once() {
  Machine m = make();
  m.tick(clockMs);
  say(m, "start");
  run(m, 6000 + 2000 + 3000 + 2500 + 3000);
  m.tick(clockMs + 600000);  // ten minutes without a tick
  TEST_ASSERT_EQUAL(State::Dispensing, m.state());
}

void test_it_works_without_a_log() {
  Machine m(nullptr);
  TEST_ASSERT_TRUE(m.setChannel("panas"));
  TEST_ASSERT_TRUE(m.command("start", 0));
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_it_starts_idle_with_the_default_choice);
  RUN_TEST(test_a_whole_transaction_walks_all_thirteen_scenes_it_can);
  RUN_TEST(test_nobody_taking_the_tumbler_ends_the_transaction_by_itself);
  RUN_TEST(test_the_pump_slows_down_as_the_tumbler_fills);
  RUN_TEST(test_a_pause_stops_the_pump_and_can_resume_or_finish);
  RUN_TEST(test_cancelling_goes_back_to_the_start);
  RUN_TEST(test_an_unpaid_transaction_expires);
  RUN_TEST(test_a_fault_keeps_the_readings_and_stops_the_pump);
  RUN_TEST(test_a_fault_is_also_possible_while_paused);
  RUN_TEST(test_commands_that_do_not_fit_the_state_are_refused);
  RUN_TEST(test_the_channel_can_change_only_while_idle);
  RUN_TEST(test_the_screens_carry_the_texts_the_display_shows);
  RUN_TEST(test_the_json_always_fits_and_is_closed);
  RUN_TEST(test_a_stalled_loop_does_not_pour_everything_at_once);
  RUN_TEST(test_it_works_without_a_log);
  return UNITY_END();
}
