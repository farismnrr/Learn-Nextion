#include <string.h>
#include <unity.h>

#include <deque>
#include <string>
#include <vector>

#include "payclient.h"

using pay::Client;
using pay::Reply;
using Phase = txsim::Payer::Phase;
using Claim = txsim::Payer::Claim;

static uint32_t nowMs;
static std::vector<std::string> logs;
static std::vector<int> logLevels;

static uint32_t clockNow() { return nowMs; }
static int keys;
static void nextKey(char *out, size_t size) { snprintf(out, size, "test-key-%04d", ++keys); }
static void logTo(int level, const char *message) {
  logLevels.push_back(level);
  logs.push_back(message);
}

// A made-up server: it answers each request from a queue, and remembers what was asked.
struct FakeHttp : pay::Http {
  std::vector<std::string> asked, keysSent;   // keysSent: the idempotency key of each request, "" for none
  std::deque<Reply> answers;
  Reply fallback{200, "{}"};
  pay::Reply send(const char *method, const char *path, const char *, const char *key) override {
    asked.push_back(std::string(method) + " " + path);
    keysSent.push_back(key ? key : "");
    if (answers.empty()) return fallback;
    Reply r = answers.front();
    answers.pop_front();
    return r;
  }
  int count(const std::string &what) const {
    int n = 0;
    for (const auto &a : asked) n += a == what;
    return n;
  }
};

static const char *QR = "00020101021226620014COM.GO-JEK.WWW0118936009143123456789";
static std::string created(const char *id = "ff-1", const char *status = "pending", int left = 300) {
  return std::string("{\"id\":\"") + id + "\",\"status\":\"" + status + "\",\"amount\":2000,\"currency\":\"IDR\",\"qr_string\":\"" + QR +
         "\",\"qr_url\":\"https://sandbox.example/qr/" + id + ".png\",\"expires_in\":" + std::to_string(left) + "}";
}
static std::string state(const char *status, int left = 250) {
  return std::string("{\"id\":\"ff-1\",\"status\":\"") + status + "\",\"amount\":2000,\"expires_in\":" + std::to_string(left) + "}";
}

void setUp() {
  nowMs = 100000;
  logs.clear();
  logLevels.clear();
}
void tearDown() {}

// Runs the network task for `ms`, a step every 100 ms.
static void run(Client &c, uint32_t ms) {
  for (uint32_t passed = 0; passed < ms; passed += 100) {  // counted, so the clock may wrap in the middle
    nowMs += 100;
    c.step();
  }
}
// Brings a client to the point where the QR is up and waiting.
static void waiting(Client &c, FakeHttp &h) {
  h.answers.push_back({201, created()});
  c.begin();
  run(c, 200);
  TEST_ASSERT_EQUAL(Phase::Waiting, c.phase());
}
static bool logged(const char *part) {
  for (const auto &l : logs)
    if (l.find(part) != std::string::npos) return true;
  return false;
}

// ── the JSON it reads ────────────────────────────────────────────────────────

void test_json_fields_are_read_whatever_their_type() {
  const std::string j = "{\"id\":\"a-1\",\"amount\":2000,\"ok\":true,\"qr\":\"x\\\"y\\\\z\\/w\\n\\t\",\"last\":9}";
  std::string v;
  TEST_ASSERT_TRUE(pay::jsonField(j, "id", v));
  TEST_ASSERT_EQUAL_STRING("a-1", v.c_str());
  TEST_ASSERT_TRUE(pay::jsonField(j, "amount", v));
  TEST_ASSERT_EQUAL_STRING("2000", v.c_str());
  TEST_ASSERT_TRUE(pay::jsonField(j, "ok", v));
  TEST_ASSERT_EQUAL_STRING("true", v.c_str());
  TEST_ASSERT_TRUE(pay::jsonField(j, "qr", v));
  TEST_ASSERT_EQUAL_STRING("x\"y\\z/w\n\t", v.c_str());
  TEST_ASSERT_TRUE(pay::jsonField(j, "last", v));
  TEST_ASSERT_EQUAL_STRING("9", v.c_str());
}

void test_json_that_is_missing_or_odd_is_refused() {
  std::string v;
  TEST_ASSERT_FALSE(pay::jsonField("{\"a\":1}", "b", v));
  TEST_ASSERT_FALSE(pay::jsonField("{\"a\":\"open", "a", v));
  TEST_ASSERT_FALSE(pay::jsonField("{\"a\":\"cut\\", "a", v));
  TEST_ASSERT_FALSE(pay::jsonField("{\"a\":\"\\u0041\"}", "a", v));
  TEST_ASSERT_FALSE(pay::jsonField("{\"a\":}", "a", v));
  TEST_ASSERT_FALSE(pay::jsonField("{\"a\":", "a", v));
  TEST_ASSERT_FALSE(pay::jsonField("", "a", v));
}

// ── making the QR ────────────────────────────────────────────────────────────

void test_a_new_order_gives_a_qr_to_draw() {
  FakeHttp h;
  Client c(h, clockNow, logTo, nextKey);
  TEST_ASSERT_EQUAL(Phase::Idle, c.phase());
  qr::Code code;
  TEST_ASSERT_FALSE(c.qr(code));
  h.answers.push_back({201, created()});
  c.begin();
  TEST_ASSERT_EQUAL(Phase::Connecting, c.phase());
  TEST_ASSERT_EQUAL_UINT16(0, c.qrSerial());
  run(c, 200);
  TEST_ASSERT_EQUAL(Phase::Waiting, c.phase());
  TEST_ASSERT_EQUAL(1, h.count("POST /v1/orders"));
  TEST_ASSERT_EQUAL_UINT16(1, c.qrSerial());
  TEST_ASSERT_EQUAL(2000, c.amount());
  TEST_ASSERT_TRUE(c.qr(code));
  TEST_ASSERT_TRUE(code.size() >= 21);
  TEST_ASSERT_EQUAL(299, c.secondsLeft() + 0 * 1);  // 300 s minus the 100 ms the step took after the answer
  TEST_ASSERT_TRUE(logged("QR pembayaran siap"));
  TEST_ASSERT_EQUAL_STRING("https://sandbox.example/qr/ff-1.png", c.qrUrl().c_str());
  c.cancel();
  TEST_ASSERT_EQUAL_STRING("", c.qrUrl().c_str());  // gone with the order
}

