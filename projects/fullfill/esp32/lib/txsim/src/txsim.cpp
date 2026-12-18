#include "txsim.h"

#include <stdio.h>
#include <string.h>

namespace txsim {

namespace {

constexpr int PRICE = 2000;
// One tumbler for every transaction: the common 500 ml stainless one, about 350 g empty (listings
// for 500 ml insulated bottles give 300 to 400 g).
constexpr int TUMBLER_GRAMS = 350;

struct Info {
  const char *key, *art, *label, *head, *detail, *body, *body2;
  int step;  // -1: unchanged
  const char *action, *command, *alt, *altCommand;
};

// The texts are the V7 display's: label (small, above), head (large), detail (under a figure),
// body and body2 (the lines at the bottom). Empty ones are not drawn. "art" names the picture in
// the circle on the right.
const Info INFO[STATES] = {
    {"home", "none", "", "", "", "Dispenser siap digunakan", "", 0, "Mulai", "start", "", ""},
    {"payment", "qr", "Pembayaran QRIS", "Pindai QR untuk membayar", "", "", "", 1, "Batalkan transaksi", "cancel", "", ""},
    {"paid", "complete", "Pembayaran QRIS", "Pembayaran berhasil", "", "Pembayaran telah diterima.", "", 1, "Batalkan transaksi", "cancel", "", ""},
    {"place", "ready", "Persiapan", "Letakkan tumbler", "", "Letakkan tumbler di bawah kucuran.", "", 2, "Batalkan transaksi", "cancel", "", ""},
    {"weigh_initial", "weighing", "Persiapan", "Menimbang tumbler", "", "Jangan pindahkan tumbler.", "", 3, "Batalkan transaksi", "cancel", "", ""},
    {"ready_fill", "quota", "Persiapan", "Siap mengisi", "", "Sapukan tangan pada sensor touchless.", "", 4, "Batalkan transaksi", "cancel", "", ""},
    {"dispensing", "fill", "Sedang mengalirkan air", "", "", "Jangan pindahkan tumbler.", "Tunggu hingga selesai.", 5, "Jeda pengisian", "pause", "", ""},
    {"weigh_final", "weighing", "Pengisian selesai", "Sedang menimbang", "", "Jangan ambil tumbler Anda.", "Silakan tunggu.", 6, "", "", "", ""},
    {"remove", "complete", "Transaksi selesai", "", "Pemakaian air Anda", "Silakan ambil tumbler Anda.", "", 7, "Akhiri transaksi", "end", "", ""},
    {"reset", "pending", "Transaksi selesai", "Menyiapkan dispenser", "", "Mohon tunggu sebentar.", "", 8, "", "", "", ""},
    {"expired", "alert", "Pembayaran QRIS", "Pembayaran kedaluwarsa", "", "Silakan mulai transaksi baru.", "", 1, "Mulai kembali", "end", "", ""},
    {"pause", "paused", "Pengisian dijeda", "Lanjutkan pengisian?", "", "", "", 5, "Ya", "resume", "Tidak", "end"},
    {"device_error", "alert", "Maaf,", "Terjadi gangguan pada dispenser", "", "Silakan ambil tumbler Anda.", "", -1, "Mulai kembali", "end", "", ""},
};

// The headline of a state, for the log: the last two of label, head and body are what people read.
const char *headline(const Info &info) { return *info.head ? info.head : *info.label ? info.label : info.body; }

const char *const STEP[] = {"Siaga", "Otorisasi transaksi", "Deteksi IR", "Pembacaan HX711", "Sensor touchless",
                            "Pengaturan aliran", "Verifikasi berat", "Pembersihan transaksi", "Pembersihan transaksi"};
const char *const CHANNEL[] = {"panas", "normal", "dingin"};
const char *const CHANNEL_NAME[] = {"Panas", "Normal", "Dingin"};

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

// A real payment gives up on the server after this long, in ms.
constexpr uint32_t CONNECT_MS = 25000, CLAIM_MS = 15000;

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
  claiming_ = false;
  if (next == State::Remove) reachedRemove_ = true;
  if (next == State::Reset && payer_ && claimedOrder_) {  // a used payment gets its ending on the server
    payer_->finish(reachedRemove_);
    claimedOrder_ = reachedRemove_ = false;
  }
  if (next == State::Home || next == State::Payment || next == State::Reset || next == State::Expired) {
    tumbler_ = false;
    water_ = 0;
  }
  const int level = next == State::DeviceError ? 2 : next == State::Expired ? 1 : 0;
  note(level, std::string(STEP[step_]) + " · " + headline(info));
}

void Machine::tick(uint32_t now) {
  uint32_t dt = now - last_;
  last_ = now;
  if (dt > 1000) dt = 1000;  // a stalled loop must not pour a whole tumbler at once
  if (state_ == State::Dispensing) {
    water_ += profile(100.0f * water_ / TUMBLER_ML).mlPerSecond * dt / 1000.0f;
    if (water_ >= TUMBLER_ML) {
      water_ = TUMBLER_ML;
      enter(State::WeighFinal, now);
    }
    return;
  }
  if (payer_ && state_ == State::Payment) return watchPayment(now);
  const uint32_t limit = lasts(state_);
  if (!limit || now - entered_ < limit) return;
  if (state_ == State::ReadyFill && payer_ && !claimed(now)) return;  // the payment is used up first
  enter(after(state_), now);
}

void Machine::fault(const char *why, uint32_t now) {
  snprintf(why_, sizeof(why_), "%s", why);
  if (payer_) payer_->cancel();
  note(2, std::string("Pembayaran: ") + why);
  enter(State::DeviceError, now);
}

// The customer pays on the phone: follow what the payment server says.
void Machine::watchPayment(uint32_t now) {
  switch (payer_->phase()) {
    case Payer::Phase::Paid: return enter(State::Paid, now);
    case Payer::Phase::Expired: return enter(State::Expired, now);
    case Payer::Phase::Failed: return fault(payer_->failure(), now);
    case Payer::Phase::Connecting:
      if (now - entered_ >= CONNECT_MS) fault("Server pembayaran tidak menjawab", now);
      return;
    default: return;
  }
}

// Called while ready to pour: asks the server to use the payment (once) and waits for its answer.
bool Machine::claimed(uint32_t now) {
  if (!claiming_) {
    claiming_ = true;
    payer_->claim();
    entered_ = now;  // the wait for the answer has its own clock
  }
  switch (payer_->claimState()) {
    case Payer::Claim::Granted: claimedOrder_ = true; return true;
    case Payer::Claim::Refused: fault("Pembayaran tidak dapat dipakai", now); return false;
    default:
      if (now - entered_ >= CLAIM_MS) fault("Server pembayaran tidak menjawab", now);
      return false;
  }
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
  if (strcmp(name, "start") == 0) {
    *why_ = 0;
    enter(State::Payment, now);
    if (payer_) payer_->begin();
  } else if (strcmp(name, "cancel") == 0) {
    note(1, "Transaksi dibatalkan");
    if (payer_) payer_->cancel();
    enter(State::Reset, now);
  } else if (strcmp(name, "pause") == 0) enter(State::Pause, now);
  else if (strcmp(name, "resume") == 0) enter(State::Dispensing, now);
  else if (strcmp(name, "expire") == 0) {
    if (payer_) payer_->cancel();
    enter(State::Expired, now);
  } else if (strcmp(name, "fault") == 0) {
    if (payer_) payer_->cancel();
    enter(State::DeviceError, now);
  }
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

Snapshot Machine::snapshot() const {
  const Info &info = INFO[static_cast<int>(state_)];
  const bool pouring = state_ == State::Dispensing;
  const Flow flow = profile(100.0f * water_ / TUMBLER_ML);
  Snapshot s{};
  s.state = state_;
  s.channel = channel_;
  s.key = info.key;
  s.art = info.art;
  s.label = info.label;
  s.head = info.head;
  s.detail = info.detail;
  s.payment = state_ == State::Payment ? "Menunggu"
              : state_ == State::Expired ? "Kedaluwarsa"
              : within(state_, State::Paid, State::Remove) || state_ == State::Pause || state_ == State::DeviceError ? "Settlement"
                                                                                                                    : "—";
  s.valve = pouring ? flow.name : "STOP";
  s.action = info.action;
  s.command = info.command;
  s.alt = info.alt;
  s.altCommand = info.altCommand;
  s.live = payer_ != nullptr;
  if (payer_) {
    s.qrSerial = payer_->qrSerial();
    s.qrLeft = payer_->secondsLeft();
  }
  if (state_ == State::Payment) {
    const int price = payer_ && payer_->amount() > 0 ? payer_->amount() : PRICE;
    snprintf(s.body, sizeof(s.body), "Rp %d.%03d", price / 1000, price % 1000);
    snprintf(s.body2, sizeof(s.body2), "%s, %d ml", CHANNEL_NAME[static_cast<int>(channel_)], TUMBLER_ML);
    if (payer_ && s.qrSerial == 0) {  // no QR to pay with yet: say so instead of showing a picture
      s.head = "Menyiapkan pembayaran";
      snprintf(s.body, sizeof(s.body), "Mohon tunggu sebentar.");
    }
  } else if (state_ == State::DeviceError && *why_) {
    snprintf(s.body, sizeof(s.body), "%s", why_);
    snprintf(s.body2, sizeof(s.body2), "%s", "");
  } else {
    snprintf(s.body, sizeof(s.body), "%s", info.body);
    snprintf(s.body2, sizeof(s.body2), "%s", info.body2);
  }
  s.water = static_cast<int>(water_ + 0.5f);
  s.percent = s.water * 100 / TUMBLER_ML;
  if (state_ == State::Remove) snprintf(s.value, sizeof(s.value), "%d ml", s.water);
  s.step = step_;
  s.pwm = pouring ? flow.pwm : 0;
  s.gross = tumbler_ ? TUMBLER_GRAMS + s.water : 0;
  s.ir = tumbler_;
  return s;
}

size_t Machine::json(char *out, size_t size) const {
  const Snapshot s = snapshot();
  const int n = snprintf(out, size,
                         "{\"sim\":%s,\"state\":%d,\"key\":\"%s\",\"art\":\"%s\",\"label\":\"%s\",\"head\":\"%s\","
                         "\"detail\":\"%s\",\"body\":\"%s\",\"body2\":\"%s\",\"value\":\"%s\",\"step\":%d,\"channel\":\"%s\","
                         "\"target\":%d,\"percent\":%d,\"price\":%d,\"ir\":%s,\"payment\":\"%s\",\"gross\":%d,\"water\":%d,"
                         "\"pwm\":%d,\"valve\":\"%s\",\"action\":\"%s\",\"command\":\"%s\",\"alt\":\"%s\",\"altCommand\":\"%s\","
                         "\"qrid\":%u,\"qrleft\":%d}",
                         s.live ? "false" : "true", static_cast<int>(s.state), s.key, s.art, s.label, s.head, s.detail, s.body, s.body2, s.value, s.step,
                         CHANNEL[static_cast<int>(s.channel)], TUMBLER_ML, s.percent, PRICE, s.ir ? "true" : "false", s.payment,
                         s.gross, s.water, s.pwm, s.valve, s.action, s.command, s.alt, s.altCommand, static_cast<unsigned>(s.qrSerial), s.qrLeft);
  return n < 0 ? 0 : (static_cast<size_t>(n) < size ? static_cast<size_t>(n) : size - 1);
}

std::string Machine::json() const {
  char out[JSON_MAX];
  json(out, sizeof(out));
  return out;
}

}  // namespace txsim
