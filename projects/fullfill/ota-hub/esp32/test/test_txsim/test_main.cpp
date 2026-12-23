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


// A payment server that does what the test says.
struct FakePayer : txsim::Payer {
  Phase phase_ = Phase::Connecting;
  Claim claim_ = Claim::None;
  int left = 300, price = 0, begun = 0, cancelled = 0, claims = 0;
  uint16_t serial = 0;
  const char *why = "Server menolak";
  void begin() override { begun++; }
  Phase phase() override { return phase_; }
  int secondsLeft() override { return left; }
  int amount() override { return price; }
  uint16_t qrSerial() override { return serial; }
  bool qr(qr::Code &out) override { return serial != 0 && qr::encode("PAY", 3, out); }
  std::string qrUrl() override { return "https://pay.example/qr/ff-1.png"; }
  void cancel() override { cancelled++; }
  void claim() override { claims++; }
  Claim claimState() override { return claim_; }
  int finished = 0, completed = 0;
  void finish(bool done) override { finished++; completed += done; }
  const char *failure() override { return why; }
};

// Starts a transaction with real payments and walks it to the moment the customer may pour.
static void payAndGetReady(Machine &m, FakePayer &payer) {
  m.attach(&payer);
  TEST_ASSERT_TRUE(say(m, "start"));
  payer.phase_ = txsim::Payer::Phase::Waiting;
  payer.serial = 1;
  run(m, 200);
  payer.phase_ = txsim::Payer::Phase::Paid;
  run(m, 200);
  TEST_ASSERT_EQUAL(State::Paid, m.state());
  run(m, 2000 + 3000 + 2500);  // Paid, Place, WeighInitial
  TEST_ASSERT_EQUAL(State::ReadyFill, m.state());
}

void test_a_real_payment_waits_for_the_customer_instead_of_paying_itself() {
  Machine m = make();
  FakePayer payer;
  m.attach(&payer);
  TEST_ASSERT_TRUE(say(m, "start"));
  TEST_ASSERT_EQUAL(1, payer.begun);
  contains(m.json(), "\"sim\":false");
  run(m, 20000);  // the simulation would have been paid after 6 s
  TEST_ASSERT_EQUAL(State::Payment, m.state());
}

void test_the_screen_says_it_is_preparing_until_the_qr_exists() {
  Machine m = make();
  FakePayer payer;
  m.attach(&payer);
  say(m, "start");
  txsim::Snapshot s = m.snapshot();
  TEST_ASSERT_EQUAL_STRING("Menyiapkan pembayaran", s.head);
  TEST_ASSERT_EQUAL_UINT16(0, s.qrSerial);
  payer.phase_ = txsim::Payer::Phase::Waiting;
  payer.serial = 7;
  payer.left = 123;
  payer.price = 2500;
  s = m.snapshot();
  TEST_ASSERT_EQUAL_STRING("Pindai QR untuk membayar", s.head);
  TEST_ASSERT_EQUAL_STRING("Rp 2.500", s.body);  // the server's price, not the built-in one
  TEST_ASSERT_EQUAL_UINT16(7, s.qrSerial);
  TEST_ASSERT_EQUAL(123, s.qrLeft);
  contains(m.json(), "\"qrid\":7,\"qrleft\":123");
  qr::Code code;
  TEST_ASSERT_TRUE(m.qr(code));
  TEST_ASSERT_EQUAL(21, code.size());
  TEST_ASSERT_EQUAL_STRING("https://pay.example/qr/ff-1.png", m.qrUrl().c_str());
}

void test_there_is_no_qr_to_draw_without_a_payer_or_before_one_exists() {
  qr::Code code;
  Machine plain = make();
  TEST_ASSERT_FALSE(plain.qr(code));
  TEST_ASSERT_EQUAL_STRING("", plain.qrUrl().c_str());
  Machine m = make();
  FakePayer payer;
  m.attach(&payer);
  TEST_ASSERT_FALSE(m.qr(code));
}

void test_paying_moves_on_and_pouring_needs_the_payment_to_be_used_up() {
  Machine m = make();
  FakePayer payer;
  payAndGetReady(m, payer);
  run(m, 10000);  // the touch step is over but the server has not answered
  TEST_ASSERT_EQUAL(State::ReadyFill, m.state());
  TEST_ASSERT_EQUAL(1, payer.claims);  // asked once, not on every tick
  payer.claim_ = txsim::Payer::Claim::Granted;
  run(m, 200);
  TEST_ASSERT_EQUAL(State::Dispensing, m.state());
  TEST_ASSERT_EQUAL(1, payer.claims);
}

void test_a_payment_the_server_refuses_to_use_never_pours() {
  Machine m = make();
  FakePayer payer;
  payAndGetReady(m, payer);
  payer.claim_ = txsim::Payer::Claim::Refused;
  run(m, 3200);
  TEST_ASSERT_EQUAL(State::DeviceError, m.state());
  contains(m.snapshot().body, "tidak dapat dipakai");
  TEST_ASSERT_EQUAL(1, payer.cancelled);
  TEST_ASSERT_EQUAL(2, levels.back());
}

void test_a_silent_server_at_the_claim_is_a_fault_not_a_hang() {
  Machine m = make();
  FakePayer payer;
  payAndGetReady(m, payer);
  run(m, 3000 + 15000 + 200);
  TEST_ASSERT_EQUAL(State::DeviceError, m.state());
  contains(m.snapshot().body, "tidak menjawab");
}

