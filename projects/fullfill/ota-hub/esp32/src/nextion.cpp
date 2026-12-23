#include "nextion.h"

#ifndef TEENSY_BRIDGE_BAUD
#define TEENSY_BRIDGE_BAUD 921600
#endif

namespace {
constexpr uint8_t BRIDGE_MAGIC[4] = {0xAA, 0x55, 0xFE, 0xED};
}

void Nextion::begin(int rxPin, int txPin) {
  port_.setRxBufferSize(4096);
  port_.begin(TEENSY_BRIDGE_BAUD, SERIAL_8N1, rxPin, txPin);
  terminate();  // flush whatever the ESP32 boot ROM printed on this line
}

bool Nextion::sendBridgeCmd(uint8_t cmd, uint32_t param, uint8_t expectedAck) {
  port_.flush();
  drain();
  uint8_t pkt[9] = {
      BRIDGE_MAGIC[0], BRIDGE_MAGIC[1], BRIDGE_MAGIC[2], BRIDGE_MAGIC[3],
      cmd,
      static_cast<uint8_t>(param & 0xFF),
      static_cast<uint8_t>((param >> 8) & 0xFF),
      static_cast<uint8_t>((param >> 16) & 0xFF),
      static_cast<uint8_t>((param >> 24) & 0xFF),
  };
  port_.write(pkt, sizeof(pkt));
  port_.flush();

  uint8_t match = 0;
  const uint32_t start = millis();
  while (millis() - start < 500) {
    if (port_.available()) {
      const uint8_t b = static_cast<uint8_t>(port_.read());
      if (match < 4) {
        if (b == BRIDGE_MAGIC[match]) match++;
        else match = (b == BRIDGE_MAGIC[0]) ? 1 : 0;
      } else {
        if (b == expectedAck) return true;
        match = 0;
      }
    } else {
      delay(1);
    }
  }
  return false;
}

bool Nextion::pingTeensy(String &versionOut) {
  port_.flush();
  drain();
  uint8_t pkt[5] = {BRIDGE_MAGIC[0], BRIDGE_MAGIC[1], BRIDGE_MAGIC[2], BRIDGE_MAGIC[3], 0x04};
  port_.write(pkt, sizeof(pkt));
  port_.flush();

  String reply;
  const uint32_t start = millis();
  while (millis() - start < 500) {
    while (port_.available()) {
      const char c = static_cast<char>(port_.read());
      if (c == '\n') {
        reply.trim();
        if (reply.startsWith("OK:TEENSY:")) {
          versionOut = reply.substring(10);
          return true;
        }
        reply = "";
      } else if (c != '\r') {
        reply += c;
      }
    }
    delay(1);
  }
  return false;
}

void Nextion::setBaud(uint32_t baud) {
  sendBridgeCmd(0x01, baud, 0x81);
  baud_ = baud;
}

void Nextion::terminate() {
  const uint8_t end[3] = {0xFF, 0xFF, 0xFF};
  port_.write(end, 3);
}

void Nextion::drain() {
  while (port_.available()) port_.read();
}

bool Nextion::detect() {
  bulk_ = false;
  static const uint32_t rates[] = {9600, 115200, 512000, 921600, 57600, 38400, 19200, 230400, 256000};
  model_ = "";
  for (uint32_t rate : rates) {
    setBaud(rate);
    terminate();
    port_.print("DRAKJHSUYDGBNCJHGJKSHBDN");
    terminate();
    port_.print("connect");
    terminate();
    port_.flush();

    String reply;
    const uint32_t start = millis();
    while (millis() - start < 350) {
      while (port_.available()) reply += static_cast<char>(port_.read());
      const int at = reply.indexOf("comok");
      if (at >= 0 && reply.indexOf("\xff\xff\xff", at) >= 0) {
        // comok <touch>,<reserved>,<model>,...
        int first = reply.indexOf(',', at);
        int second = reply.indexOf(',', first + 1);
        int third = reply.indexOf(',', second + 1);
        model_ = third > second ? reply.substring(second + 1, third) : String("unknown");
        readTheme();
        return true;
      }
      delay(1);
    }
  }
  setBaud(9600);
  return false;
}

// The HMI keeps the light/dark choice in its variable `light`. Older HMIs have none: dark.
void Nextion::readTheme() {
  delay(20);
  drain();
  port_.print("get light");
  terminate();
  port_.flush();
  String reply;
  const uint32_t start = millis();
  while (millis() - start < 200) {
    while (port_.available()) reply += static_cast<char>(port_.read());
    const int at = reply.indexOf('q');  // 0x71: numeric reply, 4 bytes little-endian
    if (at >= 0 && reply.length() >= static_cast<unsigned>(at) + 8) {
      light_ = reply[at + 1] == 1;
      return;
    }
    delay(1);
  }
  light_ = false;
}

