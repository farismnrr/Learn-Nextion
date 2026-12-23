#include "view.h"

#include <time.h>

#include <algorithm>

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

// Payment QR bounds and RGB565 colours for both themes.
constexpr int ART_X = 476, ART_Y = 84, ART_W = 284, ART_H = 304;
constexpr int TILE_MIN = 240, TILE_MAX = 260;
constexpr int WHITE = 65535, INK_DARK = 0x0841, INK_LIGHT = 0x1147;

void fill(Nextion &display, int x, int y, int w, int h, int color) {
  char line[48];
  snprintf(line, sizeof(line), "fill %d,%d,%d,%d,%d", x, y, w, h, color);
  display.cmd(line);
}

// The white tile, centred in the art box.
void tile(Nextion &display, int side) {
  fill(display, ART_X + (ART_W - side) / 2, ART_Y + (ART_H - side) / 2, side, side, WHITE);
}

}  // namespace

void View::header() {
  nextion_.num("pWifi.pic", nextion_.art(online() ? PIC_WIFI_ON : PIC_WIFI_OFF));
  updateClock();
}

// The clock moves on once a minute.
void View::clock() {
  if (time(nullptr) / 60 != minute_) updateClock();
}

void View::updateClock() {
  minute_ = time(nullptr) / 60;
  char now[24];
  stamp(now, sizeof(now));
  if (state_ == txsim::State::Payment) {
    // Only touch the visible clock above the QR, never the source behind the background.
    now[5] = 0;
    nextion_.text("txtClock", now);
  } else {
    nextion_.text("txtPojokJamTgl", now);
  }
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
  if (state_ == State::Payment) nextion_.bulk(false);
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
    case State::Payment:
      nextion_.cmd("page 5");
      nextion_.cmd("vis pQR,0");  // Older HMIs can repaint the sample over the live QR.
      // Theme is fixed during payment. A page reload would erase the raw QR fills.
      nextion_.cmd("tmTheme.en=0");
      nextion_.cmd("tmClock.en=0");
      nextion_.text("vLabel", s.label);
      payment(s);
      header();
      if (s.live) tile(nextion_, TILE_MIN);
      qrSerial_ = 0;
      break;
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

// The words beside the code.
void View::payment(const txsim::Snapshot &s) {
  char head[64];
  wrap(s.head, head, sizeof(head), HEAD_LINE);
  nextion_.text("vHead", head);
  nextion_.text("vBody", s.body);
  nextion_.text("vBody2", s.body2);
}

// The QR modules as dark rectangles on the white tile. Each rectangle takes the run of dark modules
// to its right and the rows below that are dark under the whole run: about a fifth of the commands
// of one per module, which matters on a 115200 baud line.
void View::drawQr(const qr::Code &code, bool repair) {
  const int n = code.size();
  const int px = std::max(3, std::min(TILE_MAX / (n + 6), 12));
  const int side = std::max(TILE_MIN, (n + 6) * px);
  const int ink = nextion_.light() ? INK_LIGHT : INK_DARK;
  const int x0 = ART_X + (ART_W - n * px) / 2;
  const int y0 = ART_Y + (ART_H - n * px) / 2;
  // Raw fills are outside the Nextion component tree. Restore a row at a time,
  // including white runs and margins, without ever blanking an active code.
  if (repair) {
    const int left = ART_X + (ART_W - side) / 2, top = ART_Y + (ART_H - side) / 2;
    const int y = repairRow_++;
    if (y == n) {
      fill(nextion_, left, top, side, y0 - top, WHITE);
      const int bottom = y0 + n * px;
      fill(nextion_, left, bottom, side, top + side - bottom, WHITE);
      repairRow_ = 0;
      return;
    }
    int start = left;
    bool dark = false;
    for (int x = 0; x <= n; x++) {
      if (code.dark(x, y) == dark) continue;
      const int end = x0 + x * px;
      fill(nextion_, start, y0 + y * px, end - start, px, dark ? ink : WHITE);
      start = end;
      dark = !dark;
    }
    fill(nextion_, start, y0 + y * px, left + side - start, px, WHITE);
    return;
  }
  repairRow_ = 0;
  uint8_t done[(qr::MAX_SIZE * qr::MAX_SIZE + 7) / 8] = {};  // modules a rectangle already covers
  auto covered = [&](int x, int y) { return done[(y * n + x) >> 3] >> ((y * n + x) & 7) & 1; };
  nextion_.bulk(true);
  tile(nextion_, side);
  int sent = 0;
  for (int y = 0; y < n; y++) {
    for (int x = 0; x < n; x++) {
      if (!code.dark(x, y) || covered(x, y)) continue;
      int end = x + 1;
      while (end < n && code.dark(end, y) && !covered(end, y)) end++;
      int rows = 1;
      for (bool same = true; same && y + rows < n; rows += same) {
        for (int i = x; i < end && same; i++) same = code.dark(i, y + rows) && !covered(i, y + rows);
      }
      for (int j = y; j < y + rows; j++)
        for (int i = x; i < end; i++) done[(j * n + i) >> 3] |= 1 << ((j * n + i) & 7);
      fill(nextion_, x0 + x * px, y0 + y * px, (end - x) * px, rows * px, ink);
      if (++sent % 8 == 0) delay(1);  // lets the display keep up
    }
  }
}

void View::sync(const txsim::Snapshot &s, const txsim::Machine *machine) {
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
  if (s.state == txsim::State::Payment && s.live && s.qrSerial && machine) {
    const bool repair = s.qrSerial == qrSerial_;
    if (!repair || millis() - lastTick_ >= 100) {
      qr::Code code;
      if (machine->qr(code)) {
        if (!repair) payment(s);
        drawQr(code, repair);
        qrSerial_ = s.qrSerial;
        lastTick_ = millis();
      }
    }
  }
  clock();
}
