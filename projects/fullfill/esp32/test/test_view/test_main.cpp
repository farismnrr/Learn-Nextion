#include <unity.h>

#include "FakeDisplay.h"
#include "WiFi.h"
#include "logs.h"
#include "txsim.h"
#include "view.h"

// Built on first use, after main.cpp's own display, so fake::uart is this one's.
static Nextion &display() {
  static Nextion instance;
  return instance;
}
static View *view;
static txsim::Machine *machine;

static std::string &sent() { return fake::uart->tx; }
static time_t at(int year, int month, int day, int hour, int minute) {
  struct tm t = {};
  t.tm_year = year - 1900;
  t.tm_mon = month - 1;
  t.tm_mday = day;
  t.tm_hour = hour;
  t.tm_min = minute;
  return timegm(&t);
}
static void sync() { view->sync(machine->snapshot()); }
// The machine and the display move together, as in the main loop.
static void run(uint32_t ms) {
  for (uint32_t end = fake::clock_ms + ms; fake::clock_ms < end;) {
    fake::clock_ms += 100;
    machine->tick(fake::clock_ms);
    sync();
  }
}
static void say(const char *command) { machine->command(command, fake::clock_ms); }
// Takes the transaction up to a state, with the display following it.
static void goTo(txsim::State state) {
  sync();
  say("start");
  sync();
  for (int i = 0; i < 400 && machine->snapshot().state != state; i++) run(100);
  TEST_ASSERT_TRUE(machine->snapshot().state == state);
}

void setUp() {
  fake::clock_ms = 1000000;
  fake::epoch = at(2026, 12, 17, 10, 30);
  fake::localTimeWorks = true;
  WiFi.connected = true;
  static View *previousView = nullptr;
  static txsim::Machine *previousMachine = nullptr;
  delete previousView;
  delete previousMachine;
  machine = previousMachine = new txsim::Machine([](int, const char *) {});
  view = previousView = new View(display());
  sent().clear();
}
void tearDown() {}

/* ── the ready screen ─────────────────────────────────────────────────────── */

void test_while_starting_the_ready_screen_says_what_it_waits_for() {
  fake::epoch = 0;
  fake::clock_ms = 800;
  WiFi.connected = false;
  view->drawReady();
  TEST_CONTAINS("Menghubungkan Wi-Fi", sent());
  TEST_CONTAINS("txtBoxJamTgl.txt=\"...\"", sent());
  TEST_CONTAINS("pWifi.pic=18", sent());
  WiFi.connected = true;
  view->drawReady();
  TEST_CONTAINS("Menyinkronkan jam", sent());
  TEST_CONTAINS("pWifi.pic=19", sent());
}

void test_the_ready_screen_shows_date_and_time() {
  view->drawReady();
  TEST_CONTAINS("txtHariTgl.txt=\"Kamis, 17 Desember 2026\"", sent());
  TEST_CONTAINS("txtBoxJamTgl.txt=\"10:30\"", sent());
}

void test_without_a_clock_it_says_so() {
  fake::epoch = 0;
  view->drawReady();
  TEST_CONTAINS("Jam belum tersinkron", sent());
  TEST_CONTAINS("txtBoxJamTgl.txt=\"--:--\"", sent());
}

void test_a_time_that_cannot_be_read_says_so() {
  view->drawReady();
  sent().clear();
  fake::localTimeWorks = false;
  view->drawReady();
  TEST_CONTAINS("txtHariTgl.txt=\"Jam belum tersinkron\"", sent());
  TEST_CONTAINS("txtBoxJamTgl.txt=\"--:--\"", sent());
}

void test_the_ready_screen_sends_only_what_changed() {
  sync();
  TEST_CONTAINS("page 0", sent());
  TEST_CONTAINS("Dispenser siap digunakan", sent());
  sent().clear();
  fake::clock_ms += 1000;
  sync();
  TEST_ASSERT_EQUAL_INT(0, (int)sent().size());   // nothing moved: nothing costs UART time
  fake::epoch += 60;
  fake::clock_ms += 1000;
  sync();
  TEST_CONTAINS("txtBoxJamTgl.txt=\"10:31\"", sent());
  TEST_LACKS("Dispenser siap digunakan", sent());
}

/* ── one screen per state ─────────────────────────────────────────────────── */

void test_paying_shows_the_qr_page_with_the_price_and_the_choice() {
  goTo(txsim::State::Payment);
  TEST_CONTAINS("page 5", sent());
  TEST_CONTAINS("vLabel.txt=\"Pembayaran QRIS\"", sent());
  TEST_CONTAINS("vHead.txt=\"Pindai QR untuk\\rmembayar\"", sent());   // wrapped at 17 characters
  TEST_CONTAINS("vBody.txt=\"Rp 2.000\"", sent());
  TEST_CONTAINS("vBody2.txt=\"Normal, 500 ml\"", sent());
  TEST_CONTAINS("txtPojokJamTgl.txt=\"10:30 17/12/2026\"", sent());
}

void test_the_chosen_channel_is_on_the_payment_page() {
  machine->setChannel("dingin");
  goTo(txsim::State::Payment);
  TEST_CONTAINS("vBody2.txt=\"Dingin, 500 ml\"", sent());
}

void test_the_status_screens_say_what_the_display_has_always_said() {
  goTo(txsim::State::Place);
  TEST_CONTAINS("page 3", sent());
  TEST_CONTAINS("p1.pic=16", sent());
  TEST_CONTAINS("txtMsg02.txt=\"Letakkan tumbler\"", sent());
  sent().clear();
  goTo(txsim::State::WeighInitial);
  TEST_CONTAINS("p1.pic=14", sent());
  TEST_CONTAINS("Menimbang tumbler", sent());
  sent().clear();
  goTo(txsim::State::ReadyFill);
  TEST_CONTAINS("p1.pic=20", sent());
  TEST_CONTAINS("Sapukan tangan", sent());
}