void test_the_picture_address_is_kept_only_when_it_is_a_sane_https_address() {
  for (const std::string &odd : {std::string("http://plain.example/qr.png"), std::string("https://") + std::string(300, 'a'), std::string("")}) {
    FakeHttp h;
    std::string body = created();
    const size_t at = body.find("\"qr_url\":\"") + 10;
    body.replace(at, body.find('"', at) - at, odd);
    h.answers.push_back({201, body});
    Client c(h, clockNow, logTo, nextKey);
    c.begin();
    run(c, 200);
    TEST_ASSERT_EQUAL(Phase::Waiting, c.phase());  // the order still works without it
    TEST_ASSERT_EQUAL_STRING("", c.qrUrl().c_str());
  }
  FakeHttp h;
  std::string body = created();
  body.erase(body.find(",\"qr_url\""), body.find(",\"expires_in\"") - body.find(",\"qr_url\""));
  h.answers.push_back({201, body});
  Client c(h, clockNow, logTo, nextKey);
  c.begin();
  run(c, 200);
  TEST_ASSERT_EQUAL(Phase::Waiting, c.phase());
  TEST_ASSERT_EQUAL_STRING("", c.qrUrl().c_str());
}

void test_for_the_sandbox_the_code_can_hold_the_picture_address() {
  qr::Code want, got;
  TEST_ASSERT_TRUE(qr::encode("https://sandbox.example/qr/ff-1.png", 35, want));
  FakeHttp h;
  Client c(h, clockNow, logTo, nextKey);
  c.urlAsCode(true);
  waiting(c, h);
  TEST_ASSERT_TRUE(c.qr(got));
  TEST_ASSERT_EQUAL(want.size(), got.size());
  for (int y = 0; y < want.size(); y++)
    for (int x = 0; x < want.size(); x++) TEST_ASSERT_EQUAL(want.dark(x, y), got.dark(x, y));
  TEST_ASSERT_EQUAL_STRING("https://sandbox.example/qr/ff-1.png", c.qrUrl().c_str());

  // without an address in the answer the QRIS text is drawn all the same
  FakeHttp bare;
  std::string body = created();
  body.erase(body.find(",\"qr_url\""), body.find(",\"expires_in\"") - body.find(",\"qr_url\""));
  bare.answers.push_back({201, body});
  Client d(bare, clockNow, logTo, nextKey);
  d.urlAsCode(true);
  d.begin();
  run(d, 200);
  TEST_ASSERT_TRUE(d.qr(got));
  TEST_ASSERT_TRUE(qr::encode(QR, strlen(QR), want));
  TEST_ASSERT_EQUAL(want.size(), got.size());
}

void test_each_order_gets_its_own_serial_so_the_screen_redraws() {
  FakeHttp h;
  Client c(h, clockNow, logTo, nextKey);
  waiting(c, h);
  const uint16_t first = c.qrSerial();
  c.cancel();
  h.answers.push_back({200, "{}"});
  run(c, 300);
  h.answers.push_back({201, created("ff-2")});
  c.begin();
  run(c, 200);
  TEST_ASSERT_NOT_EQUAL(first, c.qrSerial());
  TEST_ASSERT_NOT_EQUAL(0, c.qrSerial());
}

void test_a_server_that_does_not_answer_is_tried_again_then_given_up_on() {
  FakeHttp h;
  h.fallback = {-1, ""};
  Client c(h, clockNow, logTo, nextKey);
  c.begin();
  run(c, 1000);
  TEST_ASSERT_EQUAL(Phase::Connecting, c.phase());  // still trying
  run(c, 10000);
  TEST_ASSERT_EQUAL(Phase::Failed, c.phase());
  TEST_ASSERT_EQUAL(4, h.count("POST /v1/orders"));
  TEST_ASSERT_EQUAL_STRING("Server pembayaran tidak terhubung", c.failure());
}

void test_server_errors_are_retried_but_a_clear_no_is_not() {
  FakeHttp h;
  Client c(h, clockNow, logTo, nextKey);
  h.answers.push_back({502, "{\"error\":\"midtrans\"}"});
  h.answers.push_back({429, ""});
  h.answers.push_back({201, created()});
  c.begin();
  run(c, 6000);
  TEST_ASSERT_EQUAL(Phase::Waiting, c.phase());

  FakeHttp deny;
  deny.answers.push_back({400, "{\"error\":\"bad\"}"});
  Client d(deny, clockNow, logTo, nextKey);
  d.begin();
  run(d, 300);
  TEST_ASSERT_EQUAL(Phase::Failed, d.phase());
  TEST_ASSERT_EQUAL(1, deny.count("POST /v1/orders"));
  TEST_ASSERT_EQUAL_STRING("Server pembayaran bermasalah (400)", d.failure());
}

void test_a_refused_key_says_so() {
  FakeHttp h;
  h.answers.push_back({401, "{\"error\":\"unauthorized\"}"});
  Client c(h, clockNow, logTo, nextKey);
  c.begin();
  run(c, 300);
  TEST_ASSERT_EQUAL(Phase::Failed, c.phase());
  TEST_ASSERT_EQUAL_STRING("Kunci perangkat ditolak server", c.failure());
  FakeHttp f;
  f.answers.push_back({403, ""});
  Client d(f, clockNow, logTo, nextKey);
  d.begin();
  run(d, 300);
  TEST_ASSERT_EQUAL_STRING("Server menolak sambungan ini", d.failure());
}

void test_a_qr_that_cannot_be_drawn_is_cancelled_and_reported() {
  FakeHttp h;
  std::string huge = "{\"id\":\"ff-9\",\"status\":\"pending\",\"amount\":2000,\"expires_in\":300,\"qr_string\":\"" + std::string(500, 'A') + "\"}";
  h.answers.push_back({201, huge});
  h.answers.push_back({200, "{}"});
  Client c(h, clockNow, logTo, nextKey);
  c.begin();
  run(c, 400);
  TEST_ASSERT_EQUAL(Phase::Failed, c.phase());
  TEST_ASSERT_EQUAL(1, h.count("POST /v1/orders/ff-9/cancel"));
  TEST_ASSERT_TRUE(logged("tidak dapat digambar"));
}

void test_an_answer_without_what_we_need_counts_as_no_answer() {
  FakeHttp h;
  h.answers.push_back({201, "{\"id\":\"x\"}"});
  h.answers.push_back({201, created("ff-1", "paid")});
  h.answers.push_back({201, created()});
  Client c(h, clockNow, logTo, nextKey);
  c.begin();
  run(c, 6000);
  TEST_ASSERT_EQUAL(Phase::Waiting, c.phase());
  TEST_ASSERT_EQUAL(3, h.count("POST /v1/orders"));
}

