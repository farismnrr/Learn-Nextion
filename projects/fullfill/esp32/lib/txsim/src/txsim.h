// A simulated water-fill transaction: the 13 states of the dispenser's flow, driven by
// time and by commands from the web console. No sensors yet, so the figures (weight,
// water, pump power) are made up by the same rules the real ones will follow. Plain C++,
// so it is tested on the computer (pio test -e native); the real sensors replace it later.
#pragma once
#include <stdint.h>

#include <stddef.h>

#include <string>

namespace txsim {

// The order is the flow; the numbers go to the console, which draws one scene per state.
enum class State : uint8_t {
  Home, Payment, Paid, Place, WeighInitial, ReadyFill, Dispensing, WeighFinal, Remove, Reset, Expired, Pause, DeviceError
};
constexpr int STATES = 13;
enum class Channel : uint8_t { Hot, Normal, Cold };
constexpr size_t JSON_MAX = 1024;  // room for GET /tx with every text at its longest
constexpr int TUMBLER_ML = 500;  // the one tumbler: its fill, in ml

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
};

class Machine {
public:
  using Log = void (*)(int level, const char *message);  // 0 info, 1 warn, 2 error
  explicit Machine(Log log) : log_(log) {}

  void tick(uint32_t now);                          // call often with the uptime in ms
  bool command(const char *name, uint32_t now);     // start cancel pause resume end expire fault; false if not allowed now
  bool setChannel(const char *name);                // panas normal dingin, only while idle
  State state() const { return state_; }
  Snapshot snapshot() const;
  size_t json(char *out, size_t size) const;  // what GET /tx answers; never longer than `size`
  std::string json() const;                   // the same, for tests

private:
  void enter(State next, uint32_t now);
  void note(int level, const std::string &message) const;

  Log log_;
  State state_ = State::Home;
  Channel channel_ = Channel::Normal;
  int step_ = 0;               // the step of the flow that is active, 1 to 7; 0 idle, 8 all done
  bool tumbler_ = false;       // the IR sensor sees one
  float water_ = 0;            // ml dispensed
  uint32_t entered_ = 0, last_ = 0;
};

}  // namespace txsim
