#include "payment.h"

#include "config.h"

#ifdef ARDUINO_ARCH_ESP32
#include <HTTPClient.h>
#include <NetworkClientSecure.h>
#include <Preferences.h>

#include "logger.h"
#include "payclient.h"

namespace {

constexpr size_t MAX_BODY = 4096;  // the server's answers are a few hundred bytes

// The HTTPS connection to the backend. The certificate is checked against the Mozilla bundle that
// is part of the core: the chain of the server (Cloudflare) is verified, and there is no way to
// reach this code with checking off. TLS needs the real time to check dates, so before NTP
// answers there are no requests at all.
class EspHttp : public pay::Http {
public:
  pay::Reply send(const char *method, const char *path, const char *body, const char *idempotencyKey) override {
    if (!online() || time(nullptr) < 1700000000) return {};
    tls_.useBuiltinCACertBundle();
    tls_.setHandshakeTimeout(8);
    http_.setReuse(true);
    http_.setConnectTimeout(6000);
    http_.setTimeout(8000);
    http_.setUserAgent("fullfill-esp32");
    if (!http_.begin(tls_, String(BACKEND_URL) + path)) return {};
    http_.addHeader("X-Device-Key", DEVICE_KEY);
    http_.addHeader("Content-Type", "application/json");
    if (idempotencyKey && *idempotencyKey) http_.addHeader("Idempotency-Key", idempotencyKey);
    const int status = body ? http_.sendRequest(method, reinterpret_cast<uint8_t *>(const_cast<char *>(body)), strlen(body))
                            : http_.sendRequest(method, static_cast<uint8_t *>(nullptr), 0);
    pay::Reply reply;
    reply.status = status;
    if (status > 0 && http_.getSize() <= static_cast<int>(MAX_BODY)) reply.body = http_.getString().c_str();
    else if (status > 0) reply.status = -1;  // an answer of that size is not from our server
    http_.end();
    return reply;
  }

private:
  NetworkClientSecure tls_;
  HTTPClient http_;
};

// What the board remembers about the order in flight, in the flash (NVS), so a power cut between two
// steps of a payment is found and tidied up at the next boot. A handful of writes per customer, far
// below what the flash lasts for.
class NvsLedger : public pay::Ledger {
public:
  bool load(pay::Record &out) override {
    Preferences prefs;
    if (!prefs.begin("pay", true)) return false;
    pay::Record r;
    const bool ok = prefs.getBytesLength("order") == sizeof(r) && prefs.getBytes("order", &r, sizeof(r)) == sizeof(r);
    prefs.end();
    if (!ok) return false;
    r.id[sizeof(r.id) - 1] = r.key[sizeof(r.key) - 1] = 0;  // never trust flash to be terminated
    out = r;
    return true;
  }
  void save(const pay::Record &r) override {
    Preferences prefs;
    if (!prefs.begin("pay", false)) return;
    prefs.putBytes("order", &r, sizeof(r));
    prefs.end();
  }
  void clear() override {
    Preferences prefs;
    if (!prefs.begin("pay", false)) return;
    prefs.remove("order");
    prefs.end();
  }
};

NvsLedger nvsLedger;
EspHttp espHttp;
pay::Client client(
    espHttp, [] { return static_cast<uint32_t>(millis()); },
    [](int level, const char *message) {
      if (level == 2) logger::error("PAY", "%s", message);
      else if (level == 1) logger::warn("PAY", "%s", message);
      else logger::info("PAY", "%s", message);
    },
    // 128 random bits from the hardware generator (it is true random once WiFi is on)
    [](char *out, size_t size) {
      snprintf(out, size, "%08lx%08lx%08lx%08lx", static_cast<unsigned long>(esp_random()), static_cast<unsigned long>(esp_random()),
               static_cast<unsigned long>(esp_random()), static_cast<unsigned long>(esp_random()));
    });

// One task does all the network work, so the screen never waits for a server.
void networkTask(void *) {
  for (;;) {
    if (!client.step()) delay(100);
    else delay(20);
  }
}

}  // namespace

bool startPayment(txsim::Machine &machine) {
  if (!*BACKEND_URL || !*DEVICE_KEY) {
    logger::info("PAY", "Tanpa server pembayaran: transaksi disimulasikan");
    return false;
  }
  if (strncmp(BACKEND_URL, "https://", 8) != 0) {
    logger::error("PAY", "BACKEND_URL harus https://, transaksi tetap disimulasikan");
    return false;
  }
  client.urlAsCode(QR_AS_URL);
  if (QR_AS_URL) logger::warn("PAY", "QR_AS_URL aktif: QR berisi alamat gambar, hanya untuk simulasi sandbox");
  client.useLedger(&nvsLedger);  // sorts out what a power cut left behind, before the first customer
  machine.attach(&client);
  xTaskCreate(networkTask, "pay", 12288, nullptr, 1, nullptr);
  logger::info("PAY", "Pembayaran asli aktif: %s", BACKEND_URL);
  return true;
}

#else  // the tests on the computer have no network to talk to

bool startPayment(txsim::Machine &) { return false; }

#endif
