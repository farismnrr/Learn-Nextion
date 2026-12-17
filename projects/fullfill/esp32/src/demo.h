// Demo screens (no sensors yet), sent with the names and values FullFIll_Teensy uses.
#pragma once
#include <Arduino.h>

#include "nextion.h"

enum class Screen { Ready, Quota, Fill, Confirm, Offline, Weighing, Done };

class Demo {
public:
  explicit Demo(Nextion &display) : nextion_(display) {}

  void show(Screen next);
  void redraw() { show(screen_); }
  void tick();                        // animations and the automatic tour
  void drawReady();                   // live parts of the ready screen
  bool select(const String &name);    // "auto" or a screen name; false if unknown
  void pressed(bool yes);             // a Ya / Tidak button on the display
  void themeReloaded();               // the display reloaded its ready page itself
  const char *modeName() const;       // "auto" or the screen shown
  const String &lastButton() const { return lastButton_; }

private:
  void header();
  void messages(int picture, const char *first, const char *second, const char *third);

  Nextion &nextion_;
  Screen screen_ = Screen::Ready;
  bool auto_ = true;
  uint32_t since_ = 0, lastTick_ = 0;
  int fillPercent_ = 0;
  String lastButton_;
};
