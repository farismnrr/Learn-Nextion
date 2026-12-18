// A simulated water-fill transaction: the 13 states of the dispenser's flow, driven by
// time and by commands from the web console. No sensors yet, so the figures (weight,
// water, pump power) are made up by the same rules the real ones will follow. Plain C++,
// so it is tested on the computer (pio test -e native); the real sensors replace it later.
#pragma once
#include <stdint.h>

#include <string>

namespace txsim {

// The order is the flow; the numbers go to the console, which draws one scene per state.
enum class State : uint8_t {
  Home, Payment, Paid, Place, WeighInitial, ReadyFill, Dispensing, WeighFinal, Remove, Reset, Expired, Pause, DeviceError
};
constexpr int STATES = 13;
enum class Channel : uint8_t { Hot, Normal, Cold };

class Machine {
public:
  using Log = void (*)(int level, const char *message);  // 0 info, 1 warn, 2 error
  explicit Machine(Log log) : log_(log) {}

  void tick(uint32_t now);                          // call often with the uptime in ms
  bool command(const char *name, uint32_t now);     // start cancel pause resume end expire fault; false if not allowed now
  bool setChannel(const char *name);                // panas normal dingin, only while idle
  bool setTarget(int ml);                           // 300 500 750, only while idle
  State state() const { return state_; }
  std::string json() const;

private:
  void enter(State next, uint32_t now);
  void note(int level, const std::string &message) const;

  Log log_;
  State state_ = State::Home;
  Channel channel_ = Channel::Normal;
  int target_ = 300;
  int step_ = 0;               // the step of the flow that is active, 1 to 7; 0 idle, 8 all done
  bool tumbler_ = false;       // the IR sensor sees one
  float water_ = 0;            // ml dispensed
  uint32_t entered_ = 0, last_ = 0;
};

}  // namespace txsim
