// Failure injection: one fault at a time, at every step of a payment, and what must still be true.
//
// A model of the backend (the same rules as the Go code: one claim wins, the same Idempotency-Key
// replays the same success, a paid order cannot be cancelled) is put under the payment client. One
// customer walks the whole way: QR, pays, claim, fill, report. The test then repeats that walk once for
// every request and every ledger write of it, breaking exactly that one:
//
//   drop request   the request never arrives                       (the server did nothing)
//   drop reply     the server did it, the answer never comes back  (the case that ends in double fills)
//   server error   a 500 instead of doing it
//   crash before   the board loses power just before the request goes out
//   crash after    the board loses power right after the server did it
//   flash lost     the board loses power just before a ledger write (nothing written)
//   flash kept     the board loses power right after a ledger write
//
// After a crash a new client starts from the flash alone. The rules that must hold in every case:
//   1. at most one claim ever wins on the server;
//   2. a client that says "granted" really holds the claim;
//   3. nobody is left in limbo: every order ends up cancelled, expired, finished, or flagged in the log
//      for a human ("PERLU ..."), and the flash is empty;
//   4. a payment that was used up but whose water never ran is flagged;
//   5. without a crash, a lost reply anywhere still ends in a granted claim and a completed fill.
#include <string.h>
#include <unity.h>

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "payclient.h"
#include "txsim.h"

using pay::Client;
using pay::Reply;
using Phase = txsim::Payer::Phase;
using Claim = txsim::Payer::Claim;

static const char *QR = "00020101021226620014COM.GO-JEK.WWW0118936009143123456789";
static const uint32_t PAY_AT = 5000;     // the customer pays this long after the QR shows
static const uint32_t TTL = 300000;      // an unpaid QR lives this long
static const uint32_t LIMIT = 900000;    // how long one scenario is run

enum class Fault { None, DropRequest, DropReply, ServerError, CrashBefore, CrashAfter, FlashLost, FlashKept };

static const char *name(Fault f) {
  static const char *names[] = {"none", "drop request", "drop reply", "server error", "crash before", "crash after", "flash lost", "flash kept"};
  return names[static_cast<int>(f)];
}

struct Order {
  std::string id, status = "pending", key, result;
  uint32_t born = 0;
  int claimWins = 0;
};

// The rig: model server + flash + the board's client, with the fault armed at one step.
struct Rig : pay::Http, pay::Ledger {
  uint32_t now = 100000;
  std::map<std::string, Order> orders;
  int created = 0, requests = 0, saves = 0;
  Fault fault = Fault::None;
  int at = 0;                       // which request (or which write) breaks
  bool crashed = false;             // power is gone: the old client does nothing any more
  bool crashedEver = false;
  pay::Record flash;
  std::vector<std::string> logs;
  std::unique_ptr<Client> client;
  int keys = 0;
  bool pouredWithoutClaim = false;
  std::vector<std::string> trace;   // every request that reached the board's HTTP layer, "METHOD path"

