// A simulated water-fill transaction: the 13 states of the dispenser's flow, driven by
// time and by commands from the web console. No sensors yet, so the figures (weight,
// water, pump power) are made up by the same rules the real ones will follow. Plain C++,
// so it is tested on the computer (pio test -e native); the real sensors replace it later.
#pragma once
#include <stdint.h>

#include <stddef.h>

#include <string>

#include "qrcode.h"

namespace txsim {

// The order is the flow; the numbers go to the console, which draws one scene per state.
enum class State : uint8_t {
  Home, Payment, Paid, Place, WeighInitial, ReadyFill, Dispensing, WeighFinal, Remove, Reset, Expired, Pause, DeviceError
};
constexpr int STATES = 13;
enum class Channel : uint8_t { Hot, Normal, Cold };
constexpr size_t JSON_MAX = 1024;  // room for GET /tx with every text at its longest
constexpr int TUMBLER_ML = 500;  // the one tumbler: its fill, in ml

// How the machine talks to the payment server. The firmware's implementation does the network calls
// on a task of its own, so every method here answers at once. Without one the machine plays the
// customer's payment itself (the simulation).
class Payer {
public:
  enum class Phase : uint8_t { Idle, Connecting, Waiting, Paid, Expired, Failed };
  enum class Claim : uint8_t { None, Pending, Granted, Refused };
  virtual void begin() = 0;           // a customer started: make a QR to pay
  virtual Phase phase() = 0;
  virtual int secondsLeft() = 0;      // until the QR can no longer be paid
  virtual int amount() = 0;           // rupiah, as the server priced it; 0 until known
  virtual uint16_t qrSerial() = 0;    // 0 until there is a QR; changes with every order
  virtual bool qr(qr::Code &out) = 0; // a copy of the QR to draw
  virtual std::string qrUrl() = 0;    // the address of Midtrans' picture of it (the sandbox simulator wants that); empty if none
  virtual void cancel() = 0;          // the customer gave up or it is over; a paid order is left for a refund
  virtual void claim() = 0;           // about to pour: use the payment, once
  virtual Claim claimState() = 0;
  virtual void finish(bool completed) = 0;  // the fill is over: tell the server whether the water ran and was taken
  virtual const char *failure() = 0;  // why the phase is Failed, short

protected:
  ~Payer() = default;  // never deleted through the interface
};

// What the display and the console show at this moment. The Nextion screens are laid out from
// label / head / detail / body / body2 (the V7 design's texts), the console draws the same ones
// on the dispenser's small screen, so the two cannot disagree.
struct Snapshot {
  State state;
  Channel channel;
  const char *key, *art, *label, *head, *detail;
  const char *payment, *valve, *action, *command, *alt, *altCommand;
  char body[40], body2[24];  // the payment screen's carry the price and the choice (plain ASCII: the display's font is Latin-1)
  char value[12];  // the big figure of the "done" screen
  int step, water, percent, pwm, gross;
  bool ir;
  bool live;           // a payment server is attached: the QR is a real one
  uint16_t qrSerial;   // which QR the display should show; 0 none yet
  int qrLeft;          // seconds the QR can still be paid
};

class Machine {
public:
  using Log = void (*)(int level, const char *message);  // 0 info, 1 warn, 2 error
  explicit Machine(Log log) : log_(log) {}

  void attach(Payer *payer) { payer_ = payer; }     // real payments instead of the simulated one
  bool qr(qr::Code &out) const { return payer_ && payer_->qr(out); }
  std::string qrUrl() const { return payer_ ? payer_->qrUrl() : std::string(); }
  void tick(uint32_t now);                          // call often with the uptime in ms
  bool command(const char *name, uint32_t now);     // start cancel pause resume end expire fault; false if not allowed now
  bool setChannel(const char *name);                // panas normal dingin, only while idle
  State state() const { return state_; }
  Snapshot snapshot() const;
  size_t json(char *out, size_t size) const;  // what GET /tx answers; never longer than `size`
  std::string json() const;                   // the same, for tests

private:
  void enter(State next, uint32_t now);
  void fault(const char *why, uint32_t now);      // device error with a reason on the screen
  void watchPayment(uint32_t now);
  bool claimed(uint32_t now);                       // true once the payment is used up and pouring may start
  void note(int level, const std::string &message) const;

  Log log_;
  State state_ = State::Home;
  Channel channel_ = Channel::Normal;
  int step_ = 0;               // the step of the flow that is active, 1 to 7; 0 idle, 8 all done
  bool tumbler_ = false;       // the IR sensor sees one
  float water_ = 0;            // ml dispensed
  uint32_t entered_ = 0, last_ = 0;
  Payer *payer_ = nullptr;
  bool claiming_ = false;
  bool claimedOrder_ = false, reachedRemove_ = false;  // a payment was used up; the fill got as far as taking the tumbler
  char why_[40] = "";          // what went wrong, shown on the device-error screen
};

}  // namespace txsim