void Nextion::bulk(bool on) {
  if (uploading_ || on == bulk_ || !connected()) return;
  bulk_ = on;
  cmd(on ? "baud=115200" : "baud=9600");
  setBaud(on ? 115200 : 9600);
  delay(30);  // the display takes the new rate after the command
  drain();
}

void Nextion::cmd(const char *command) {
  if (uploading_) return;
  port_.print(command);
  terminate();
}

void Nextion::text(const char *object, const char *value) {
  if (uploading_) return;
  port_.print(object);
  port_.print(".txt=\"");
  port_.print(value);
  port_.print("\"");
  terminate();
}

void Nextion::num(const char *attribute, long value) {
  if (uploading_) return;
  char digits[16];
  snprintf(digits, sizeof(digits), "%ld", value);
  port_.print(attribute);
  port_.print("=");
  port_.print(digits);
  terminate();
}

int Nextion::pollButton() {
  // The HMI buttons send '0' or '1' followed by LF. Anything else is a display return code.
  while (port_.available()) {
    const char c = static_cast<char>(port_.read());
    if (c == '\n') {
      if (line_.endsWith("L") || line_.endsWith("D")) {
        light_ = line_.endsWith("L");
        line_ = "";
        return 2;
      }
      const int result = line_.endsWith("0") ? 0 : line_.endsWith("1") ? 1 : -1;
      line_ = "";
      if (result >= 0) return result;
    } else {
      line_ += c;
      if (line_.length() > 64) line_ = "";
    }
  }
  return -1;
}

int Nextion::waitByte(uint32_t timeoutMs) {
  const uint32_t start = millis();
  while (millis() - start < timeoutMs) {
    if (port_.available()) return port_.read();
    delay(1);
  }
  return -1;
}

bool Nextion::fail(const String &message) {
  if (error_.length() == 0) error_ = message;
  uploading_ = false;
  model_ = "";  // baud is unknown now; loop() detects the display again
  return false;
}

bool Nextion::startUpload(size_t size, uint32_t uploadBaud) {
  error_ = "";
  uploading_ = false;
  if (size == 0) return fail("empty file");
  if (!detect()) return fail("display not responding, check wiring and power");

  drain();
  port_.printf("whmi-wris %u,%lu,1", static_cast<unsigned>(size), static_cast<unsigned long>(uploadBaud));
  terminate();
  port_.flush();
  delay(50);

  if (!sendBridgeCmd(0x02, uploadBaud, 0x82)) {
    return fail("Teensy bridge did not enter TFT passthrough");
  }

  int b;
  do {
    b = waitByte(5000);
  } while (b >= 0 && b != 0x05);
  if (b != 0x05) {
    delay(3600);  // allow Teensy bridge to exit passthrough idle timeout
    setBaud(9600);
    return fail("no ACK for upload start, try baud 115200 (power-cycle the display first)");
  }

  total_ = size;
  position_ = fill_ = skipUntil_ = 0;
  uploading_ = true;
  return true;
}

bool Nextion::sendChunk() {
  port_.write(chunk_, fill_);
  port_.flush();
  fill_ = 0;

  int b;
  do {
    b = waitByte(5000);
  } while (b >= 0 && b != 0x05 && b != 0x08);
  if (b < 0) return fail("display stopped answering at byte " + String(position_) + ", power-cycle it and retry");

  if (b == 0x08) {  // the display already has the data up to this offset
    uint32_t offset = 0;
    for (int i = 0; i < 4; i++) {
      const int part = waitByte(1000);
      if (part < 0) return fail("incomplete skip offset from display");
      offset |= static_cast<uint32_t>(part) << (8 * i);
    }
    if (offset > position_) skipUntil_ = offset;
  }
  return true;
}

bool Nextion::writeUpload(const uint8_t *data, size_t length) {
  if (!uploading_) return false;
  while (length > 0 && position_ < total_) {
    if (position_ < skipUntil_) {
      const size_t n = min(length, skipUntil_ - position_);
      position_ += n;
      data += n;
      length -= n;
      continue;
    }
    const size_t n = min(min(length, CHUNK - fill_), total_ - position_);
    memcpy(chunk_ + fill_, data, n);
    fill_ += n;
    position_ += n;
    data += n;
    length -= n;
    if ((fill_ == CHUNK || position_ == total_) && !sendChunk()) return false;
  }
  return true;
}

bool Nextion::finishUpload() {
  if (!uploading_) return false;
  if (position_ < total_) return fail("file ended early, power-cycle the display and retry");
  uploading_ = false;
  delay(3800);  // wait for Teensy passthrough idle exit (3.5s) and Nextion reboot
  detect();
  return true;
}
