// Minimal Nextion driver: commands, button events and TFT upload (protocol v1.2)
// routed through the Teensy 4.1 UART bridge (ESP32 GPIO17/18 <-> Teensy Serial2 @ 921600).
#pragma once
#include <Arduino.h>

class Nextion {
public:
  void begin(int rxPin, int txPin);
  bool detect();  // finds the display's baud rate and model
  bool connected() const { return model_.length() > 0; }
  const String &model() const { return model_; }
  uint32_t baud() const { return baud_; }

  HardwareSerial &port() { return port_; }
  bool pingTeensy(String &versionOut);

  void cmd(const char *command);
  void cmd(const String &command) { cmd(command.c_str()); }
  void text(const char *object, const char *value);  // object.txt="value"; sent piece by piece, nothing is built on the heap
  void num(const char *attribute, long value);
  int pollButton();  // 0 = Tidak, 1 = Ya, 2 = theme switched, -1 = nothing
  // Picture ID for the theme the display is in: the light twins sit LIGHT_PICTURES IDs up.
  static constexpr int LIGHT_PICTURES = 46;  // build_hmi.py: the number of dark pictures
  int art(int darkId) const { return light_ ? darkId + LIGHT_PICTURES : darkId; }
  bool light() const { return light_; }
  // Many commands in a row (a QR code is some hundreds of rectangles): runs the line at 115200 baud
  // for the time being, not saved by the display, so a reset in between leaves it at 9600 as ever.
  void bulk(bool on);

  // TFT upload, fed with the file in order, in pieces of any size.
  bool startUpload(size_t size, uint32_t uploadBaud);
  bool writeUpload(const uint8_t *data, size_t length);
  bool finishUpload();
  void abortUpload() { fail("upload interrupted, power-cycle the display and retry"); }
  const String &error() const { return error_; }

private:
  static constexpr size_t CHUNK = 4096;

  void setBaud(uint32_t baud);
  bool sendBridgeCmd(uint8_t cmd, uint32_t param, uint8_t expectedAck);
  void terminate();
  void drain();
  void readTheme();
  int waitByte(uint32_t timeoutMs);
  bool sendChunk();
  bool fail(const String &message);

  HardwareSerial port_{1};
  uint32_t baud_ = 9600;
  String model_, error_, line_;

  uint8_t chunk_[CHUNK];
  size_t total_ = 0, position_ = 0, fill_ = 0, skipUntil_ = 0;
  bool uploading_ = false;
  bool light_ = false;
  bool bulk_ = false;
};
