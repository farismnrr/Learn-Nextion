#include "view.h"

#include <time.h>

#include "config.h"

namespace {

// Picture IDs, fixed by the HMI (build_hmi.py PICTURES; NextionTheme.h DARK_THEME).
constexpr int PIC_WEIGHING = 14, PIC_COMPLETE = 15, PIC_READY = 16, PIC_FILLING = 17, PIC_WIFI_OFF = 18, PIC_WIFI_ON = 19,
              PIC_QUOTA = 20, PIC_ALERT = 21, PIC_PENDING = 22;
// The sentence the HMI recognises as "weighing" (build_hmi.py WEIGHING).
constexpr const char *WEIGHING = "Silakan menunggu, sedang proses penimbangan";
constexpr size_t HEAD_LINE = 17;  // characters per line of a heading (build_hmi.py WRAP_HEAD)

// The board has no battery clock: the time is unknown until NTP answers.
bool clockReady() { return time(nullptr) > 1700000000; }
bool loading() { return !clockReady() && millis() < 40000; }

const char *const DAYS[] = {"Minggu", "Senin", "Selasa", "Rabu", "Kamis", "Jumat", "Sabtu"};
const char *const MONTHS[] = {"Januari", "Februari", "Maret",     "April",   "Mei",      "Juni",
                              "Juli",    "Agustus",  "September", "Oktober", "November", "Desember"};

bool localNow(struct tm &now) { return clockReady() && getLocalTime(&now, 5); }

// "HH:MM dd/mm/yyyy": the HMI cuts the time from it, like the Teensy's.
void stamp(char *out, size_t size) {
  struct tm now;
  if (!localNow(now)) *out = 0;
  else strftime(out, size, "%H:%M %d/%m/%Y", &now);
}

int picture(const char *art) {
  if (!strcmp(art, "complete")) return PIC_COMPLETE;
  if (!strcmp(art, "weighing")) return PIC_WEIGHING;
  if (!strcmp(art, "quota")) return PIC_QUOTA;
  if (!strcmp(art, "pending")) return PIC_PENDING;
  if (!strcmp(art, "alert")) return PIC_ALERT;
  return PIC_READY;
}

// Breaks `src` at spaces into lines of at most `limit` characters, joined by \r as the HMI wants them.
void wrap(const char *src, char *out, size_t size, size_t limit) {
  size_t o = 0, column = 0;
  while (*src && o + 3 < size) {
    const char *end = src;
    while (*end && *end != ' ') end++;
    const size_t length = end - src;
    if (column && column + 1 + length > limit) {
      out[o++] = '\\';
      out[o++] = 'r';
      column = 0;
    } else if (column) {
      out[o++] = ' ';
      column++;
    }
    for (size_t i = 0; i < length && o + 3 < size; i++, column++) out[o++] = src[i];
    src = *end ? end + 1 : end;
  }
  out[o] = 0;
}

// Sends `value` unless the screen already has it.
template <size_t N>
void change(Nextion &display, const char *object, const char *value, char (&shown)[N]) {
  if (!strncmp(shown, value, N - 1)) return;
  snprintf(shown, N, "%s", value);
  display.text(object, value);
}

}  // namespace

void View::header() {
  nextion_.num("pWifi.pic", nextion_.art(online() ? PIC_WIFI_ON : PIC_WIFI_OFF));
  char now[24];
  stamp(now, sizeof(now));
  nextion_.text("txtPojokJamTgl", now);
  minute_ = time(nullptr) / 60;
}

// The clock moves on once a minute.
void View::clock() {
  const uint32_t minute = time(nullptr) / 60;
  if (minute == minute_) return;
  char now[24];
  stamp(now, sizeof(now));
  nextion_.text("txtPojokJamTgl", now);
  minute_ = minute;
}