  // ── the model backend ──────────────────────────────────────────────────────
  void expire() {
    for (auto &kv : orders)
      if (kv.second.status == "pending" && now - kv.second.born >= TTL) kv.second.status = "expired";
  }
  static std::string view(const Order &o, uint32_t left) {
    return "{\"id\":\"" + o.id + "\",\"status\":\"" + o.status + "\",\"amount\":2000,\"currency\":\"IDR\",\"qr_string\":\"" + QR +
           "\",\"qr_url\":\"https://x.example/" + o.id + ".png\",\"expires_in\":" + std::to_string(left / 1000) + "}";
  }
  Reply serve(const std::string &method, const std::string &path, const char *body, const char *key) {
    expire();
    if (method == "POST" && path == "/v1/orders") {
      for (auto &kv : orders)
        if (kv.second.status == "pending") return {201, view(kv.second, TTL - (now - kv.second.born))};  // a retry gets the same order
      Order o;
      o.id = "ff-" + std::to_string(++created);
      o.born = now;
      orders[o.id] = o;
      return {201, view(o, TTL)};
    }
    const std::string prefix = "/v1/orders/";
    if (path.compare(0, prefix.size(), prefix) != 0) return {404, "{}"};
    std::string rest = path.substr(prefix.size()), action;
    const size_t slash = rest.find('/');
    if (slash != std::string::npos) {
      action = rest.substr(slash + 1);
      rest = rest.substr(0, slash);
    }
    auto it = orders.find(rest);
    if (it == orders.end()) return {404, "{\"error\":\"not_found\"}"};
    Order &o = it->second;
    if (method == "GET" && action.empty()) return {200, view(o, o.status == "pending" ? TTL - (now - o.born) : 0)};
    if (action == "cancel") {
      if (o.status == "pending") o.status = "canceled";
      if (o.status == "canceled" || o.status == "expired") return {200, view(o, 0)};
      return {409, "{\"error\":\"cannot_cancel\"}"};
    }
    if (action == "claim") {
      if (o.status == "paid") {
        o.status = "claimed";
        o.key = key ? key : "";
        o.claimWins++;
        return {200, view(o, 0)};
      }
      if (o.status == "claimed" && key && *key && o.key == key) return {200, view(o, 0)};  // the replay
      return {409, o.status == "claimed" ? "{\"error\":\"already_claimed\"}" : "{\"error\":\"not_paid\"}"};
    }
    if (action == "finish") {
      const std::string b = body ? body : "";
      const std::string result = b.find("completed") != std::string::npos ? "completed" : "interrupted";
      if (o.status != "claimed") return {409, "{\"error\":\"not_claimed\"}"};
      if (!o.result.empty() && o.result != result) return {409, "{\"error\":\"already_ended\"}"};
      o.result = result;
      return {200, view(o, 0)};
    }
    return {404, "{}"};
  }

  // ── Http: where the faults happen ──────────────────────────────────────────
  Reply send(const char *method, const char *path, const char *body, const char *key) override {
    if (crashed) return {};  // the board is off
    const int n = ++requests;
    trace.push_back(std::string(method) + " " + path);
    const bool mine = n == at;
    if (mine && fault == Fault::DropRequest) return {};
    if (mine && fault == Fault::ServerError) return {500, "{}"};
    if (mine && fault == Fault::CrashBefore) {
      crashed = crashedEver = true;
      return {};
    }
    Reply r = serve(method, path, body, key);
    if (mine && fault == Fault::DropReply) return {};
    if (mine && fault == Fault::CrashAfter) {
      crashed = crashedEver = true;
      return {};
    }
    return r;
  }

  // ── Ledger: the flash ──────────────────────────────────────────────────────
  bool load(pay::Record &out) override {
    if (flash.stage == pay::Record::None) return false;
    out = flash;
    return true;
  }
  void save(const pay::Record &r) override {
    if (crashed) return;
    const int n = ++saves;
    if (n == at && fault == Fault::FlashLost) {
      crashed = crashedEver = true;
      return;
    }
    flash = r;
    if (n == at && fault == Fault::FlashKept) crashed = crashedEver = true;
  }
  void clear() override {
    if (crashed) return;
    flash = pay::Record();
  }
};

static Rig *rig;

static uint32_t clockNow() { return rig->now; }
static void logTo(int level, const char *m) { rig->logs.push_back(std::string(level == 2 ? "E " : level == 1 ? "W " : "I ") + m); }
static void nextKey(char *out, size_t size) { snprintf(out, size, "key-%08d", ++rig->keys); }

static void startClient(Rig &r) {
  r.crashed = false;
  r.client.reset(new Client(r, clockNow, logTo, nextKey));
  r.client->useLedger(&r);
}

static bool flagged(const Rig &r, const std::string &id) {
  for (const auto &l : r.logs)
    if (l.find("PERLU") != std::string::npos && l.find(id) != std::string::npos) return true;
  return false;
}

struct Outcome {
  bool granted = false, finishedSent = false;
};

