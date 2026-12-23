// The firmware's payment client (the real code, not a copy) talking to a real backend from the
// computer, for the contract test in backend/internal/contract. It prints what happens, one line per
// event, and the Go test checks the server's side of it.
//
//   harness <base-url> <device-key> <ledger-file> <scenario>
//
//   journey      show the QR, wait to be paid, claim, repeat the claim on the wire (same key, other
//                key), report the fill. Prints ORDER, GRANTED, REPLAY, OTHER, DONE.
//   crash-open   show the QR, then lose power. Leaves the order in the ledger file.
//   crash-paid   show the QR, wait for the payment, then lose power before the claim.
//   crash-claimed  the payment is used (claim granted), then power is lost before any water.
//   recover      start again from the ledger file alone, as a board does after a power cut.
//
// The ledger file stands in for the board's flash: it is the only thing that survives a "power cut".
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <string>

#include "payclient.h"

static uint32_t nowMs() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return static_cast<uint32_t>(t.tv_sec * 1000u + t.tv_nsec / 1000000u);
}

static void say(const char *fmt, const char *a = "", const char *b = "") {
  printf(fmt, a, b);
  printf("\n");
  fflush(stdout);
}

// HTTP through curl: the wire format is what is being tested, not the TLS stack.
struct Curl : pay::Http {
  std::string base, key;
  pay::Reply send(const char *method, const char *path, const char *body, const char *idem) override {
    std::string cmd = "curl -s -m 12 -X " + std::string(method) + " -H 'X-Device-Key: " + key + "' -H 'Content-Type: application/json'";
    if (idem && *idem) cmd += " -H 'Idempotency-Key: " + std::string(idem) + "'";
    if (body) cmd += " --data-binary '" + std::string(body) + "'";
    cmd += " -w '\\n%{http_code}' '" + base + path + "'";
    FILE *p = popen(cmd.c_str(), "r");
    std::string out;
    char buf[1024];
    size_t n;
    while (p && (n = fread(buf, 1, sizeof(buf), p)) > 0) out.append(buf, n);
    if (p) pclose(p);
    pay::Reply r;
    const size_t at = out.rfind('\n');
    if (at == std::string::npos) return r;
    r.status = atoi(out.c_str() + at + 1);
    if (r.status == 0) r.status = -1;
    r.body = out.substr(0, at);
    return r;
  }
};

struct FileLedger : pay::Ledger {
  std::string path;
  bool load(pay::Record &out) override {
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) return false;
    pay::Record r;
    const bool ok = fread(&r, sizeof(r), 1, f) == 1;
    fclose(f);
    if (!ok || r.stage == pay::Record::None) return false;
    out = r;
    return true;
  }
  void save(const pay::Record &r) override {
    FILE *f = fopen(path.c_str(), "wb");
    if (!f) return;
    fwrite(&r, sizeof(r), 1, f);
    fclose(f);
  }
  void clear() override { remove(path.c_str()); }
};

static void newKey(char *out, size_t size) {
  snprintf(out, size, "contract-%08x%08x", static_cast<unsigned>(rand()), static_cast<unsigned>(rand()));
}

int main(int argc, char **argv) {
  if (argc != 5) return 2;
  Curl http;
  http.base = argv[1];
  http.key = argv[2];
  FileLedger flash;
  flash.path = argv[3];
  const std::string scenario = argv[4];
  srand(static_cast<unsigned>(time(nullptr)) ^ static_cast<unsigned>(getpid()));

  pay::Client c(http, nowMs, [](int level, const char *m) { printf("LOG %d %s\n", level, m); fflush(stdout); }, newKey);
  c.useLedger(&flash);  // a leftover order is dealt with first
  const uint32_t start = nowMs();
  auto run = [&](uint32_t ms) {
    for (const uint32_t until = nowMs() + ms; nowMs() < until;) {
      c.step();
      usleep(50000);
    }
  };

  if (scenario == "recover") {
    run(8000);
    say("RECOVERED");
    return 0;
  }

  c.begin();
  std::string id;
  bool claimed = false, shown = false;
  while (nowMs() - start < 120000) {
    c.step();
    const auto phase = c.phase();
    if (phase == txsim::Payer::Phase::Waiting && !shown) {
      shown = true;
      pay::Record r;
      if (flash.load(r)) id = r.id;
      say("ORDER %s", id.c_str());
      if (scenario == "crash-open") _exit(0);  // power cut: no cancel, no clean up
    }
    if (phase == txsim::Payer::Phase::Paid) {
      if (scenario == "crash-paid") {
        say("PAID");
        _exit(0);
      }
      if (!claimed) {
        claimed = true;
        c.claim();
      }
    }
    if (claimed && c.claimState() == txsim::Payer::Claim::Granted) {
      if (scenario == "crash-claimed") {
        say("GRANTED");
        _exit(0);
      }
      break;
    }
    if (phase == txsim::Payer::Phase::Expired || phase == txsim::Payer::Phase::Failed) {
      say("ENDED %s", c.failure());
      return 1;
    }
    usleep(50000);
  }
  if (!claimed || c.claimState() != txsim::Payer::Claim::Granted) {
    say("TIMEOUT");
    return 1;
  }
  say("GRANTED");

  // On the wire: the same claim again with the key the board wrote down must give the same success, any
  // other key must be refused.
  pay::Record r;
  if (!flash.load(r) || r.stage != pay::Record::Claimed) {
    say("NOLEDGER");
    return 1;
  }
  const std::string path = "/v1/orders/" + id + "/claim";
  const pay::Reply same = http.send("POST", path.c_str(), nullptr, r.key);
  const pay::Reply other = http.send("POST", path.c_str(), nullptr, "another-claim-key");
  const pay::Reply none = http.send("POST", path.c_str(), nullptr, nullptr);
  printf("REPLAY %d\nOTHER %d\nNONE %d\n", same.status, other.status, none.status);
  fflush(stdout);

  c.finish(true);
  run(4000);
  say("DONE");
  return 0;
}