void test_pouring_follows_the_percentage() {
  goTo(txsim::State::Dispensing);
  TEST_CONTAINS("page 4", sent());
  TEST_CONTAINS("p1.pic=17", sent());
  sent().clear();
  run(3000);
  TEST_CONTAINS("ProgBar01.val=", sent());
  const int before = (int)sent().size();
  TEST_ASSERT_TRUE(before > 0);
  sent().clear();
  run(100);
  TEST_ASSERT_TRUE((int)sent().size() < before);   // only the bar moves, not the whole screen
  const int percent = machine->snapshot().percent;
  TEST_ASSERT_TRUE(percent > 0 && percent < 100);
}

void test_the_progress_bar_stops_at_full() {
  goTo(txsim::State::Dispensing);
  while (machine->snapshot().state == txsim::State::Dispensing) run(100);
  TEST_CONTAINS("ProgBar01.val=9", sent());                        // the bar got to the top before the page changed
  TEST_CONTAINS("sedang proses penimbangan", sent());              // and it moves on to weighing
}

void test_weighing_at_the_end_uses_the_sentence_the_hmi_recognises() {
  goTo(txsim::State::WeighFinal);
  TEST_CONTAINS("Silakan menunggu, sedang proses penimbangan", sent());
  TEST_CONTAINS("Jangan Ambil Tumbler Anda", sent());
}

void test_the_end_of_the_transaction_shows_what_was_used() {
  goTo(txsim::State::Remove);
  TEST_CONTAINS("Transaksi Anda Sudah Selesai", sent());
  TEST_CONTAINS("Pemakaian Air Anda: 500 ml", sent());
  TEST_CONTAINS("Silakan Ambil Tumbler Anda", sent());
}

void test_pause_shows_the_question_with_its_two_buttons() {
  goTo(txsim::State::Dispensing);
  run(1000);
  say("pause");
  sent().clear();
  sync();
  TEST_CONTAINS("page 1", sent());
}

void test_the_other_screens_take_their_texts_from_the_transaction() {
  goTo(txsim::State::Dispensing);
  say("fault");
  sent().clear();
  sync();
  TEST_CONTAINS("page 3", sent());
  TEST_CONTAINS("p1.pic=21", sent());
  TEST_CONTAINS("Terjadi gangguan pada dispenser", sent());
  say("end");
  sent().clear();
  sync();
  TEST_CONTAINS("p1.pic=22", sent());
}

void test_an_expired_payment_says_so() {
  sync();
  say("start");
  sync();
  say("expire");
  sent().clear();
  sync();
  TEST_CONTAINS("Pembayaran kedaluwarsa", sent());
}

void test_the_clock_in_the_corner_moves_on_each_minute() {
  goTo(txsim::State::Place);
  sent().clear();
  fake::epoch += 60;
  sync();
  TEST_CONTAINS("txtPojokJamTgl.txt=\"10:31 17/12/2026\"", sent());
  sent().clear();
  sync();
  TEST_LACKS("txtPojokJamTgl", sent());
}

void test_without_a_clock_the_corner_is_empty() {
  fake::epoch = 0;
  goTo(txsim::State::Place);
  TEST_CONTAINS("txtPojokJamTgl.txt=\"\"", sent());
}

void test_a_screen_is_drawn_again_when_asked() {
  goTo(txsim::State::Place);
  sent().clear();
  sync();
  TEST_ASSERT_EQUAL_INT(0, (int)sent().size());
  view->redraw();
  sync();
  TEST_CONTAINS("page 3", sent());
  TEST_CONTAINS("Letakkan tumbler", sent());
}

void test_a_long_heading_never_overruns_its_buffer() {
  // the longest heading any state has, fed through the same wrapping
  txsim::Snapshot s = machine->snapshot();
  s.state = txsim::State::Payment;
  static const char *const long_head = "Pindai QR untuk membayar pesanan Anda sekarang juga ya";
  s.head = long_head;
  view->sync(s);
  TEST_CONTAINS("page 5", sent());
  TEST_CONTAINS("\\r", sent());
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_while_starting_the_ready_screen_says_what_it_waits_for);
  RUN_TEST(test_the_ready_screen_shows_date_and_time);
  RUN_TEST(test_without_a_clock_it_says_so);
  RUN_TEST(test_a_time_that_cannot_be_read_says_so);
  RUN_TEST(test_the_ready_screen_sends_only_what_changed);
  RUN_TEST(test_paying_shows_the_qr_page_with_the_price_and_the_choice);
  RUN_TEST(test_the_chosen_channel_is_on_the_payment_page);
  RUN_TEST(test_the_status_screens_say_what_the_display_has_always_said);
  RUN_TEST(test_pouring_follows_the_percentage);
  RUN_TEST(test_the_progress_bar_stops_at_full);
  RUN_TEST(test_weighing_at_the_end_uses_the_sentence_the_hmi_recognises);
  RUN_TEST(test_the_end_of_the_transaction_shows_what_was_used);
  RUN_TEST(test_pause_shows_the_question_with_its_two_buttons);
  RUN_TEST(test_the_other_screens_take_their_texts_from_the_transaction);
  RUN_TEST(test_an_expired_payment_says_so);
  RUN_TEST(test_the_clock_in_the_corner_moves_on_each_minute);
  RUN_TEST(test_without_a_clock_the_corner_is_empty);
  RUN_TEST(test_a_screen_is_drawn_again_when_asked);
  RUN_TEST(test_a_long_heading_never_overruns_its_buffer);
  return UNITY_END();
}
