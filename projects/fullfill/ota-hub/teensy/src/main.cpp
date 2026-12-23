#include <Arduino.h>

extern "C" {
#include "FlashTxx.h"
}

// Hardware mapping (matches FullFill Teensy 4.1 pinout):
// - Serial1 (TX1=1, RX1=0) <-> Nextion display
// - Serial2 (RX2=7, TX2=8) <-> ESP32-S3 (GPIO17/GPIO18) at fixed 921600 baud
static constexpr uint32_t ESP32_BAUD = 921600;
static constexpr uint32_t NEXTION_DEFAULT_BAUD = 9600;
static constexpr uint32_t TFT_IDLE_EXIT_MS = 3500;
static constexpr uint32_t TEENSY_OTA_LINE_TIMEOUT_MS = 10000;
static constexpr int LED_PIN = 13;

static uint8_t serial1RxBuf[4096];
static uint8_t serial1TxBuf[4096];
static uint8_t serial2RxBuf[8192];
static uint8_t serial2TxBuf[8192];

static const uint8_t MAGIC[4] = {0xAA, 0x55, 0xFE, 0xED};

enum BridgeMode {
  MODE_BRIDGE,
  MODE_TFT_PASSTHROUGH,
};

static BridgeMode mode = MODE_BRIDGE;
static uint8_t magicMatch = 0;
static uint32_t lastTftActivity = 0;

static bool readExactFromSerial2(uint8_t *dst, size_t len, uint32_t timeoutMs) {
  size_t got = 0;
  uint32_t start = millis();
  while (got < len) {
    if (Serial2.available()) {
      dst[got++] = static_cast<uint8_t>(Serial2.read());
    } else if (millis() - start >= timeoutMs) {
      return false;
    }
  }
  return true;
}

