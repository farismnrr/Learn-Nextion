// What the Nextion shows: the simulated transaction, one V7 screen per state, with the
// texts of the snapshot (the console draws the same ones on the dispenser's small screen).
#pragma once
#include <Arduino.h>

#include "nextion.h"
#include "txsim.h"

class View {
public:
  explicit View(Nextion &display) : nextion_(display) {}

  // Call often: draws the screen when the state changed, else only what moved. `machine` is where a
  // real payment's QR comes from.
  void sync(const txsim::Snapshot &now, const txsim::Machine *machine = nullptr);
  void redraw() { shown_ = false; }       // draw everything again at the next sync (display came back, theme changed)
  void drawReady();                       // live parts of the ready screen; also the start-up animation

private:
  void show(const txsim::Snapshot &now);
  void header();
  void clock();
  void updateClock();
  void messages(int picture, const char *first, const char *second, const char *third);
  void payment(const txsim::Snapshot &now);
  void drawQr(const qr::Code &code, bool repair);

  Nextion &nextion_;
  bool shown_ = false;
  txsim::State state_ = txsim::State::Home;
  int percent_ = -1;
  int repairRow_ = 0;
  uint16_t qrSerial_ = 0;  // the QR on the payment screen; 0 none
  uint32_t lastTick_ = 0, minute_ = 0;
  // What the ready screen already shows: sending the same text again costs UART time at 9600 baud.
  char day_[32] = "", time_[8] = "", note_[28] = "";
  int wifi_ = -1;
};