// One customer, from the first QR to the end of the fill, with the armed fault. `crashes` is how many
// times the board lost power.
static Outcome walk(Rig &r) {
  rig = &r;
  startClient(r);
  r.client->begin();
  Outcome out;
  bool paid = false, claimed = false, finished = false;
  const uint32_t start = r.now;
  bool customerHere = true;  // the customer stays only as long as this boot does
  while (r.now - start < LIMIT) {
    r.now += 50;
    r.client->step();
    if (r.crashed) {  // power is back: only the flash is left
      startClient(r);
      customerHere = false;
    }
    if (customerHere) {
      const Phase ph = r.client->phase();
      if (ph == Phase::Paid && !claimed) {
        claimed = true;
        r.client->claim();
      }
      if (claimed && !finished && r.client->claimState() == Claim::Granted) {
        out.granted = true;
        // rule 2: a granted claim is really held on the server
        bool held = false;
        for (const auto &kv : r.orders) held |= kv.second.status == "claimed" && kv.second.claimWins == 1;
        if (!held) r.pouredWithoutClaim = true;
        finished = out.finishedSent = true;
        r.client->finish(true);
      }
    }
    // the customer pays on the phone, whatever happens to the board: the QR is the order's, not the board's
    if (!paid)
      for (auto &kv : r.orders)
        if (kv.second.status == "pending" && r.now - kv.second.born >= PAY_AT) {
          kv.second.status = "paid";
          paid = true;
        }
  }
  r.expire();
  return out;
}

// The rules that must hold at the end of any scenario.
// `gap`: the board never learned of the order (see the test of the server report below).
static void check(Rig &r, const Outcome &out, const std::string &what, bool gap = false) {
  const char *w = what.c_str();
  TEST_ASSERT_FALSE_MESSAGE(r.pouredWithoutClaim, w);
  for (const auto &kv : r.orders) {
    const Order &o = kv.second;
    TEST_ASSERT_TRUE_MESSAGE(o.claimWins <= 1, w);  // rule 1
    if (o.status == "pending") TEST_FAIL_MESSAGE(w);  // nothing is left open
    if (o.status == "paid") TEST_ASSERT_TRUE_MESSAGE(flagged(r, o.id) || gap, w);  // a paid order is never silent
    if (o.status == "claimed") {
      TEST_ASSERT_TRUE_MESSAGE(!o.result.empty(), w);                         // rule 3: reported, one way or the other
      if (o.result == "interrupted") TEST_ASSERT_TRUE_MESSAGE(flagged(r, o.id), w);  // rule 4
    }
  }
  TEST_ASSERT_EQUAL_MESSAGE(pay::Record::None, r.flash.stage, w);  // rule 3: nothing left to tidy up
  if (!r.crashedEver) {                                          // rule 5
    TEST_ASSERT_TRUE_MESSAGE(out.granted, w);
    TEST_ASSERT_EQUAL_STRING_MESSAGE("completed", r.orders.begin()->second.result.c_str(), w);
  }
}

static Outcome scenario(Rig &r, Fault f, int at) {
  r.fault = f;
  r.at = at;
  return walk(r);
}

// How many requests and ledger writes one clean walk makes.
static void measure(int &requests, int &saves) {
  Rig r;
  const Outcome out = scenario(r, Fault::None, 0);
  check(r, out, "clean walk");
  TEST_ASSERT_EQUAL(1, (int)r.orders.size());
  TEST_ASSERT_EQUAL_STRING("claimed", r.orders.begin()->second.status.c_str());
  requests = r.requests;
  saves = r.saves;
}

// ── the real Machine on top of the real client ──────────────────────────────

using txsim::Machine;
using txsim::State;

static void machineLog(int, const char *) {}

// The machine, the client and the customer, all moving together: a tick of the machine and a step of the
// network task every 50 ms, and the customer paying a QR that has been up for PAY_AT.
static void advance(Rig &r, Machine &m, uint32_t ms) {
  for (uint32_t passed = 0; passed < ms; passed += 50) {
    r.now += 50;
    r.client->step();
    m.tick(r.now);
    for (auto &kv : r.orders)
      if (kv.second.status == "pending" && r.now - kv.second.born >= PAY_AT) kv.second.status = "paid";
  }
}
static bool until(Rig &r, Machine &m, State s, uint32_t ms = 120000) {
  for (uint32_t passed = 0; passed < ms && m.state() != s; passed += 50) advance(r, m, 50);
  return m.state() == s;
}
static void startSale(Rig &r, Machine &m) {
  rig = &r;
  startClient(r);
  m.attach(r.client.get());
  TEST_ASSERT_TRUE(m.command("start", r.now));
}