// The three sentences of a status screen, as FullFIll_Teensy words them.
void View::messages(int art, const char *first, const char *second, const char *third) {
  nextion_.cmd("page 3");
  nextion_.num("p1.pic", nextion_.art(art));
  nextion_.text("txtMsg01", first);
  nextion_.text("txtMsg02", second);
  nextion_.text("txtMsg03", third);
  header();
}

// Live parts of the ready screen: a dot animation while joining WiFi and fetching the time.
void View::drawReady() {
  const int wifi = nextion_.art(online() ? PIC_WIFI_ON : PIC_WIFI_OFF);
  if (wifi != wifi_) {
    wifi_ = wifi;
    nextion_.num("pWifi.pic", wifi);
  }
  char text[40];
  if (loading()) {
    static const char *const dots[] = {".", "..", "..."};
    change(nextion_, "txtHariTgl", online() ? "Menyinkronkan jam" : "Menghubungkan Wi-Fi", day_);
    change(nextion_, "txtBoxJamTgl", dots[millis() / 400 % 3], time_);
    change(nextion_, "txtMsgJam", "Menyiapkan Dispenser", note_);
    return;
  }
  struct tm now;
  if (localNow(now)) {
    snprintf(text, sizeof(text), "%s, %d %s %d", DAYS[now.tm_wday], now.tm_mday, MONTHS[now.tm_mon], now.tm_year + 1900);
    change(nextion_, "txtHariTgl", text, day_);
    strftime(text, sizeof(text), "%H:%M", &now);
    change(nextion_, "txtBoxJamTgl", text, time_);
  } else {
    change(nextion_, "txtHariTgl", "Jam belum tersinkron", day_);
    change(nextion_, "txtBoxJamTgl", "--:--", time_);
  }
  change(nextion_, "txtMsgJam", "Dispenser siap digunakan", note_);
}

void View::show(const txsim::Snapshot &s) {
  using txsim::State;
  state_ = s.state;
  shown_ = true;
  percent_ = -1;
  lastTick_ = millis();
  switch (s.state) {
    case State::Home:
      day_[0] = time_[0] = note_[0] = 0;  // the page was reloaded: everything is blank
      wifi_ = -1;
      nextion_.cmd("page 0");
      drawReady();
      break;
    case State::Payment: {
      char head[64];
      wrap(s.head, head, sizeof(head), HEAD_LINE);
      nextion_.cmd("page 5");
      nextion_.text("vLabel", s.label);
      nextion_.text("vHead", head);
      nextion_.text("vBody", s.body);
      nextion_.text("vBody2", s.body2);
      header();
      break;
    }
    case State::Dispensing:
      percent_ = s.percent;
      nextion_.cmd("page 4");
      nextion_.num("p1.pic", nextion_.art(PIC_FILLING));
      nextion_.num("ProgBar01.val", percent_);
      header();
      break;
    case State::Pause:  // the page has its own words and the Tidak / Ya buttons
      nextion_.cmd("page 1");
      header();
      break;
    case State::WeighFinal:
      messages(PIC_COMPLETE, WEIGHING, "", "Jangan Ambil Tumbler Anda");
      break;
    case State::Remove: {
      char used[40];
      snprintf(used, sizeof(used), "Pemakaian Air Anda: %s", s.value);
      messages(PIC_COMPLETE, "Transaksi Anda Sudah Selesai", used, "Silakan Ambil Tumbler Anda");
      break;
    }
    default:
      messages(picture(s.art), s.label, s.head, s.body);
  }
}

void View::sync(const txsim::Snapshot &s) {
  if (!shown_ || s.state != state_) return show(s);
  if (s.state == txsim::State::Home) {
    if (millis() - lastTick_ >= 400) {
      lastTick_ = millis();
      drawReady();
    }
    return;
  }
  if (s.state == txsim::State::Dispensing && s.percent != percent_) {
    percent_ = s.percent;
    nextion_.num("ProgBar01.val", percent_);
  }
  clock();
}