void test_an_expired_qr_ends_the_payment_and_a_failure_is_shown() {
  Machine m = make();
  FakePayer payer;
  m.attach(&payer);
  say(m, "start");
  payer.phase_ = txsim::Payer::Phase::Expired;
  run(m, 200);
  TEST_ASSERT_EQUAL(State::Expired, m.state());
  TEST_ASSERT_TRUE(say(m, "end"));
  run(m, 2600);  // Reset, then back to the start
  TEST_ASSERT_TRUE(say(m, "start"));
  payer.phase_ = txsim::Payer::Phase::Failed;
  run(m, 200);
  TEST_ASSERT_EQUAL(State::DeviceError, m.state());
  TEST_ASSERT_EQUAL_STRING("Server menolak", m.snapshot().body);
  TEST_ASSERT_EQUAL(1, payer.cancelled);
}

void test_a_server_that_never_connects_is_given_up_on() {
  Machine m = make();
  FakePayer payer;
  m.attach(&payer);
  say(m, "start");
  run(m, 24000);
  TEST_ASSERT_EQUAL(State::Payment, m.state());
  run(m, 2000);
  TEST_ASSERT_EQUAL(State::DeviceError, m.state());
  contains(m.snapshot().body, "tidak menjawab");
  TEST_ASSERT_TRUE(say(m, "end"));
  TEST_ASSERT_EQUAL(State::Reset, m.state());
  run(m, 2600);
  TEST_ASSERT_TRUE(say(m, "start"));  // the reason of the last time is gone
  TEST_ASSERT_EQUAL_STRING("Menyiapkan pembayaran", m.snapshot().head);
}

void test_cancelling_expiring_or_faulting_tells_the_server() {
  for (const char *name : {"cancel", "expire", "fault"}) {
    Machine m = make();
    FakePayer payer;
    m.attach(&payer);
    say(m, "start");
    payer.phase_ = txsim::Payer::Phase::Waiting;
    if (!strcmp(name, "fault")) {  // a fault is only possible once the payment is in
      payer.phase_ = txsim::Payer::Phase::Paid;
      run(m, 200);
    }
    TEST_ASSERT_TRUE(say(m, name));
    TEST_ASSERT_EQUAL_MESSAGE(1, payer.cancelled, name);
  }
}

void test_a_used_payment_is_reported_finished_when_the_fill_ends() {
  Machine m = make();
  FakePayer payer;
  payAndGetReady(m, payer);
  run(m, 10000);  // the touch step is over, the claim is asked once
  payer.claim_ = txsim::Payer::Claim::Granted;
  run(m, 200);
  TEST_ASSERT_EQUAL(State::Dispensing, m.state());
  TEST_ASSERT_EQUAL(0, payer.finished);  // not yet: the water is still running
  for (int i = 0; i < 400 && m.state() != State::Home; i++) run(m, 100);
  TEST_ASSERT_EQUAL(State::Home, m.state());
  TEST_ASSERT_EQUAL(1, payer.finished);
  TEST_ASSERT_EQUAL(1, payer.completed);  // it got as far as taking the tumbler
}

void test_a_fill_that_stopped_is_reported_interrupted() {
  Machine m = make();
  FakePayer payer;
  payAndGetReady(m, payer);
  run(m, 10000);
  payer.claim_ = txsim::Payer::Claim::Granted;
  run(m, 200);
  TEST_ASSERT_EQUAL(State::Dispensing, m.state());
  TEST_ASSERT_TRUE(say(m, "fault"));
  run(m, 3000);
  TEST_ASSERT_EQUAL(State::DeviceError, m.state());
  TEST_ASSERT_EQUAL(0, payer.finished);  // the fault screen is still up
  TEST_ASSERT_TRUE(say(m, "end"));
  run(m, 3000);
  TEST_ASSERT_EQUAL(1, payer.finished);
  TEST_ASSERT_EQUAL(0, payer.completed);
}

void test_nothing_is_reported_when_no_payment_was_used() {
  Machine m = make();
  FakePayer payer;
  m.attach(&payer);
  say(m, "start");
  payer.phase_ = txsim::Payer::Phase::Waiting;
  say(m, "cancel");
  run(m, 3000);
  TEST_ASSERT_EQUAL(0, payer.finished);
}

void test_a_waiting_qr_changes_nothing_by_itself() {
  Machine m = make();
  FakePayer payer;
  m.attach(&payer);
  say(m, "start");
  payer.phase_ = txsim::Payer::Phase::Idle;
  run(m, 5000);
  TEST_ASSERT_EQUAL(State::Payment, m.state());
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
  RUN_TEST(test_a_real_payment_waits_for_the_customer_instead_of_paying_itself);
  RUN_TEST(test_the_screen_says_it_is_preparing_until_the_qr_exists);
  RUN_TEST(test_there_is_no_qr_to_draw_without_a_payer_or_before_one_exists);
  RUN_TEST(test_paying_moves_on_and_pouring_needs_the_payment_to_be_used_up);
  RUN_TEST(test_a_payment_the_server_refuses_to_use_never_pours);
  RUN_TEST(test_a_silent_server_at_the_claim_is_a_fault_not_a_hang);
  RUN_TEST(test_an_expired_qr_ends_the_payment_and_a_failure_is_shown);
  RUN_TEST(test_a_server_that_never_connects_is_given_up_on);
  RUN_TEST(test_cancelling_expiring_or_faulting_tells_the_server);
  RUN_TEST(test_a_used_payment_is_reported_finished_when_the_fill_ends);
  RUN_TEST(test_a_fill_that_stopped_is_reported_interrupted);
  RUN_TEST(test_nothing_is_reported_when_no_payment_was_used);
  RUN_TEST(test_a_waiting_qr_changes_nothing_by_itself);
  return UNITY_END();
}
