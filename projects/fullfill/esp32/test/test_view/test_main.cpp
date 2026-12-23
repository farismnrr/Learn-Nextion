#include <unity.h>

#include <algorithm>
#include <vector>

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
static void sync() { view->sync(machine->snapshot(), machine); }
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
  TEST_CONTAINS("vis pQR,0", sent());
  TEST_CONTAINS("vLabel.txt=\"Pembayaran QRIS\"", sent());
  TEST_CONTAINS("vHead.txt=\"Pindai QR untuk\\rmembayar\"", sent());   // wrapped at 17 characters
  TEST_CONTAINS("vBody.txt=\"Rp 2.000\"", sent());
  TEST_CONTAINS("vBody2.txt=\"Normal, 500 ml\"", sent());
  TEST_CONTAINS("txtClock.txt=\"10:30\"", sent());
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


// ── the real QR on the payment page ──────────────────────────────────────────

struct QrPayer : txsim::Payer {
  Phase phase_ = Phase::Waiting;
  uint16_t serial = 0;
  std::string text = "https://example.test/pay/ff-1";
  void begin() override {}
  Phase phase() override { return phase_; }
  int secondsLeft() override { return 200; }
  int amount() override { return 2000; }
  uint16_t qrSerial() override { return serial; }
  bool qr(qr::Code &out) override { return serial && qr::encode(text.c_str(), text.size(), out); }
  std::string qrUrl() override { return "https://pay.example/qr/ff-1.png"; }
  void cancel() override {}
  void claim() override {}
  Claim claimState() override { return Claim::None; }
  void finish(bool) override {}
  const char *failure() override { return ""; }
};

// The commands the display got, one per element.
static std::vector<std::string> commands() {
  std::vector<std::string> out;
  std::string line;
  const std::string &raw = sent();
  for (size_t i = 0; i < raw.size(); i++) {
    if (raw.compare(i, 3, "\xff\xff\xff") == 0) {
      out.push_back(line);
      line.clear();
      i += 2;
    } else {
      line += raw[i];
    }
  }
  return out;
}

// Draws what the display was told to fill (after the baud switch) on a bitmap of the art box.
struct Drawing {
  int tile = 0, fills = 0, colors = 0;
  int ink = -1;
  std::vector<std::vector<int>> dots = std::vector<std::vector<int>>(480, std::vector<int>(800, -1));
};
static Drawing paint(bool bulk = false) {
  Drawing d;
  for (const std::string &c : commands()) {
    if (c == "baud=115200") bulk = true;
    if (c == "baud=9600") bulk = false;
    int x, y, w, h, color;
    if (!bulk || sscanf(c.c_str(), "fill %d,%d,%d,%d,%d", &x, &y, &w, &h, &color) != 5) continue;
    if (color == 65535 && !d.fills) d.tile = w;
    else d.ink = color;
    d.fills++;
    for (int j = y; j < y + h; j++)
      for (int i = x; i < x + w; i++) d.dots[j][i] = color;
  }
  return d;
}

static FakeDisplay *fakeDisplay() {
  static FakeDisplay *display = nullptr;
  if (!display) {
    display = new FakeDisplay();
    display->attach();
  }
  return display;
}

static void startRealPayment(QrPayer &payer) {
  fakeDisplay();
  TEST_ASSERT_TRUE(display().detect());
  machine->attach(&payer);
  say("start");
  sync();
}

void test_a_real_payment_shows_a_blank_tile_until_the_code_exists() {
  QrPayer payer;
  startRealPayment(payer);
  TEST_CONTAINS("page 5", sent());
  TEST_CONTAINS("Menyiapkan", sent());  // wrapped at the heading width
  TEST_CONTAINS("fill 4", sent());  // the blank tile
  const auto hide = sent().find("vis pQR,0");
  TEST_ASSERT_TRUE(sent().find("page 5") < hide);
  TEST_ASSERT_TRUE(hide < sent().find("fill 4"));
  TEST_ASSERT_TRUE(sent().find("baud=115200") == std::string::npos);
}

void test_the_real_code_is_drawn_module_for_module_once() {
  QrPayer payer;
  startRealPayment(payer);
  payer.serial = 1;
  sent().clear();
  sync();
  TEST_CONTAINS("baud=115200", sent());
  TEST_CONTAINS("Pindai QR", sent());
  TEST_CONTAINS("Rp 2.000", sent());
  TEST_ASSERT_EQUAL_UINT32(115200, fake::uart->baud);

  qr::Code code;
  TEST_ASSERT_TRUE(qr::encode(payer.text.c_str(), payer.text.size(), code));
  const Drawing d = paint();
  const int n = code.size();
  const int px = std::max(3, 260 / (n + 6));
  const int x0 = 476 + (284 - n * px) / 2, y0 = 84 + (304 - n * px) / 2;
  TEST_ASSERT_TRUE(d.tile >= 240);
  TEST_ASSERT_EQUAL_INT(0x0841, d.ink);
  for (int y = 0; y < n; y++)
    for (int x = 0; x < n; x++) {
      const int dot = d.dots[y0 + y * px + px / 2][x0 + x * px + px / 2];
      TEST_ASSERT_EQUAL_INT(code.dark(x, y) ? 0x0841 : 65535, dot);
    }
  // and the quiet zone around it is white
  TEST_ASSERT_EQUAL_INT(65535, d.dots[y0 - px][x0 - px]);
  TEST_ASSERT_EQUAL_INT(65535, d.dots[y0 + n * px + px][x0 + n * px + px]);
  TEST_ASSERT_TRUE(d.fills < n * n / 3);  // merged rectangles, not one command per module

  sent().clear();
  sync();
  sync();
  TEST_ASSERT_EQUAL_INT(0, (int)sent().size());  // the same order is not drawn again
}