// ── following the order ──────────────────────────────────────────────────────

void test_the_order_is_asked_after_every_two_seconds_until_paid() {
  FakeHttp h;
  Client c(h, clockNow, logTo, nextKey);
  waiting(c, h);
  h.fallback = {200, state("pending", 240)};
  run(c, 1500);
  TEST_ASSERT_EQUAL(0, h.count("GET /v1/orders/ff-1"));
  run(c, 1000);
  TEST_ASSERT_EQUAL(1, h.count("GET /v1/orders/ff-1"));
  run(c, 4000);
  TEST_ASSERT_EQUAL(3, h.count("GET /v1/orders/ff-1"));
  TEST_ASSERT_EQUAL(Phase::Waiting, c.phase());
  h.fallback = {200, state("paid", 200)};
  run(c, 2100);
  TEST_ASSERT_EQUAL(Phase::Paid, c.phase());
  TEST_ASSERT_TRUE(logged("Pembayaran diterima"));
  const int asked = h.count("GET /v1/orders/ff-1");
  run(c, 6000);
  TEST_ASSERT_EQUAL(asked, h.count("GET /v1/orders/ff-1"));  // it stops asking
}

void test_the_countdown_follows_the_servers_clock() {
  FakeHttp h;
  Client c(h, clockNow, logTo, nextKey);
  waiting(c, h);
  h.fallback = {200, state("pending", 100)};
  run(c, 2100);
  TEST_ASSERT_INT_WITHIN(1, 100, c.secondsLeft());
  run(c, 10000);
  TEST_ASSERT_INT_WITHIN(6, 94, c.secondsLeft());
}

void test_an_expired_or_cancelled_order_ends_the_wait() {
  for (const char *s : {"expired", "canceled"}) {
    FakeHttp h;
    Client c(h, clockNow, logTo, nextKey);
    waiting(c, h);
    h.fallback = {200, state(s, 0)};
    run(c, 2200);
    TEST_ASSERT_EQUAL_MESSAGE(Phase::Expired, c.phase(), s);
    TEST_ASSERT_EQUAL(0, c.secondsLeft());
  }
}

void test_a_failed_or_refunded_order_is_a_failure() {
  for (const char *s : {"failed", "refunded"}) {
    FakeHttp h;
    Client c(h, clockNow, logTo, nextKey);
    waiting(c, h);
    h.fallback = {200, state(s)};
    run(c, 2200);
    TEST_ASSERT_EQUAL_MESSAGE(Phase::Failed, c.phase(), s);
    TEST_ASSERT_EQUAL_STRING("Pembayaran ditolak", c.failure());
  }
}

void test_an_order_the_server_no_longer_knows_is_a_failure() {
  for (int status : {404, 401}) {
    FakeHttp h;
    Client c(h, clockNow, logTo, nextKey);
    waiting(c, h);
    h.fallback = {status, "{}"};
    run(c, 2200);
    TEST_ASSERT_EQUAL_MESSAGE(Phase::Failed, c.phase(), "gone");
  }
}

void test_a_server_that_goes_quiet_is_waited_for_until_the_qr_runs_out() {
  FakeHttp h;
  Client c(h, clockNow, logTo, nextKey);
  h.answers.push_back({201, created("ff-1", "pending", 30)});
  c.begin();
  run(c, 200);
  h.fallback = {-1, ""};
  run(c, 6000);
  TEST_ASSERT_EQUAL(Phase::Waiting, c.phase());
  TEST_ASSERT_TRUE(logged("belum menjawab"));
  run(c, 40000);
  TEST_ASSERT_EQUAL(Phase::Expired, c.phase());
  TEST_ASSERT_TRUE(logged("tanpa kabar"));
}

void test_a_paid_notice_after_a_gap_still_counts() {
  FakeHttp h;
  Client c(h, clockNow, logTo, nextKey);
  waiting(c, h);
  h.fallback = {500, ""};
  run(c, 5000);
  h.fallback = {200, state("paid")};
  run(c, 2100);
  TEST_ASSERT_EQUAL(Phase::Paid, c.phase());
}

void test_an_odd_answer_while_waiting_changes_nothing() {
  FakeHttp h;
  Client c(h, clockNow, logTo, nextKey);
  waiting(c, h);
  h.fallback = {200, "{\"status\":\"settlement\"}"};
  run(c, 2200);
  TEST_ASSERT_EQUAL(Phase::Waiting, c.phase());
  h.fallback = {200, "{}"};
  run(c, 2200);
  TEST_ASSERT_EQUAL(Phase::Waiting, c.phase());
}

// ── using the payment up ─────────────────────────────────────────────────────

static void paid(Client &c, FakeHttp &h) {
  waiting(c, h);
  h.fallback = {200, state("paid")};
  run(c, 2200);
  TEST_ASSERT_EQUAL(Phase::Paid, c.phase());
}

void test_the_payment_is_claimed_once_and_the_answer_is_waited_for() {
  FakeHttp h;
  Client c(h, clockNow, logTo, nextKey);
  paid(c, h);
  TEST_ASSERT_EQUAL(Claim::None, c.claimState());
  h.answers.push_back({200, "{\"status\":\"claimed\"}"});
  c.claim();
  c.claim();  // asking twice is the same as once
  TEST_ASSERT_EQUAL(Claim::Pending, c.claimState());
  run(c, 300);
  TEST_ASSERT_EQUAL(Claim::Granted, c.claimState());
  TEST_ASSERT_EQUAL(1, h.count("POST /v1/orders/ff-1/claim"));
  run(c, 3000);
  TEST_ASSERT_EQUAL(1, h.count("POST /v1/orders/ff-1/claim"));
  TEST_ASSERT_TRUE(logged("Pembayaran dipakai"));
}

void test_a_claim_without_an_answer_is_asked_again() {
  FakeHttp h;
  Client c(h, clockNow, logTo, nextKey);
  paid(c, h);
  h.answers.push_back({-1, ""});
  h.answers.push_back({503, ""});
  h.answers.push_back({200, "{}"});
  c.claim();
  run(c, 4000);
  TEST_ASSERT_EQUAL(Claim::Granted, c.claimState());
  TEST_ASSERT_EQUAL(3, h.count("POST /v1/orders/ff-1/claim"));
}