void test_a_whole_sale_through_the_real_machine_and_client() {
  Rig r;
  Machine m(machineLog);
  startSale(r, m);
  TEST_ASSERT_TRUE(until(r, m, State::Dispensing));
  TEST_ASSERT_EQUAL(1, (int)r.orders.size());
  TEST_ASSERT_EQUAL_STRING("claimed", r.orders.begin()->second.status.c_str());   // never pours before the claim
  TEST_ASSERT_TRUE(until(r, m, State::Reset));
  advance(r, m, 6000);
  const Order &o = r.orders.begin()->second;
  TEST_ASSERT_EQUAL(1, o.claimWins);
  TEST_ASSERT_EQUAL_STRING("completed", o.result.c_str());
  TEST_ASSERT_EQUAL(pay::Record::None, r.flash.stage);
  TEST_ASSERT_FALSE(flagged(r, o.id));
}

void test_a_fault_in_the_middle_of_the_pour_is_reported_as_interrupted() {
  Rig r;
  Machine m(machineLog);
  startSale(r, m);
  TEST_ASSERT_TRUE(until(r, m, State::Dispensing));
  TEST_ASSERT_TRUE(m.command("fault", r.now));
  advance(r, m, 3000);
  TEST_ASSERT_EQUAL(State::DeviceError, m.state());
  TEST_ASSERT_EQUAL_STRING("", r.orders.begin()->second.result.c_str());   // the fault screen is still up: not yet
  TEST_ASSERT_TRUE(m.command("end", r.now));
  advance(r, m, 8000);
  const Order &o = r.orders.begin()->second;
  TEST_ASSERT_EQUAL_STRING("claimed", o.status.c_str());
  TEST_ASSERT_EQUAL_STRING("interrupted", o.result.c_str());   // so the operator's report lists it
  TEST_ASSERT_EQUAL(1, o.claimWins);
  TEST_ASSERT_EQUAL(pay::Record::None, r.flash.stage);
}

void test_a_customer_who_leaves_at_the_qr_cancels_it_and_nothing_is_used() {
  Rig r;
  Machine m(machineLog);
  startSale(r, m);
  advance(r, m, 1500);   // the QR is up, nobody has paid yet
  TEST_ASSERT_EQUAL(State::Payment, m.state());
  TEST_ASSERT_TRUE(m.command("cancel", r.now));
  advance(r, m, 6000);
  const Order &o = r.orders.begin()->second;
  TEST_ASSERT_EQUAL_STRING("canceled", o.status.c_str());
  TEST_ASSERT_EQUAL(0, o.claimWins);
  TEST_ASSERT_EQUAL(pay::Record::None, r.flash.stage);
}

void test_a_claim_whose_reply_is_lost_still_pours_exactly_once() {
  int claimAt = 0;
  {
    Rig clean;
    Machine m(machineLog);
    startSale(clean, m);
    TEST_ASSERT_TRUE(until(clean, m, State::Reset));
    for (size_t i = 0; i < clean.trace.size(); i++)
      if (clean.trace[i].find("/claim") != std::string::npos) claimAt = static_cast<int>(i) + 1;
  }
  TEST_ASSERT_TRUE(claimAt > 0);
  Rig r;
  r.fault = Fault::DropReply;
  r.at = claimAt;
  Machine m(machineLog);
  startSale(r, m);
  TEST_ASSERT_TRUE(until(r, m, State::Dispensing));   // the retry with the same key was answered
  TEST_ASSERT_TRUE(until(r, m, State::Reset));
  advance(r, m, 6000);
  const Order &o = r.orders.begin()->second;
  TEST_ASSERT_EQUAL(1, o.claimWins);
  TEST_ASSERT_EQUAL_STRING("completed", o.result.c_str());
}

void setUp() {}
void tearDown() {}

