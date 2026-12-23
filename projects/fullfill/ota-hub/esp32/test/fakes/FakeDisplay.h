// A Nextion on the other end of the fake UART.
#pragma once
#include <string>

#include "Arduino.h"

struct FakeDisplay {
  bool present = true;
  uint32_t baud = 9600;
  std::string model = "NX8048P050_011R";
  std::string comok;       // overrides the whole reply to "connect"
  int light = 0;           // answer to "get light"; -1 for an HMI without it
  std::string lightReply;  // overrides the whole reply to "get light"
  std::string ack = "\x05";  // answer to whmi-wris; empty for none
  std::deque<std::string> chunkReplies;  // one per chunk; empty means 0x05
  bool uploading = false;
  size_t expected = 0;  // size announced by whmi-wris
  std::string received;  // the file as the display got it
  std::string log;       // every command

  void attach() {
    fake::uart->onWrite = [this](const std::string &bytes) { onWrite(bytes); };
  }

  void onWrite(const std::string &bytes) {
    if (uploading) {
      received += bytes;
      if (received.size() >= expected) uploading = false;  // the display reboots
      if (chunkReplies.empty()) fake::uart->receive("\x05");
      else {
        fake::uart->receive(chunkReplies.front());
        chunkReplies.pop_front();
      }
      return;
    }
    log += bytes;
    if (!present || fake::uart->baud != baud || bytes != "\xff\xff\xff") return;
    if (ends("connect\xff\xff\xff")) {
      fake::uart->receive(comok.empty() ? "comok 1,101," + model + ",52,61488,D264B8204F0E1828,16777216\xff\xff\xff" : comok);
    } else if (ends("get light\xff\xff\xff") && !lightReply.empty()) {
      fake::uart->receive(lightReply);
    } else if (ends("get light\xff\xff\xff") && light >= 0) {
      const char reply[] = {'q', static_cast<char>(light), 0, 0, 0, '\xff', '\xff', '\xff'};
      fake::uart->receive(std::string(reply, sizeof(reply)));
    } else if (ends(",1\xff\xff\xff") && log.rfind("whmi-wris ") != std::string::npos) {
      expected = atol(log.c_str() + log.rfind("whmi-wris ") + 10);
      uploading = !ack.empty();
      fake::uart->receive(ack);
    }
  }

  bool ends(const std::string &tail) const {
    return log.size() >= tail.size() && log.compare(log.size() - tail.size(), tail.size(), tail) == 0;
  }
};