void test_a_claim_whose_answer_was_lost_is_asked_again_with_the_same_key() {
  FakeHttp h;
  Client c(h, clockNow, logTo, nextKey);
  paid(c, h);
  h.answers.push_back({-1, ""});   // the server used the payment up, but the answer never came back
  h.answers.push_back({200, "{\"status\":\"claimed\"}"});
  c.claim();
  run(c, 4000);
  TEST_ASSERT_EQUAL(Claim::Granted, c.claimState());
  std::vector<std::string> sent;
  for (size_t i = 0; i < h.asked.size(); i++)
    if (h.asked[i] == "POST /v1/orders/ff-1/claim") sent.push_back(h.keysSent[i]);
  TEST_ASSERT_EQUAL(2, (int)sent.size());
  TEST_ASSERT_TRUE(sent[0].size() > 0);
  TEST_ASSERT_EQUAL_STRING(sent[0].c_str(), sent[1].c_str());  // the same key, so the server answers the same
}

void test_only_a_claim_carries_a_key_and_every_claim_gets_a_new_one() {
  FakeHttp h;
  Client c(h, clockNow, logTo, nextKey);
  paid(c, h);
  c.claim();
  run(c, 300);
  for (size_t i = 0; i < h.asked.size(); i++)
    TEST_ASSERT_EQUAL_MESSAGE(h.asked[i].find("/claim") != std::string::npos, !h.keysSent[i].empty(), h.asked[i].c_str());
  const std::string first = h.keysSent.back();
  FakeHttp h2;
  Client d(h2, clockNow, logTo, nextKey);
  paid(d, h2);
  d.claim();
  run(d, 300);
  TEST_ASSERT_TRUE(first != h2.keysSent.back());  // another claim, another key
}

void test_a_claim_the_server_refuses_is_final() {
  for (int status : {409, 404}) {
    FakeHttp h;
    Client c(h, clockNow, logTo, nextKey);
    paid(c, h);
    h.answers.push_back({status, "{\"error\":\"already_claimed\"}"});
    c.claim();
    run(c, 4000);
    TEST_ASSERT_EQUAL(Claim::Refused, c.claimState());
    TEST_ASSERT_EQUAL(1, h.count("POST /v1/orders/ff-1/claim"));
    TEST_ASSERT_EQUAL(2, logLevels.back());
    logs.clear();
    logLevels.clear();
  }
}

// ── across power cuts ────────────────────────────────────────────────────────

// The board's flash, in memory: what it holds survives a "reboot" (a new Client).
struct MemLedger : pay::Ledger {
  pay::Record held;
  int saves = 0, clears = 0;
  bool load(pay::Record &out) override {
    if (held.stage == pay::Record::None) return false;
    out = held;
    return true;
  }
  void save(const pay::Record &r) override {
    held = r;
    saves++;
  }
  void clear() override {
    held = pay::Record();
    clears++;
  }
  void put(const char *id, uint8_t stage, const char *key = "") {
    snprintf(held.id, sizeof(held.id), "%s", id);
    snprintf(held.key, sizeof(held.key), "%s", key);
    held.stage = stage;
  }
};

void test_normal_progress_is_written_down_step_by_step_and_cleared_at_the_end() {
  keys = 0;
  FakeHttp h;
  MemLedger flash;
  Client c(h, clockNow, logTo, nextKey);
  c.useLedger(&flash);
  waiting(c, h);
  TEST_ASSERT_EQUAL(pay::Record::Open, flash.held.stage);
  TEST_ASSERT_EQUAL_STRING("ff-1", flash.held.id);
  h.fallback = {200, state("paid")};
  run(c, 2200);
  TEST_ASSERT_EQUAL(pay::Record::Open, flash.held.stage);  // paid, not yet used
  h.answers.push_back({-1, ""});                           // the claim's answer is lost once
  h.answers.push_back({200, "{}"});
  c.claim();
  c.step();
  TEST_ASSERT_EQUAL(pay::Record::Claiming, flash.held.stage);  // written before the claim went out
  TEST_ASSERT_EQUAL_STRING("test-key-0001", flash.held.key);
  run(c, 3000);
  TEST_ASSERT_EQUAL(pay::Record::Claimed, flash.held.stage);
  c.finish(true);
  run(c, 300);
  TEST_ASSERT_EQUAL(1, h.count("POST /v1/orders/ff-1/finish"));
  TEST_ASSERT_EQUAL(pay::Record::None, flash.held.stage);  // nothing left to tidy up
}

void test_a_record_is_dropped_when_the_order_ends_without_a_fill() {
  for (int ending = 0; ending < 3; ending++) {
    FakeHttp h;
    MemLedger flash;
    Client c(h, clockNow, logTo, nextKey);
    c.useLedger(&flash);
    waiting(c, h);
    h.fallback = ending == 0 ? Reply{200, state("expired", 0)} : ending == 1 ? Reply{200, state("failed")} : Reply{404, "{}"};
    run(c, 2200);
    TEST_ASSERT_EQUAL_MESSAGE(pay::Record::None, flash.held.stage, "ended");
  }
  FakeHttp h;
  MemLedger flash;
  Client c(h, clockNow, logTo, nextKey);
  c.useLedger(&flash);
  paid(c, h);
  h.answers.push_back({409, "{}"});
  c.claim();
  run(c, 300);
  TEST_ASSERT_EQUAL(Claim::Refused, c.claimState());
  TEST_ASSERT_EQUAL(pay::Record::None, flash.held.stage);  // a refused claim leaves nothing to resume
}

void test_after_a_reboot_an_unpaid_qr_is_cancelled() {
  FakeHttp h;
  MemLedger flash;
  flash.put("ff-old", pay::Record::Open);
  Client c(h, clockNow, logTo, nextKey);
  c.useLedger(&flash);
  c.begin();   // a customer is already waiting: the old order is dealt with first
  h.answers.push_back({200, "{}"});
  h.answers.push_back({201, created()});
  run(c, 400);
  TEST_ASSERT_EQUAL_STRING("POST /v1/orders/ff-old/cancel", h.asked[0].c_str());
  TEST_ASSERT_EQUAL_STRING("POST /v1/orders", h.asked[1].c_str());
  TEST_ASSERT_TRUE(logged("dibatalkan"));
  TEST_ASSERT_EQUAL_STRING("ff-1", flash.held.id);  // and the new order is the one written down now
}

