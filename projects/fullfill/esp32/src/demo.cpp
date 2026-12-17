#include "demo.h"

#include <time.h>

#include "config.h"

// Picture IDs, fixed by the HMI (NextionTheme.h DARK_THEME).
constexpr int PIC_WIFI_DOWN = 13, PIC_USED = 15, PIC_FILLING = 17, PIC_WIFI_OFF = 18, PIC_WIFI_ON = 19, PIC_QUOTA = 20;

// The board has no battery clock: the time is unknown until NTP answers.
static bool clockReady() { return time(nullptr) > 1700000000; }
static bool loading() { return !clockReady() && millis() < 40000; }

static String clockText(const char *format) {
  struct tm now;
  if (!clockReady() || !getLocalTime(&now, 5)) return "";
  char buffer[32];
  strftime(buffer, sizeof(buffer), format, &now);
  return buffer;
}

static const char *const DAYS[] = {"Minggu", "Senin", "Selasa", "Rabu", "Kamis", "Jumat", "Sabtu"};
static const char *const MONTHS[] = {"Januari", "Februari", "Maret",     "April",   "Mei",      "Juni",
                                     "Juli",    "Agustus",  "September", "Oktober", "November", "Desember"};

// "Kamis, 17 Desember 2026"
static String longDate() {
  struct tm now;
  if (!clockReady() || !getLocalTime(&now, 5)) return "";
  return String(DAYS[now.tm_wday]) + ", " + now.tm_mday + " " + MONTHS[now.tm_mon] + " " + (now.tm_year + 1900);
}

// The HMI shows only the time, cut from this "HH:MM date" string like the Teensy's.
void Demo::header() {
  nextion_.num("pWifi.pic", nextion_.art(online() ? PIC_WIFI_ON : PIC_WIFI_OFF));
  nextion_.text("txtPojokJamTgl", clockText("%H:%M %d/%m/%Y"));
}

// The three sentences of a status screen, as FullFIll_Teensy words them.
void Demo::messages(int picture, const char *first, const char *second, const char *third) {
  nextion_.cmd("page 3");
  nextion_.num("p1.pic", nextion_.art(picture));
  nextion_.text("txtMsg01", first);
  nextion_.text("txtMsg02", second);
  nextion_.text("txtMsg03", third);
  header();
}

// Live parts of the ready screen: a dot animation while joining WiFi and fetching the time.
void Demo::drawReady() {
  nextion_.num("pWifi.pic", nextion_.art(online() ? PIC_WIFI_ON : PIC_WIFI_OFF));
  if (loading()) {
    static const char *const dots[] = {".", "..", "..."};
    nextion_.text("txtHariTgl", online() ? "Menyinkronkan jam" : "Menghubungkan Wi-Fi");
    nextion_.text("txtBoxJamTgl", dots[millis() / 400 % 3]);
    nextion_.text("txtMsgJam", "Menyiapkan Dispenser");
  } else {
    nextion_.text("txtHariTgl", clockReady() ? longDate() : String("Jam belum tersinkron"));
    nextion_.text("txtBoxJamTgl", clockReady() ? clockText("%H:%M") : String("--:--"));
    nextion_.text("txtMsgJam", "Dispenser siap digunakan");
  }
}

void Demo::show(Screen next) {
  screen_ = next;
  since_ = millis();
  switch (next) {
    case Screen::Ready:
      nextion_.cmd("page 0");
      drawReady();
      break;
    case Screen::Quota:
      messages(PIC_QUOTA, "Hallo", "Kuota Air Anda yang Tersedia: 1.500,00 ml",
               "Gunakan Sensor Touchless Untuk Alirkan Air ke Tumbler Anda");
      break;
    case Screen::Weighing:
      messages(PIC_USED, "Silakan menunggu, sedang proses penimbangan", "", "Jangan Ambil Tumbler Anda");
      break;
    case Screen::Done:
      messages(PIC_USED, "Transaksi Anda Sudah Selesai", "Pemakaian Air Anda: 296,58 ml", "Silakan Ambil Tumbler Anda");
      break;
    case Screen::Fill:
      fillPercent_ = 0;
      nextion_.cmd("page 4");
      nextion_.num("p1.pic", nextion_.art(PIC_FILLING));
      nextion_.num("ProgBar01.val", 0);
      header();
      break;
    case Screen::Confirm:
      nextion_.cmd("page 1");
      header();
      break;
    case Screen::Offline:
      nextion_.cmd("page 2");
      nextion_.num("p1.pic", nextion_.art(PIC_WIFI_DOWN));
      nextion_.text("txtMsg01", "Maaf,");
      nextion_.text("txtMsg02", "Terjadi Gangguan Pada Koneksi Jaringan");
      nextion_.text("txtMsg03", "Out Of Service");
      header();
      break;
  }
}

void Demo::tick() {
  const uint32_t age = millis() - since_;
  if (screen_ == Screen::Fill && millis() - lastTick_ >= 150 && fillPercent_ < 100) {
    lastTick_ = millis();
    nextion_.num("ProgBar01.val", ++fillPercent_);
  }
  if (screen_ == Screen::Ready && millis() - lastTick_ >= 400) {
    lastTick_ = millis();
    drawReady();
  }
  if (!auto_ || (screen_ == Screen::Ready && loading())) return;
  if (screen_ == Screen::Ready && age > 5000) show(Screen::Quota);
  else if (screen_ == Screen::Quota && age > 5000) show(Screen::Fill);
  else if (screen_ == Screen::Fill && age > 18000) show(Screen::Weighing);
  else if (screen_ == Screen::Weighing && age > 3000) show(Screen::Done);
  else if (screen_ == Screen::Done && age > 5000) show(Screen::Ready);
}

bool Demo::select(const String &name) {
  auto_ = name == "auto";
  if (name == "ready" || name == "auto") show(Screen::Ready);
  else if (name == "quota") show(Screen::Quota);
  else if (name == "fill") show(Screen::Fill);
  else if (name == "confirm") show(Screen::Confirm);
  else if (name == "offline") show(Screen::Offline);
  else return false;
  return true;
}

void Demo::pressed(bool yes) {
  lastButton_ = yes ? "Ya" : "Tidak";
  show(yes ? Screen::Fill : Screen::Ready);  // the HMI already went back to page 0
}

void Demo::themeReloaded() {
  screen_ = Screen::Ready;
  since_ = millis();
}

const char *Demo::modeName() const {
  static const char *const names[] = {"ready", "quota", "fill", "confirm", "offline", "weighing", "done"};
  return auto_ ? "auto" : names[static_cast<int>(screen_)];
}