static uint32_t readU32LE(const uint8_t *p) {
  return static_cast<uint32_t>(p[0]) |
         (static_cast<uint32_t>(p[1]) << 8) |
         (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

static void sendMagicReply(uint8_t code) {
  Serial2.write(MAGIC, 4);
  Serial2.write(code);
  Serial2.flush();
}

static int hexNibble(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

static bool hexByte(const char *p, uint8_t &out) {
  int hi = hexNibble(p[0]);
  int lo = hexNibble(p[1]);
  if (hi < 0 || lo < 0) return false;
  out = static_cast<uint8_t>((hi << 4) | lo);
  return true;
}

static void handleTeensyOta() {
  uint32_t bufferAddr = 0;
  uint32_t bufferSize = 0;

  if (firmware_buffer_init(&bufferAddr, &bufferSize) == 0 || bufferSize == 0) {
    Serial.println("[OTA] firmware_buffer_init failed");
    Serial2.print("ERR:NO_BUF\n");
    Serial2.flush();
    return;
  }

  Serial.printf("[OTA] Ready: buffer=0x%08lX size=%lu\n",
                static_cast<unsigned long>(bufferAddr),
                static_cast<unsigned long>(bufferSize));
  Serial2.print("OK:TEENSY_OTA\n");
  Serial2.flush();

  uint32_t baseAddr = 0;
  uint32_t minAddr = 0xFFFFFFFFUL;
  uint32_t maxAddr = 0;
  char line[600];
  size_t lineLen = 0;
  uint32_t lastActivity = millis();
  bool ok = false;

  while (true) {
    if (Serial2.available()) {
      char c = static_cast<char>(Serial2.read());
      lastActivity = millis();

      if (c == '\r') continue;
      if (c == '\n') {
        line[lineLen] = '\0';
        size_t len = lineLen;
        lineLen = 0;

        if (len == 0) continue;
        if (line[0] != ':' || len < 11 || ((len - 1) & 1) != 0) {
          Serial.printf("[OTA] Bad line len=%u\n", static_cast<unsigned>(len));
          Serial2.write(0x15);
          Serial2.flush();
          break;
        }

        uint8_t count = 0, addrHi = 0, addrLo = 0, recType = 0;
        if (!hexByte(&line[1], count) ||
            !hexByte(&line[3], addrHi) ||
            !hexByte(&line[5], addrLo) ||
            !hexByte(&line[7], recType)) {
          Serial2.write(0x15);
          Serial2.flush();
          break;
        }

        if (len != static_cast<size_t>(11 + count * 2)) {
          Serial2.write(0x15);
          Serial2.flush();
          break;
        }

        uint8_t data[256];
        uint8_t sum = count + addrHi + addrLo + recType;
        bool parseOk = true;
        for (uint8_t i = 0; i < count; i++) {
          if (!hexByte(&line[9 + i * 2], data[i])) {
            parseOk = false;
            break;
          }
          sum += data[i];
        }
        uint8_t cksum = 0;
        if (!parseOk || !hexByte(&line[9 + count * 2], cksum) || static_cast<uint8_t>(sum + cksum) != 0) {
          Serial.println("[OTA] Checksum mismatch");
          Serial2.write(0x15);
          Serial2.flush();
          break;
        }

        uint16_t offset = (static_cast<uint16_t>(addrHi) << 8) | addrLo;

        if (recType == 0x00) {
          uint32_t addr = baseAddr + offset;
          if (addr < FLASH_BASE_ADDR || (addr + count) > (FLASH_BASE_ADDR + bufferSize)) {
            Serial.printf("[OTA] Addr out of range: 0x%08lX\n", static_cast<unsigned long>(addr));
            Serial2.write(0x15);
            Serial2.flush();
            break;
          }
          uint32_t dst = bufferAddr + (addr - FLASH_BASE_ADDR);
          if (IN_FLASH(bufferAddr)) {
            if (flash_write_block(dst, reinterpret_cast<char *>(data), count) != 0) {
              Serial.println("[OTA] flash_write_block error");
              Serial2.write(0x15);
              Serial2.flush();
              break;
            }
          } else {
            memcpy(reinterpret_cast<void *>(dst), data, count);
          }
          if (addr < minAddr) minAddr = addr;
          if (addr + count > maxAddr) maxAddr = addr + count;
          Serial2.write(0x06);
          Serial2.flush();
        } else if (recType == 0x01) {
          ok = (maxAddr > minAddr);
          if (ok) {
            Serial.printf("[OTA] EOF ok: %lu bytes\n", static_cast<unsigned long>(maxAddr - minAddr));
            Serial2.write(0x04);
            Serial2.flush();
          } else {
            Serial2.write(0x15);
            Serial2.flush();
          }
          break;
        } else if (recType == 0x02 && count == 2) {
          baseAddr = ((static_cast<uint32_t>(data[0]) << 8) | data[1]) << 4;
          Serial2.write(0x06);
          Serial2.flush();
        } else if (recType == 0x04 && count == 2) {
          baseAddr = ((static_cast<uint32_t>(data[0]) << 8) | data[1]) << 16;
          Serial2.write(0x06);
          Serial2.flush();
        } else {
          // Record types 0x03 / 0x05 (start address)
          Serial2.write(0x06);
          Serial2.flush();
        }
      } else if (lineLen < sizeof(line) - 1) {
        line[lineLen++] = c;
      } else {
        lineLen = 0;
        Serial2.write(0x15);
        Serial2.flush();
        break;
      }
    } else if (millis() - lastActivity >= TEENSY_OTA_LINE_TIMEOUT_MS) {
      Serial.println("[OTA] Timeout waiting for HEX line");
      Serial2.write(0x15);
      Serial2.flush();
      break;
    }
  }

  if (ok) {
    delay(50);
    flash_move(FLASH_BASE_ADDR, bufferAddr, maxAddr - minAddr);
    REBOOT;
  } else {
    firmware_buffer_free(bufferAddr, bufferSize);
  }
}

static void handleEscapeCommand() {
  uint8_t cmd = 0;
  if (!readExactFromSerial2(&cmd, 1, 200)) return;

  if (cmd == 0x01) {
    uint8_t buf[4];
    if (!readExactFromSerial2(buf, 4, 200)) return;
    uint32_t baud = readU32LE(buf);
    Serial1.flush();
    Serial1.begin(baud);
    sendMagicReply(0x81);
    Serial.printf("[BRIDGE] Nextion baud -> %lu\n", static_cast<unsigned long>(baud));
  } else if (cmd == 0x02) {
    uint8_t buf[4];
    if (!readExactFromSerial2(buf, 4, 200)) return;
    uint32_t uploadBaud = readU32LE(buf);
    Serial1.flush();
    Serial1.begin(uploadBaud);
    sendMagicReply(0x82);
    mode = MODE_TFT_PASSTHROUGH;
    lastTftActivity = millis();
    Serial.printf("[BRIDGE] TFT passthrough @ %lu\n", static_cast<unsigned long>(uploadBaud));
  } else if (cmd == 0x03) {
    handleTeensyOta();
  } else if (cmd == 0x04) {
    Serial2.print("OK:TEENSY:ota-hub-1.0\n");
    Serial2.flush();
  }
}

void setup() {
  pinMode(LED_PIN, OUTPUT);
  Serial.begin(115200);

  Serial1.addMemoryForRead(serial1RxBuf, sizeof(serial1RxBuf));
  Serial1.addMemoryForWrite(serial1TxBuf, sizeof(serial1TxBuf));
  Serial1.begin(NEXTION_DEFAULT_BAUD);

  Serial2.addMemoryForRead(serial2RxBuf, sizeof(serial2RxBuf));
  Serial2.addMemoryForWrite(serial2TxBuf, sizeof(serial2TxBuf));
  Serial2.begin(ESP32_BAUD);

  Serial.println("[TEENSY-OTA-HUB] Ready (Serial1=Nextion, Serial2=ESP32@921600)");
}

void loop() {
  static uint32_t lastBlink = 0;
  static bool led = false;
  if (millis() - lastBlink >= 500) {
    lastBlink = millis();
    led = !led;
    digitalWrite(LED_PIN, led);
  }

  if (mode == MODE_TFT_PASSTHROUGH) {
    while (Serial2.available()) {
      Serial1.write(Serial2.read());
      lastTftActivity = millis();
    }
    while (Serial1.available()) {
      Serial2.write(Serial1.read());
    }
    if (millis() - lastTftActivity >= TFT_IDLE_EXIT_MS) {
      mode = MODE_BRIDGE;
      Serial.println("[BRIDGE] TFT passthrough ended (idle)");
    }
    return;
  }

  // Normal bridge mode: ESP32 (Serial2) -> Nextion (Serial1) with 4-byte magic detection
  while (Serial2.available()) {
    uint8_t b = static_cast<uint8_t>(Serial2.read());
    if (b == MAGIC[magicMatch]) {
      magicMatch++;
      if (magicMatch == 4) {
        magicMatch = 0;
        handleEscapeCommand();
        break;
      }
    } else {
      if (magicMatch > 0) {
        Serial1.write(MAGIC, magicMatch);
        magicMatch = 0;
      }
      if (b == MAGIC[0]) {
        magicMatch = 1;
      } else {
        Serial1.write(b);
      }
    }
  }

  // Nextion (Serial1) -> ESP32 (Serial2)
  while (Serial1.available()) {
    Serial2.write(Serial1.read());
  }
}