void test_a_clean_walk_pays_claims_pours_and_leaves_nothing_behind() {
  int requests = 0, saves = 0;
  measure(requests, saves);
  TEST_ASSERT_TRUE(requests >= 6);  // create, polls, claim, finish
  TEST_ASSERT_EQUAL(3, saves);      // QR shown, claim sent, payment used
}

static void everyStep(Fault f, bool ofWrites) {
  int requests = 0, saves = 0;
  measure(requests, saves);
  const int n = ofWrites ? saves : requests;
  for (int at = 1; at <= n; at++) {
    Rig r;
    const std::string what = std::string(name(f)) + " at " + (ofWrites ? "write " : "request ") + std::to_string(at);
    const Outcome out = scenario(r, f, at);
    TEST_ASSERT_TRUE_MESSAGE((ofWrites ? r.saves : r.requests) >= at, (what + ": the fault never fired").c_str());
    if (f == Fault::CrashBefore || f == Fault::CrashAfter || f == Fault::FlashLost || f == Fault::FlashKept)
      TEST_ASSERT_TRUE_MESSAGE(r.crashedEver, (what + ": no crash happened").c_str());
    check(r, out, what, at == 1 && (f == Fault::CrashAfter || f == Fault::FlashLost));
  }
}

void test_a_request_that_never_arrives_is_survived_at_every_step() { everyStep(Fault::DropRequest, false); }
void test_a_reply_that_never_comes_back_is_survived_at_every_step() { everyStep(Fault::DropReply, false); }
void test_a_server_error_is_survived_at_every_step() { everyStep(Fault::ServerError, false); }
void test_losing_power_before_any_request_leaves_nothing_in_limbo() { everyStep(Fault::CrashBefore, false); }
void test_losing_power_after_any_request_leaves_nothing_in_limbo() { everyStep(Fault::CrashAfter, false); }
void test_losing_power_before_a_ledger_write_leaves_nothing_in_limbo() { everyStep(Fault::FlashLost, true); }
void test_losing_power_after_a_ledger_write_leaves_nothing_in_limbo() { everyStep(Fault::FlashKept, true); }

// The one case the board cannot see: the power goes between the server making the order and the board
// writing it down, and the customer pays that QR. Only the server knows. The backend lists orders that
// were paid and never used (GET /v1/report/unclaimed), so a person finds it.
void test_an_order_the_board_never_wrote_down_is_only_caught_by_the_server_report() {
  Rig r;
  const Outcome out = scenario(r, Fault::FlashLost, 1);
  (void)out;
  int paidUnknown = 0;
  for (const auto &kv : r.orders)
    if (kv.second.status == "paid" && !flagged(r, kv.second.id)) paidUnknown++;
  TEST_ASSERT_EQUAL(1, paidUnknown);  // documented, not hidden: this is what the report is for
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_a_clean_walk_pays_claims_pours_and_leaves_nothing_behind);
  RUN_TEST(test_a_request_that_never_arrives_is_survived_at_every_step);
  RUN_TEST(test_a_reply_that_never_comes_back_is_survived_at_every_step);
  RUN_TEST(test_a_server_error_is_survived_at_every_step);
  RUN_TEST(test_losing_power_before_any_request_leaves_nothing_in_limbo);
  RUN_TEST(test_losing_power_after_any_request_leaves_nothing_in_limbo);
  RUN_TEST(test_losing_power_before_a_ledger_write_leaves_nothing_in_limbo);
  RUN_TEST(test_losing_power_after_a_ledger_write_leaves_nothing_in_limbo);
  RUN_TEST(test_an_order_the_board_never_wrote_down_is_only_caught_by_the_server_report);
  RUN_TEST(test_a_whole_sale_through_the_real_machine_and_client);
  RUN_TEST(test_a_fault_in_the_middle_of_the_pour_is_reported_as_interrupted);
  RUN_TEST(test_a_customer_who_leaves_at_the_qr_cancels_it_and_nothing_is_used);
  RUN_TEST(test_a_claim_whose_reply_is_lost_still_pours_exactly_once);
  return UNITY_END();
}