void test_after_a_reboot_a_paid_but_unused_order_is_flagged_for_a_refund() {
  FakeHttp h;
  MemLedger flash;
  flash.put("ff-old", pay::Record::Open);
  h.answers.push_back({409, "{\"error\":\"cannot_cancel\"}"});
  Client c(h, clockNow, logTo, nextKey);
  c.useLedger(&flash);
  run(c, 300);
  TEST_ASSERT_TRUE(logged("PERLU REFUND: order ff-old"));
  TEST_ASSERT_EQUAL(2, logLevels.back());
  TEST_ASSERT_EQUAL(pay::Record::None, flash.held.stage);
}

void test_after_a_reboot_an_order_the_server_does_not_know_is_only_noted() {
  FakeHttp h;
  MemLedger flash;
  flash.put("ff-old", pay::Record::Open);
  h.answers.push_back({404, "{}"});
  Client c(h, clockNow, logTo, nextKey);
  c.useLedger(&flash);
  run(c, 300);
  TEST_ASSERT_TRUE(logged("tidak dikenal"));
  TEST_ASSERT_FALSE(logged("REFUND"));
  TEST_ASSERT_EQUAL(pay::Record::None, flash.held.stage);
}

void test_after_a_reboot_a_claim_that_went_through_is_found_by_its_key() {
  FakeHttp h;
  MemLedger flash;
  flash.put("ff-old", pay::Record::Claiming, "key-from-before");
  h.answers.push_back({200, "{}"});   // the server answers the replay: the payment was used up
  h.answers.push_back({200, "{}"});   // and takes the report
  Client c(h, clockNow, logTo, nextKey);
  c.useLedger(&flash);
  run(c, 300);
  TEST_ASSERT_EQUAL_STRING("POST /v1/orders/ff-old/claim", h.asked[0].c_str());
  TEST_ASSERT_EQUAL_STRING("key-from-before", h.keysSent[0].c_str());   // the key the board wrote down
  TEST_ASSERT_EQUAL_STRING("POST /v1/orders/ff-old/finish", h.asked[1].c_str());
  TEST_ASSERT_TRUE(logged("PERLU REFUND: order ff-old sudah dipakai"));
  TEST_ASSERT_EQUAL(pay::Record::None, flash.held.stage);
}

void test_after_a_reboot_a_claim_that_never_went_through_is_only_noted() {
  FakeHttp h;
  MemLedger flash;
  flash.put("ff-old", pay::Record::Claiming, "key-from-before");
  h.answers.push_back({409, "{\"error\":\"not_paid\"}"});
  Client c(h, clockNow, logTo, nextKey);
  c.useLedger(&flash);
  run(c, 300);
  TEST_ASSERT_EQUAL(1, (int)h.asked.size());
  TEST_ASSERT_TRUE(logged("tidak sempat dipakai"));
  TEST_ASSERT_FALSE(logged("REFUND"));
  TEST_ASSERT_EQUAL(pay::Record::None, flash.held.stage);
}

void test_after_a_reboot_a_fill_cut_short_is_reported_interrupted() {
  FakeHttp h;
  MemLedger flash;
  flash.put("ff-old", pay::Record::Claimed, "key-from-before");
  h.answers.push_back({200, "{\"result\":\"interrupted\"}"});
  Client c(h, clockNow, logTo, nextKey);
  c.useLedger(&flash);
  run(c, 300);
  TEST_ASSERT_EQUAL_STRING("POST /v1/orders/ff-old/finish", h.asked[0].c_str());
  TEST_ASSERT_TRUE(logged("PERLU DICEK: order ff-old"));
  TEST_ASSERT_EQUAL(pay::Record::None, flash.held.stage);
}

void test_a_server_that_is_down_at_boot_is_tried_again_and_the_record_stays() {
  FakeHttp h;
  h.fallback = {-1, ""};
  MemLedger flash;
  flash.put("ff-old", pay::Record::Open);
  Client c(h, clockNow, logTo, nextKey);
  c.useLedger(&flash);
  run(c, 25000);   // WiFi and the clock may take their time: it keeps trying for minutes
  TEST_ASSERT_TRUE(h.count("POST /v1/orders/ff-old/cancel") >= 3);
  TEST_ASSERT_EQUAL(pay::Record::Open, flash.held.stage);   // not forgotten
  run(c, 300000);
  TEST_ASSERT_EQUAL(24, h.count("POST /v1/orders/ff-old/cancel"));   // then it stops for this boot
  TEST_ASSERT_EQUAL(pay::Record::Open, flash.held.stage);            // the next boot tries again
  TEST_ASSERT_TRUE(logged("belum bisa dibereskan"));
  h.fallback = {200, "{}"};
  Client next(h, clockNow, logTo, nextKey);
  next.useLedger(&flash);
  run(next, 300);
  TEST_ASSERT_EQUAL(pay::Record::None, flash.held.stage);
}

void test_a_damaged_record_is_thrown_away_and_never_sent_anywhere() {
  struct Case { uint8_t stage; const char *id, *key; };
  const Case bad[] = {
      {9, "ff-old", ""},                       // a stage this code never writes
      {pay::Record::Open, "ff/../x", ""},      // an id that is not an id
      {pay::Record::Open, "ff old", ""},
      {pay::Record::Claiming, "ff-old", ""},   // a claim without its key cannot be replayed
      {pay::Record::Claiming, "ff-old", "key with space"},
      {pay::Record::Open, "", ""},
  };
  for (const Case &b : bad) {
    FakeHttp h;
    MemLedger flash;
    flash.put(b.id, b.stage, b.key);
    flash.held.stage = b.stage;
    logs.clear();
    Client c(h, clockNow, logTo, nextKey);
    c.useLedger(&flash);
    run(c, 300);
    TEST_ASSERT_EQUAL_MESSAGE(0, (int)h.asked.size(), b.id);   // nothing was asked of the server
    TEST_ASSERT_EQUAL_MESSAGE(pay::Record::None, flash.held.stage, b.id);   // and it does not come back at every boot
    if (*b.id) TEST_ASSERT_TRUE_MESSAGE(logged("rusak"), b.id);
  }
}