void test_pending_payment_restores_erased_pixels_across_clock_changes_until_paid() {
  QrPayer payer;
  startRealPayment(payer);
  TEST_CONTAINS("tmTheme.en=0", sent());
  TEST_CONTAINS("tmClock.en=0", sent());
  payer.serial = 1;
  sync();
  const Drawing original = paint();
  sent().clear();
  fake::epoch += 60;
  run(10000);
  TEST_CONTAINS("txtClock.txt=\"10:31\"", sent());
  TEST_LACKS("txtPojokJamTgl", sent());
  TEST_LACKS("page ", sent());
  TEST_LACKS("baud=", sent());
  TEST_ASSERT_TRUE(machine->snapshot().state == txsim::State::Payment);
  // Start with a completely erased display. The repair runs alone must reproduce every pixel.
  TEST_ASSERT_TRUE(original.dots == paint(true).dots);
  sent().clear();
  payer.phase_ = txsim::Payer::Phase::Paid;
  run(300);
  TEST_CONTAINS("baud=9600", sent());
  TEST_CONTAINS("Pembayaran berhasil", sent());
  TEST_LACKS("fill ", sent());
  TEST_ASSERT_EQUAL_UINT32(9600, fake::uart->baud);
}

void test_a_new_order_is_drawn_and_a_theme_change_draws_it_again() {
  QrPayer payer;
  startRealPayment(payer);
  payer.serial = 1;
  sync();
  payer.serial = 2;
  payer.text = "a second order";
  sent().clear();
  sync();
  TEST_CONTAINS("fill ", sent());
  TEST_ASSERT_EQUAL_UINT32(115200, fake::uart->baud);
  view->redraw();  // the display came back, or the theme changed
  sent().clear();
  sync();
  TEST_CONTAINS("page 5", sent());
  sent().clear();
  sync();  // the page is blank again: the code comes back
  TEST_CONTAINS("baud=115200", sent());
}

void test_the_light_theme_uses_its_own_ink() {
  fakeDisplay()->light = 1;
  QrPayer payer;
  startRealPayment(payer);
  payer.serial = 1;
  sent().clear();
  sync();
  TEST_ASSERT_EQUAL_INT(0x1147, paint().ink);
  fakeDisplay()->light = 0;
}

void test_a_big_code_is_drawn_smaller_but_inside_its_tile() {
  QrPayer payer;
  payer.text = std::string(400, 'x');
  startRealPayment(payer);
  payer.serial = 1;
  sent().clear();
  sync();
  qr::Code code;
  TEST_ASSERT_TRUE(qr::encode(payer.text.c_str(), payer.text.size(), code));
  const Drawing d = paint();
  sent().clear();
  run(10000);
  TEST_ASSERT_TRUE(d.dots == paint(true).dots);
  say("cancel");
  sent().clear();
  run(300);
  TEST_CONTAINS("baud=9600", sent());
  TEST_LACKS("fill ", sent());
  const int n = code.size();
  TEST_ASSERT_TRUE(n >= 61);
  const int px = std::max(3, 260 / (n + 6));
  const int x0 = 476 + (284 - n * px) / 2, y0 = 84 + (304 - n * px) / 2;
  for (int y = 0; y < n; y += 3)
    for (int x = 0; x < n; x += 2)
      TEST_ASSERT_EQUAL_INT(code.dark(x, y) ? 0x0841 : 65535, d.dots[y0 + y * px + px / 2][x0 + x * px + px / 2]);
}

void test_without_a_machine_to_ask_the_code_is_not_drawn() {
  QrPayer payer;
  startRealPayment(payer);
  payer.serial = 1;
  sent().clear();
  view->sync(machine->snapshot());
  TEST_ASSERT_EQUAL_INT(0, (int)sent().size());
}

void test_a_code_that_cannot_be_had_is_not_drawn() {
  QrPayer payer;
  startRealPayment(payer);
  payer.serial = 1;
  payer.text = "";
  sent().clear();
  sync();
  TEST_ASSERT_EQUAL_INT(0, (int)sent().size());
}

void test_a_simulated_payment_does_not_draw_a_live_code() {
  say("start");
  sync();
  sent().clear();
  run(2000);
  TEST_ASSERT_TRUE(sent().find("fill") == std::string::npos);
  TEST_ASSERT_TRUE(sent().find("baud") == std::string::npos);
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
  RUN_TEST(test_a_real_payment_shows_a_blank_tile_until_the_code_exists);
  RUN_TEST(test_the_real_code_is_drawn_module_for_module_once);
  RUN_TEST(test_pending_payment_restores_erased_pixels_across_clock_changes_until_paid);
  RUN_TEST(test_a_new_order_is_drawn_and_a_theme_change_draws_it_again);
  RUN_TEST(test_the_light_theme_uses_its_own_ink);
  RUN_TEST(test_a_big_code_is_drawn_smaller_but_inside_its_tile);
  RUN_TEST(test_without_a_machine_to_ask_the_code_is_not_drawn);
  RUN_TEST(test_a_code_that_cannot_be_had_is_not_drawn);
  RUN_TEST(test_a_simulated_payment_does_not_draw_a_live_code);
  return UNITY_END();
}
