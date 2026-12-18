#include "txsim.h"

#include <stdio.h>
#include <string.h>

namespace txsim {

namespace {

constexpr int PRICE = 2000;
constexpr int TUMBLER_GRAMS = 180;  // the empty tumbler on the scale

struct Info {
  const char *key, *title, *text;
  int step;  // -1: unchanged
  const char *action, *command, *alt, *altCommand;
};

const Info INFO[STATES] = {
    {"home", "Dispenser siap digunakan", "Pilih channel dan volume, lalu mulai transaksi.", 0, "Mulai transaksi", "start", "", ""},
    {"payment", "Pembayaran QRIS", "Pindai QR untuk membayar.", 1, "Batalkan transaksi", "cancel", "", ""},
    {"paid", "Pembayaran berhasil", "Pembayaran telah diterima.", 1, "Batalkan transaksi", "cancel", "", ""},
    {"place", "Letakkan tumbler", "Letakkan tumbler di bawah kucuran.", 2, "Batalkan transaksi", "cancel", "", ""},
    {"weigh_initial", "Menimbang tumbler", "Jangan pindahkan tumbler.", 3, "Batalkan transaksi", "cancel", "", ""},
    {"ready_fill", "Siap mengisi", "Sapukan tangan pada sensor touchless.", 4, "Batalkan transaksi", "cancel", "", ""},
    {"dispensing", "Sedang mengisi", "Jangan pindahkan tumbler.", 5, "Jeda pengisian", "pause", "", ""},
    {"weigh_final", "Menimbang akhir", "Tunggu hingga penimbangan selesai.", 6, "", "", "", ""},
    {"remove", "Ambil tumbler", "Silakan ambil tumbler Anda.", 7, "Akhiri transaksi", "end", "", ""},
    {"reset", "Menyiapkan dispenser", "Mohon tunggu sebentar.", 8, "", "", "", ""},
    {"expired", "Pembayaran kedaluwarsa", "Silakan mulai transaksi baru.", 1, "Mulai kembali", "end", "", ""},
    {"pause", "Pengisian dijeda", "Lanjutkan atau akhiri pengisian.", 5, "Lanjutkan pengisian", "resume", "Akhiri pengisian", "end"},
    {"device_error", "Gangguan dispenser", "Silakan ambil tumbler Anda.", -1, "Mulai kembali", "end", "", ""},
};

const char *const STEP[] = {"Siaga", "Otorisasi transaksi", "Deteksi IR", "Pembacaan HX711", "Sensor touchless",
                            "Pengaturan aliran", "Verifikasi berat", "Pembersihan transaksi", "Pembersihan transaksi"};
const char *const CHANNEL[] = {"panas", "normal", "dingin"};

// How long a state lasts when nothing else ends it, in ms; 0 waits for a command.
uint32_t lasts(State s) {
  switch (s) {
    case State::Payment: return 6000;  // the simulated customer pays
    case State::Paid: return 2000;
    case State::Place: return 3000;
    case State::WeighInitial: return 2500;
    case State::ReadyFill: return 3000;
    case State::WeighFinal: return 2500;
    case State::Remove: return 8000;  // the tumbler is taken
    case State::Reset: return 2500;
    default: return 0;
  }
}

State after(State s) {
  switch (s) {
    case State::Payment: return State::Paid;
    case State::Paid: return State::Place;
    case State::Place: return State::WeighInitial;
    case State::WeighInitial: return State::ReadyFill;
    case State::ReadyFill: return State::Dispensing;
    case State::WeighFinal: return State::Remove;
    case State::Remove: return State::Reset;
    default: return State::Home;
  }
}

struct Flow {
  const char *name;
  int pwm;
  float mlPerSecond;
};
// The pump slows down as the tumbler fills, so it does not overshoot the target.
Flow profile(float percent) {
  if (percent < 70) return {"NORMAL", 255, 40};
  if (percent < 90) return {"MEDIUM", 227, 25};
  return {"SLOW", 180, 12};
}

bool within(State s, State from, State to) { return s >= from && s <= to; }

}  // namespace

void Machine::note(int level, const std::string &message) const {
  if (log_) log_(level, message.c_str());
}

void Machine::enter(State next, uint32_t now) {
  state_ = next;
  entered_ = now;
  const Info &info = INFO[static_cast<int>(next)];
  if (info.step >= 0) step_ = info.step;
  if (next == State::WeighInitial) tumbler_ = true;
  if (next == State::Home || next == State::Payment || next == State::Reset || next == State::Expired) {
    tumbler_ = false;
    water_ = 0;
  }
  const int level = next == State::DeviceError ? 2 : next == State::Expired ? 1 : 0;
  note(level, std::string(STEP[step_]) + " · " + info.title);
}

void Machine::tick(uint32_t now) {
  uint32_t dt = now - last_;
  last_ = now;
  if (dt > 1000) dt = 1000;  // a stalled loop must not pour a whole tumbler at once
  if (state_ == State::Dispensing) {
    water_ += profile(100.0f * water_ / target_).mlPerSecond * dt / 1000.0f;
    if (water_ >= target_) {
      water_ = target_;
      enter(State::WeighFinal, now);
    }
    return;
  }
  const uint32_t limit = lasts(state_);
  if (limit && now - entered_ >= limit) enter(after(state_), now);
}

bool Machine::command(const char *name, uint32_t now) {
  const State s = state_;
  const bool is = strcmp(name, "start") == 0   ? s == State::Home
                  : strcmp(name, "cancel") == 0 ? within(s, State::Payment, State::ReadyFill)
                  : strcmp(name, "pause") == 0  ? s == State::Dispensing
                  : strcmp(name, "resume") == 0 ? s == State::Pause
                  : strcmp(name, "end") == 0    ? s == State::Pause || s == State::Remove || s == State::Expired || s == State::DeviceError
                  : strcmp(name, "expire") == 0 ? s == State::Payment
                  : strcmp(name, "fault") == 0  ? within(s, State::Paid, State::Remove) || s == State::Pause
                                                : false;
  if (!is) return false;
  if (strcmp(name, "start") == 0) enter(State::Payment, now);
  else if (strcmp(name, "cancel") == 0) {
    note(1, "Transaksi dibatalkan");
    enter(State::Reset, now);
  } else if (strcmp(name, "pause") == 0) enter(State::Pause, now);
  else if (strcmp(name, "resume") == 0) enter(State::Dispensing, now);
  else if (strcmp(name, "expire") == 0) enter(State::Expired, now);
  else if (strcmp(name, "fault") == 0) enter(State::DeviceError, now);
  else enter(s == State::Pause ? State::WeighFinal : State::Reset, now);  // end
  return true;
}

bool Machine::setChannel(const char *name) {
  if (state_ != State::Home) return false;
  for (int i = 0; i < 3; i++) {
    if (strcmp(name, CHANNEL[i]) != 0) continue;
    channel_ = static_cast<Channel>(i);
    note(0, std::string("Channel: ") + CHANNEL[i]);
    return true;
  }
  return false;
}

bool Machine::setTarget(int ml) {
  if (state_ != State::Home || (ml != 300 && ml != 500 && ml != 750)) return false;
  target_ = ml;
  note(0, "Target air: " + std::to_string(ml) + " ml");
  return true;
}

std::string Machine::json() const {
  const Info &info = INFO[static_cast<int>(state_)];
  const bool pouring = state_ == State::Dispensing;
  const Flow flow = profile(100.0f * water_ / target_);
  const char *payment = state_ == State::Payment ? "Menunggu"
                        : state_ == State::Expired ? "Kedaluwarsa"
                        : within(state_, State::Paid, State::Remove) || state_ == State::Pause || state_ == State::DeviceError ? "Settlement"
                                                                                                                              : "—";
  const int water = static_cast<int>(water_ + 0.5f);
  char out[640];
  snprintf(out, sizeof(out),
           "{\"sim\":true,\"state\":%d,\"key\":\"%s\",\"title\":\"%s\",\"text\":\"%s\",\"step\":%d,\"channel\":\"%s\","
           "\"target\":%d,\"price\":%d,\"ir\":%s,\"payment\":\"%s\",\"gross\":%d,\"water\":%d,\"pwm\":%d,"
           "\"valve\":\"%s\",\"action\":\"%s\",\"command\":\"%s\",\"alt\":\"%s\",\"altCommand\":\"%s\"}",
           static_cast<int>(state_), info.key, info.title, info.text, step_, CHANNEL[static_cast<int>(channel_)], target_, PRICE,
           tumbler_ ? "true" : "false", payment, tumbler_ ? TUMBLER_GRAMS + water : 0, water, pouring ? flow.pwm : 0,
           pouring ? flow.name : "STOP", info.action, info.command, info.alt, info.altCommand);
  return out;
}

}  // namespace txsim