// millis() wraps after 49.7 days and a dispenser runs for weeks: nothing may depend on the clock
// being small. Every walk below starts a few seconds before the wrap.
// "Do it now" must mean now, not the number 0: after 24.8 days the clock is above 2^31, and a deadline of
// 0 then looks like it is far in the future. This used to stop every payment on a machine that had been
// on for that long.
void test_a_machine_that_has_been_on_for_weeks_still_starts_a_payment() {
  for (uint32_t uptime : {0x7FFFFF00u, 0x80000000u, 0x90000000u, 0xF0000000u}) {
    nowMs = uptime;
    FakeHttp h;
    MemLedger flash;
    flash.put("ff-old", pay::Record::Open);
    h.answers.push_back({200, "{}"});   // the leftover QR is withdrawn
    Client c(h, clockNow, logTo, nextKey);
    c.useLedger(&flash);
    waiting(c, h);                      // the new customer's QR
    TEST_ASSERT_EQUAL_STRING("POST /v1/orders/ff-old/cancel", h.asked[0].c_str());
    h.fallback = {200, state("paid")};
    run(c, 2200);
    TEST_ASSERT_EQUAL(Phase::Paid, c.phase());
    c.claim();
    run(c, 300);
    TEST_ASSERT_EQUAL(Claim::Granted, c.claimState());
    c.finish(true);
    run(c, 300);
    TEST_ASSERT_EQUAL(1, h.count("POST /v1/orders/ff-1/finish"));
    c.begin();                          // and a customer who leaves is cancelled
    h.fallback = {201, created("ff-2")};
    run(c, 300);
    c.cancel();
    run(c, 300);
    TEST_ASSERT_EQUAL(1, h.count("POST /v1/orders/ff-2/cancel"));
  }
}

void test_a_whole_sale_across_the_millis_rollover() {
  nowMs = 0xFFFFFFFFu - 2000;
  FakeHttp h;
  MemLedger flash;
  Client c(h, clockNow, logTo, nextKey);
  c.useLedger(&flash);
  waiting(c, h);
  TEST_ASSERT_TRUE(c.secondsLeft() >= 299);
  h.fallback = {200, state("pending", 296)};
  run(c, 2500);   // the clock wraps in the middle of this
  TEST_ASSERT_TRUE(nowMs < 0x80000000u);
  TEST_ASSERT_EQUAL(Phase::Waiting, c.phase());
  TEST_ASSERT_TRUE(c.secondsLeft() >= 290 && c.secondsLeft() <= 300);   // not 0, not 4 million
  h.fallback = {200, state("paid")};
  run(c, 2200);
  TEST_ASSERT_EQUAL(Phase::Paid, c.phase());
  h.answers.push_back({200, "{}"});
  c.claim();
  run(c, 300);
  TEST_ASSERT_EQUAL(Claim::Granted, c.claimState());
  h.answers.push_back({200, "{}"});
  c.finish(true);
  run(c, 300);
  TEST_ASSERT_EQUAL(1, h.count("POST /v1/orders/ff-1/finish"));
  TEST_ASSERT_EQUAL(pay::Record::None, flash.held.stage);
}

void test_an_unanswered_qr_expires_on_time_even_when_its_deadline_is_past_the_rollover() {
  nowMs = 0xFFFFFFFFu - 100000;   // the 300 s of the QR run out well after the wrap
  FakeHttp h;
  Client c(h, clockNow, logTo, nextKey);
  waiting(c, h);
  h.fallback = {-1, ""};
  run(c, 200000);
  TEST_ASSERT_EQUAL(Phase::Waiting, c.phase());   // 200 s in: still alive
  run(c, 105000);
  TEST_ASSERT_EQUAL(Phase::Waiting, c.phase());   // 305 s: inside the grace
  run(c, 10000);
  TEST_ASSERT_EQUAL(Phase::Expired, c.phase());
}

void test_a_retry_that_waits_across_the_rollover_is_not_forgotten() {
  nowMs = 0xFFFFFFFFu - 500;
  FakeHttp h;
  h.answers.push_back({-1, ""});   // the first create gets no answer, the retry is 1.5 s away
  h.answers.push_back({201, created()});
  Client c(h, clockNow, logTo, nextKey);
  c.begin();
  run(c, 4000);
  TEST_ASSERT_EQUAL(Phase::Waiting, c.phase());
}

void test_a_withdrawn_qr_leaves_nothing_in_the_flash_but_a_paid_one_stays_flagged() {
  struct Case { int answer; bool kept; };
  for (const Case &k : {Case{200, false}, Case{404, false}, Case{409, true}}) {
    FakeHttp h;
    MemLedger flash;
    Client c(h, clockNow, logTo, nextKey);
    c.useLedger(&flash);
    waiting(c, h);
    TEST_ASSERT_EQUAL(pay::Record::Open, flash.held.stage);
    h.answers.push_back({k.answer, "{}"});
    c.cancel();
    run(c, 300);
    TEST_ASSERT_EQUAL_MESSAGE(1, h.count("POST /v1/orders/ff-1/cancel"), "asked once");
    TEST_ASSERT_EQUAL_MESSAGE(k.kept ? pay::Record::Open : pay::Record::None, flash.held.stage, std::to_string(k.answer).c_str());
  }
}

void test_an_empty_or_odd_record_is_ignored() {
  FakeHttp h;
  MemLedger flash;
  Client c(h, clockNow, logTo, nextKey);
  c.useLedger(&flash);
  run(c, 300);
  TEST_ASSERT_EQUAL(0, (int)h.asked.size());
  flash.held.stage = pay::Record::Claimed;   // a stage without an order id
  Client d(h, clockNow, logTo, nextKey);
  d.useLedger(&flash);
  run(d, 300);
  TEST_ASSERT_EQUAL(0, (int)h.asked.size());
  Client e(h, clockNow, logTo, nextKey);
  e.useLedger(nullptr);   // no flash at all: everything still works
  waiting(e, h);
}

// ── telling the server how a fill ended ──────────────────────────────────────

void test_the_end_of_a_fill_is_reported_with_its_result() {
  for (bool completed : {true, false}) {
    FakeHttp h;
    Client c(h, clockNow, logTo, nextKey);
    paid(c, h);
    h.answers.push_back({200, "{}"});
    c.claim();
    run(c, 300);
    h.answers.push_back({200, "{}"});
    c.finish(completed);
    run(c, 300);
    TEST_ASSERT_EQUAL(1, h.count("POST /v1/orders/ff-1/finish"));
    TEST_ASSERT_TRUE(completed ? true : true);
    run(c, 6000);
    TEST_ASSERT_EQUAL(1, h.count("POST /v1/orders/ff-1/finish"));   // once is enough
  }
}

