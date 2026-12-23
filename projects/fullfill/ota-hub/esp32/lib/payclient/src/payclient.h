// The dispenser's side of a real payment: asks the payment server for a QR, follows the order
// until it is paid or over, and uses the payment up (claims it) right before the water runs.
// Plain C++ over a small Http interface, so it is tested on the computer with a made-up server
// (pio test -e native); the firmware plugs the real HTTPS client into it.
//
// Two threads meet here: the main loop calls the txsim::Payer methods (they never wait for the
// network), and a task of its own calls step() over and over, which is where the requests happen.
#pragma once
#include <stdint.h>

#include <mutex>
#include <string>

#include "qrcode.h"
#include "txsim.h"

namespace pay {

struct Reply {
  int status = -1;  // HTTP status; below 0 when there was no answer at all
  std::string body;
};

class Http {
public:
  // `path` is the part after the host, such as "/v1/orders"; the body is JSON or null. A claim carries
  // an idempotency key (the Idempotency-Key header), every other request none.
  virtual Reply send(const char *method, const char *path, const char *body, const char *idempotencyKey) = 0;

protected:
  ~Http() = default;  // never deleted through the interface
};

// The small JSON the server answers with: the value of a top-level key as text (strings are
// unescaped; numbers and booleans as written). False when it is missing or odd.
bool jsonField(const std::string &json, const char *key, std::string &out);

// What the board remembers across a power cut about the order it is working on, so the next boot can
// tidy up: cancel a QR nobody watches any more, or report a fill that never finished. Written before the
// step it describes. Kept in the flash (NVS) by the firmware.
struct Record {
  enum Stage : uint8_t { None = 0, Open = 1, Claiming = 2, Claimed = 3 };
  char id[40] = "";
  char key[40] = "";  // the idempotency key of the claim
  uint8_t stage = None;
};

class Ledger {
public:
  virtual bool load(Record &out) = 0;  // false when there is nothing
  virtual void save(const Record &record) = 0;
  virtual void clear() = 0;

protected:
  ~Ledger() = default;
};

class Client : public txsim::Payer {
public:
  using Log = void (*)(int level, const char *message);  // 0 info, 1 warn, 2 error
  using Clock = uint32_t (*)();                           // milliseconds since boot
  using NewKey = void (*)(char *out, size_t size);        // fills `out` with a random key of letters and digits
  Client(Http &http, Clock clock, Log log, NewKey newKey) : http_(http), clock_(clock), log_(log), newKey_(newKey) {}

  // Sandbox testing only: draw the address of Midtrans' picture as the QR instead of the QRIS text, so a
  // phone's camera reads a link for the simulator. No wallet can pay such a code.
  void urlAsCode(bool on) { urlAsCode_ = on; }

  // Remembers the order in flight across power cuts and, if the last boot left one behind, sorts it out
  // first thing (see recover()). Call before the network task starts.
  void useLedger(Ledger *ledger);

  // txsim::Payer: called by the main loop, never wait.
  void begin() override;
  Phase phase() override;
  int secondsLeft() override;
  int amount() override;
  uint16_t qrSerial() override;
  bool qr(qr::Code &out) override;
  std::string qrUrl() override;
  void cancel() override;
  void claim() override;
  Claim claimState() override;
  void finish(bool completed) override;
  const char *failure() override;

  // The network task: does at most one request and says whether it did one.
  bool step();

private:
  enum class Job : uint8_t { None, Recover, Create, Poll, Claim, Finish, Cancel, Orphan };

  Job pick(uint32_t now, std::string &id, uint32_t &generation);
  void create(uint32_t generation, uint32_t now);
  void poll(const std::string &id, uint32_t generation, uint32_t now);
  void claimOrder(const std::string &id, uint32_t generation, uint32_t now);
  void cancelOrder(const std::string &id, const char *why);
  void giveUp(uint32_t generation, const char *why);
  void recover(uint32_t now);
  void finishOrder(uint32_t now);
  void remember(const std::string &id, const char *key, uint8_t stage);
  void forget(const std::string &id);
  void note(int level, const std::string &message) const;

  Http &http_;
  Clock clock_;
  Log log_;
  NewKey newKey_;

  std::mutex lock_;       // guards everything below
  Phase phase_ = Phase::Idle;
  Claim claim_ = Claim::None;
  uint32_t generation_ = 0;  // changes when an order is started or dropped: an answer for an old one is ignored
  bool wantCreate_ = false, wantCancel_ = false, wantClaim_ = false, claiming_ = false;
  bool urlAsCode_ = false;
  Ledger *ledger_ = nullptr;
  Record left_;              // what the last boot left behind, while it is being sorted out
  bool recovering_ = false, claimSaved_ = false, wantFinish_ = false;
  int recoverTries_ = 0, finishTries_ = 0;
  uint32_t recoverAt_ = 0, finishAt_ = 0;
  std::string claimedId_, ledgerId_, finishResult_;  // the order whose payment was used up; the one in the ledger
  int attempts_ = 0, misses_ = 0, cancelTries_ = 0;
  uint32_t nextAt_ = 0, expiresAt_ = 0, cancelAt_ = 0;
  std::string id_, orphan_;
  char claimKey_[40] = "";  // the same for every ask of one claim, so a lost answer can be asked for again
  int amount_ = 0;
  uint16_t serial_ = 0, serialCounter_ = 0;  // the counter goes on across orders, so every QR differs from the one before
  qr::Code code_;
  std::string url_;
  qr::Code scratch_;      // only the network task touches this one
  char failure_[40] = "";
};

}  // namespace pay
