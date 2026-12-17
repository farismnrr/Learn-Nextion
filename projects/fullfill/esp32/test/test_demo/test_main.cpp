#include <unity.h>

#include "FakeDisplay.h"
#include "WiFi.h"
#include "demo.h"
#include "logs.h"

// Built on first use, after main.cpp's own display, so fake::uart is this one's.
static Nextion &display() {
  static Nextion instance;
  return instance;
}
static Demo *demo;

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
static void later(uint32_t ms) {
  fake::clock_ms += ms;
  demo->tick();
}

void setUp() {
  fake::clock_ms = 1000000;
  fake::epoch = at(2026, 12, 17, 10, 30);
  fake::localTimeWorks = true;
  WiFi.connected = true;
  static Demo *previous = nullptr;
  delete previous;
  demo = previous = new Demo(display());
  sent().clear();
}
void tearDown() {}

void test_while_starting_the_ready_screen_says_what_it_waits_for() {
  fake::epoch = 0;
  fake::clock_ms = 800;
  WiFi.connected = false;
  demo->drawReady();
  TEST_CONTAINS("Menghubungkan Wi-Fi", sent());
  TEST_CONTAINS("txtBoxJamTgl.txt=\"...\"", sent());
  TEST_CONTAINS("pWifi.pic=18", sent());
  WiFi.connected = true;
  demo->drawReady();
  TEST_CONTAINS("Menyinkronkan jam", sent());
  TEST_CONTAINS("pWifi.pic=19", sent());
}

void test_the_ready_screen_shows_date_and_time() {
  demo->drawReady();
  TEST_CONTAINS("txtHariTgl.txt=\"Kamis, 17 Desember 2026\"", sent());
  TEST_CONTAINS("txtBoxJamTgl.txt=\"10:30\"", sent());
}

void test_without_a_clock_it_says_so() {
  fake::epoch = 0;
  demo->drawReady();
  TEST_CONTAINS("Jam belum tersinkron", sent());
  TEST_CONTAINS("txtBoxJamTgl.txt=\"--:--\"", sent());
}

void test_a_time_that_cannot_be_read_is_left_empty() {
  fake::localTimeWorks = false;
  demo->drawReady();
  TEST_CONTAINS("txtHariTgl.txt=\"\"", sent());
  TEST_CONTAINS("txtBoxJamTgl.txt=\"\"", sent());
}

void test_every_screen_draws_its_page() {
  const struct {
    Screen screen;
    const char *page, *says;
  } screens[] = {
      {Screen::Ready, "page 0", "Dispenser siap digunakan"}, {Screen::Quota, "page 3", "Kuota Air"},
      {Screen::Fill, "page 4", "ProgBar01.val=0"},           {Screen::Confirm, "page 1", "17/12/2026"},
      {Screen::Offline, "page 2", "Out Of Service"},         {Screen::Weighing, "page 3", "penimbangan"},
      {Screen::Done, "page 3", "Transaksi Anda Sudah Selesai"},
  };
  for (const auto &s : screens) {
    sent().clear();
    demo->show(s.screen);
    TEST_CONTAINS(s.page, sent());
    TEST_CONTAINS(s.says, sent());
  }
  sent().clear();
  demo->redraw();
  TEST_CONTAINS("Transaksi Anda Sudah Selesai", sent());
}

void test_the_tour_walks_through_the_screens_by_itself() {
  TEST_ASSERT_TRUE(demo->select("auto"));
  TEST_ASSERT_EQUAL_STRING("auto", demo->modeName());
  sent().clear();
  later(500);
  TEST_CONTAINS("txtBoxJamTgl", sent());  // the ready screen keeps its clock fresh
  sent().clear();
  later(5000);
  TEST_CONTAINS("Kuota Air", sent());
  later(5001);
  TEST_CONTAINS("page 4", sent());
  sent().clear();
  later(200);
  later(200);
  TEST_CONTAINS("ProgBar01.val=2", sent());
  for (int i = 0; i < 120; i++) later(150);
  TEST_CONTAINS("ProgBar01.val=100", sent());
  TEST_LACKS("ProgBar01.val=101", sent());
  TEST_CONTAINS("penimbangan", sent());  // 18 s after the filling started
  later(3001);
  TEST_CONTAINS("Transaksi Anda Sudah Selesai", sent());
  sent().clear();
  sent().clear();
  later(1000);
  TEST_LACKS("page 0", sent());  // the closing screen stays its five seconds
  later(4001);
  TEST_CONTAINS("page 0", sent());
}

void test_the_tour_waits_on_the_ready_screen_while_starting() {
  fake::epoch = 0;
  fake::clock_ms = 1000;
  demo->select("auto");
  sent().clear();
  later(6000);
  TEST_LACKS("page 3", sent());
}

void test_a_chosen_screen_stays() {
  const char *names[] = {"ready", "quota", "fill", "confirm", "offline"};
  for (const char *name : names) {
    TEST_ASSERT_TRUE(demo->select(name));
    TEST_ASSERT_EQUAL_STRING(name, demo->modeName());
  }
  demo->select("quota");
  sent().clear();
  later(60000);
  TEST_ASSERT_EQUAL_STRING("", sent().c_str());
  TEST_ASSERT_FALSE(demo->select("disco"));
  demo->show(Screen::Weighing);
  TEST_ASSERT_EQUAL_STRING("weighing", demo->modeName());
  demo->show(Screen::Done);
  TEST_ASSERT_EQUAL_STRING("done", demo->modeName());
}

void test_the_progress_bar_stops_at_full() {
  demo->select("fill");
  for (int i = 0; i < 130; i++) later(150);
  TEST_CONTAINS("ProgBar01.val=100", sent());
  TEST_LACKS("ProgBar01.val=101", sent());
}

void test_the_buttons_on_the_display_are_followed() {
  demo->select("confirm");
  demo->pressed(true);
  TEST_ASSERT_EQUAL_STRING("Ya", demo->lastButton().c_str());
  TEST_ASSERT_EQUAL_STRING("fill", demo->modeName());
  demo->pressed(false);
  TEST_ASSERT_EQUAL_STRING("Tidak", demo->lastButton().c_str());
  TEST_ASSERT_EQUAL_STRING("ready", demo->modeName());
}

void test_a_theme_switch_puts_us_back_on_the_ready_screen() {
  demo->select("offline");
  demo->themeReloaded();
  TEST_ASSERT_EQUAL_STRING("ready", demo->modeName());
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_while_starting_the_ready_screen_says_what_it_waits_for);
  RUN_TEST(test_the_ready_screen_shows_date_and_time);
  RUN_TEST(test_without_a_clock_it_says_so);
  RUN_TEST(test_a_time_that_cannot_be_read_is_left_empty);
  RUN_TEST(test_every_screen_draws_its_page);
  RUN_TEST(test_the_tour_walks_through_the_screens_by_itself);
  RUN_TEST(test_the_tour_waits_on_the_ready_screen_while_starting);
  RUN_TEST(test_a_chosen_screen_stays);
  RUN_TEST(test_the_progress_bar_stops_at_full);
  RUN_TEST(test_the_buttons_on_the_display_are_followed);
  RUN_TEST(test_a_theme_switch_puts_us_back_on_the_ready_screen);
  return UNITY_END();
}