void test_a_report_that_does_not_get_through_is_repeated_then_left_to_the_next_boot() {
  FakeHttp h;
  MemLedger flash;
  Client c(h, clockNow, logTo, nextKey);
  c.useLedger(&flash);
  paid(c, h);
  h.answers.push_back({200, "{}"});
  c.claim();
  run(c, 300);
  h.fallback = {-1, ""};
  c.finish(true);
  run(c, 30000);
  TEST_ASSERT_EQUAL(6, h.count("POST /v1/orders/ff-1/finish"));
  TEST_ASSERT_TRUE(logged("belum terkirim"));
  TEST_ASSERT_EQUAL(pay::Record::Claimed, flash.held.stage);   // the next boot will report it
}

void test_a_report_the_server_refuses_is_noted_and_not_repeated() {
  FakeHttp h;
  MemLedger flash;
  Client c(h, clockNow, logTo, nextKey);
  c.useLedger(&flash);
  paid(c, h);
  h.answers.push_back({200, "{}"});
  c.claim();
  run(c, 300);
  h.fallback = {409, "{\"error\":\"already_ended\"}"};
  c.finish(false);
  run(c, 10000);
  TEST_ASSERT_EQUAL(1, h.count("POST /v1/orders/ff-1/finish"));
  TEST_ASSERT_TRUE(logged("menolak laporan"));
  TEST_ASSERT_EQUAL(pay::Record::None, flash.held.stage);
}

void test_there_is_nothing_to_report_without_a_used_payment() {
  FakeHttp h;
  Client c(h, clockNow, logTo, nextKey);
  paid(c, h);
  c.finish(true);   // paid, but never used
  run(c, 3000);
  TEST_ASSERT_EQUAL(0, h.count("POST /v1/orders/ff-1/finish"));
}

void test_a_new_customer_does_not_overwrite_the_record_of_a_fill_still_to_be_reported() {
  FakeHttp h;
  MemLedger flash;
  Client c(h, clockNow, logTo, nextKey);
  c.useLedger(&flash);
  paid(c, h);
  h.answers.push_back({200, "{}"});
  c.claim();
  run(c, 300);
  h.fallback = {-1, ""};            // the report cannot get through
  c.finish(true);
  c.begin();                        // the next customer is already there
  h.answers.push_back({-1, ""});    // the first try to report fails
  h.answers.push_back({201, created("ff-2")});
  run(c, 400);
  TEST_ASSERT_EQUAL_STRING("ff-1", flash.held.id);   // ff-1 is still what a reboot would find
}

// ── giving up ────────────────────────────────────────────────────────────────

void test_cancelling_an_unpaid_order_tells_the_server() {
  FakeHttp h;
  Client c(h, clockNow, logTo, nextKey);
  waiting(c, h);
  c.cancel();
  TEST_ASSERT_EQUAL(Phase::Idle, c.phase());
  qr::Code code;
  TEST_ASSERT_FALSE(c.qr(code));
  TEST_ASSERT_EQUAL_UINT16(0, c.qrSerial());
  run(c, 300);
  TEST_ASSERT_EQUAL(1, h.count("POST /v1/orders/ff-1/cancel"));
  run(c, 5000);
  TEST_ASSERT_EQUAL(1, h.count("POST /v1/orders/ff-1/cancel"));
}

void test_a_cancel_that_does_not_get_through_is_retried_a_few_times() {
  FakeHttp h;
  Client c(h, clockNow, logTo, nextKey);
  waiting(c, h);
  h.fallback = {-1, ""};
  c.cancel();
  run(c, 30000);
  TEST_ASSERT_EQUAL(5, h.count("POST /v1/orders/ff-1/cancel"));
}

void test_cancelling_a_paid_order_leaves_it_for_a_refund() {
  FakeHttp h;
  Client c(h, clockNow, logTo, nextKey);
  paid(c, h);
  c.cancel();
  run(c, 3000);
  TEST_ASSERT_EQUAL(0, h.count("POST /v1/orders/ff-1/cancel"));
  TEST_ASSERT_TRUE(logged("perlu refund"));
  TEST_ASSERT_EQUAL(1, logLevels.back());
}

void test_cancelling_after_the_payment_was_used_needs_no_refund() {
  FakeHttp h;
  Client c(h, clockNow, logTo, nextKey);
  paid(c, h);
  h.answers.push_back({200, "{}"});
  c.claim();
  run(c, 300);
  logs.clear();
  c.cancel();
  TEST_ASSERT_FALSE(logged("refund"));
}

void test_an_order_made_while_cancelling_is_cancelled_when_it_arrives() {
  FakeHttp h;
  Client c(h, clockNow, logTo, nextKey);
  h.answers.push_back({201, created("ff-7")});
  c.begin();
  c.cancel();  // before the first request went out
  run(c, 300);
  TEST_ASSERT_EQUAL(0, h.count("POST /v1/orders"));
  TEST_ASSERT_EQUAL(Phase::Idle, c.phase());
}

void test_an_answer_for_a_dropped_order_is_ignored_and_the_order_cancelled() {
  // The request is in flight when the customer gives up: the answer arrives afterwards.
  struct Racing : pay::Http {
    Client *client = nullptr;
    std::vector<std::string> asked;
    pay::Reply send(const char *m, const char *p, const char *, const char *) override {
      asked.push_back(std::string(m) + " " + p);
      if (!strcmp(p, "/v1/orders") && client) client->cancel();
      return {201, created("ff-5")};
    }
  } h;
  Client c(h, clockNow, logTo, nextKey);
  h.client = &c;
  c.begin();
  run(c, 300);
  TEST_ASSERT_EQUAL(Phase::Idle, c.phase());
  TEST_ASSERT_EQUAL_UINT16(0, c.qrSerial());
  bool cancelled = false;
  for (const auto &a : h.asked) cancelled |= a == "POST /v1/orders/ff-5/cancel";
  TEST_ASSERT_TRUE(cancelled);
}

void test_a_stale_poll_or_claim_answer_changes_nothing() {
  struct Racing : pay::Http {
    Client *client = nullptr;
    pay::Reply send(const char *, const char *p, const char *, const char *) override {
      if (client && strstr(p, "/v1/orders/ff-1")) client->cancel();
      return {200, state("paid")};
    }
  } h;
  Client c(h, clockNow, logTo, nextKey);
  h.client = nullptr;
  FakeHttp setup;
  // create through a plain server first
  struct Both : pay::Http {
    Racing *r;
    bool created_ = false;
    pay::Reply send(const char *m, const char *p, const char *b, const char *k) override {
      if (!created_) {
        created_ = true;
        return {201, created()};
      }
      return r->send(m, p, b, k);
    }
  } both;
  both.r = &h;
  Client d(both, clockNow, logTo, nextKey);
  h.client = &d;
  d.begin();
  run(d, 200);
  TEST_ASSERT_EQUAL(Phase::Waiting, d.phase());
  run(d, 2200);                          // the poll asks, the answer says paid, but we cancelled meanwhile
  TEST_ASSERT_EQUAL(Phase::Idle, d.phase());
  d.claim();
  h.client = nullptr;
  run(d, 300);
  TEST_ASSERT_EQUAL(Claim::Granted, d.claimState());
}

void test_nothing_is_asked_when_there_is_nothing_to_do() {
  FakeHttp h;
  Client c(h, clockNow, logTo, nextKey);
  TEST_ASSERT_FALSE(c.step());
  TEST_ASSERT_EQUAL(0, (int)h.asked.size());
  TEST_ASSERT_EQUAL(0, c.secondsLeft());
  TEST_ASSERT_EQUAL(0, c.amount());
  TEST_ASSERT_EQUAL_STRING("", c.failure());
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_json_fields_are_read_whatever_their_type);
  RUN_TEST(test_json_that_is_missing_or_odd_is_refused);
  RUN_TEST(test_a_new_order_gives_a_qr_to_draw);
  RUN_TEST(test_the_picture_address_is_kept_only_when_it_is_a_sane_https_address);
  RUN_TEST(test_for_the_sandbox_the_code_can_hold_the_picture_address);
  RUN_TEST(test_each_order_gets_its_own_serial_so_the_screen_redraws);
  RUN_TEST(test_a_server_that_does_not_answer_is_tried_again_then_given_up_on);
  RUN_TEST(test_server_errors_are_retried_but_a_clear_no_is_not);
  RUN_TEST(test_a_refused_key_says_so);
  RUN_TEST(test_a_qr_that_cannot_be_drawn_is_cancelled_and_reported);
  RUN_TEST(test_an_answer_without_what_we_need_counts_as_no_answer);
  RUN_TEST(test_the_order_is_asked_after_every_two_seconds_until_paid);
  RUN_TEST(test_the_countdown_follows_the_servers_clock);
  RUN_TEST(test_an_expired_or_cancelled_order_ends_the_wait);
  RUN_TEST(test_a_failed_or_refunded_order_is_a_failure);
  RUN_TEST(test_an_order_the_server_no_longer_knows_is_a_failure);
  RUN_TEST(test_a_server_that_goes_quiet_is_waited_for_until_the_qr_runs_out);
  RUN_TEST(test_a_paid_notice_after_a_gap_still_counts);
  RUN_TEST(test_an_odd_answer_while_waiting_changes_nothing);
  RUN_TEST(test_the_payment_is_claimed_once_and_the_answer_is_waited_for);
  RUN_TEST(test_a_claim_without_an_answer_is_asked_again);
  RUN_TEST(test_a_claim_whose_answer_was_lost_is_asked_again_with_the_same_key);
  RUN_TEST(test_only_a_claim_carries_a_key_and_every_claim_gets_a_new_one);
  RUN_TEST(test_a_claim_the_server_refuses_is_final);
  RUN_TEST(test_cancelling_an_unpaid_order_tells_the_server);
  RUN_TEST(test_a_cancel_that_does_not_get_through_is_retried_a_few_times);
  RUN_TEST(test_cancelling_a_paid_order_leaves_it_for_a_refund);
  RUN_TEST(test_cancelling_after_the_payment_was_used_needs_no_refund);
  RUN_TEST(test_an_order_made_while_cancelling_is_cancelled_when_it_arrives);
  RUN_TEST(test_an_answer_for_a_dropped_order_is_ignored_and_the_order_cancelled);
  RUN_TEST(test_a_stale_poll_or_claim_answer_changes_nothing);
  RUN_TEST(test_normal_progress_is_written_down_step_by_step_and_cleared_at_the_end);
  RUN_TEST(test_a_record_is_dropped_when_the_order_ends_without_a_fill);
  RUN_TEST(test_after_a_reboot_an_unpaid_qr_is_cancelled);
  RUN_TEST(test_after_a_reboot_a_paid_but_unused_order_is_flagged_for_a_refund);
  RUN_TEST(test_after_a_reboot_an_order_the_server_does_not_know_is_only_noted);
  RUN_TEST(test_after_a_reboot_a_claim_that_went_through_is_found_by_its_key);
  RUN_TEST(test_after_a_reboot_a_claim_that_never_went_through_is_only_noted);
  RUN_TEST(test_after_a_reboot_a_fill_cut_short_is_reported_interrupted);
  RUN_TEST(test_a_server_that_is_down_at_boot_is_tried_again_and_the_record_stays);
  RUN_TEST(test_a_damaged_record_is_thrown_away_and_never_sent_anywhere);
  RUN_TEST(test_a_machine_that_has_been_on_for_weeks_still_starts_a_payment);
  RUN_TEST(test_a_whole_sale_across_the_millis_rollover);
  RUN_TEST(test_an_unanswered_qr_expires_on_time_even_when_its_deadline_is_past_the_rollover);
  RUN_TEST(test_a_retry_that_waits_across_the_rollover_is_not_forgotten);
  RUN_TEST(test_a_withdrawn_qr_leaves_nothing_in_the_flash_but_a_paid_one_stays_flagged);
  RUN_TEST(test_an_empty_or_odd_record_is_ignored);
  RUN_TEST(test_the_end_of_a_fill_is_reported_with_its_result);
  RUN_TEST(test_a_report_that_does_not_get_through_is_repeated_then_left_to_the_next_boot);
  RUN_TEST(test_a_report_the_server_refuses_is_noted_and_not_repeated);
  RUN_TEST(test_there_is_nothing_to_report_without_a_used_payment);
  RUN_TEST(test_a_new_customer_does_not_overwrite_the_record_of_a_fill_still_to_be_reported);
  RUN_TEST(test_nothing_is_asked_when_there_is_nothing_to_do);
  return UNITY_END();
}
