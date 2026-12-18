#include "payclient.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace pay {

namespace {

constexpr uint32_t POLL_MS = 2000;
constexpr uint32_t RETRY_MS = 1500;
constexpr int CREATE_TRIES = 4;
constexpr uint32_t GRACE_MS = 10000;  // past the QR's time the server may still report a payment made in its last second
constexpr int MISSES_BEFORE_WARNING = 3;
constexpr int RECOVER_TRIES = 24, FINISH_TRIES = 6;
constexpr uint32_t RECOVER_RETRY_MS = 10000, FINISH_RETRY_MS = 3000;
constexpr size_t MAX_URL = 255;  // longer than any address Midtrans gives: not worth keeping

bool isEnd(uint32_t now, uint32_t at) { return static_cast<int32_t>(now - at) >= 0; }

}  // namespace

bool jsonField(const std::string &json, const char *key, std::string &out) {
  const std::string needle = std::string("\"") + key + "\":";
  size_t at = json.find(needle);
  if (at == std::string::npos) return false;
  at += needle.size();
  out.clear();
  if (at < json.size() && json[at] == '"') {
    for (++at; at < json.size(); ++at) {
      const char c = json[at];
      if (c == '"') return true;
      if (c != '\\') {
        out += c;
        continue;
      }
      if (++at >= json.size()) return false;
      switch (json[at]) {
        case '"': case '\\': case '/': out += json[at]; break;
        case 'n': out += '\n'; break;
        case 't': out += '\t'; break;
        default: return false;  // \u escapes and the rest do not occur in what the server sends
      }
    }
    return false;  // no closing quote
  }
  while (at < json.size() && json[at] != ',' && json[at] != '}') out += json[at++];
  return !out.empty();
}

void Client::note(int level, const std::string &message) const {
  if (log_) log_(level, message.c_str());
}

// ── what the main loop asks ──────────────────────────────────────────────────

void Client::begin() {
  std::lock_guard<std::mutex> g(lock_);
  generation_++;
  phase_ = Phase::Connecting;
  claim_ = Claim::None;
  wantCreate_ = true;
  wantCancel_ = wantClaim_ = claiming_ = false;
  attempts_ = misses_ = 0;
  nextAt_ = clock_();  // "now", never 0: a clock past 2^31 would take 0 for the far future
  id_.clear();
  amount_ = 0;
  serial_ = 0;
  code_.clear();
  url_.clear();
  *failure_ = 0;
}

txsim::Payer::Phase Client::phase() {
  std::lock_guard<std::mutex> g(lock_);
  return phase_;
}

int Client::secondsLeft() {
  std::lock_guard<std::mutex> g(lock_);
  if (phase_ != Phase::Waiting) return 0;
  const int32_t left = static_cast<int32_t>(expiresAt_ - clock_());
  return left > 0 ? left / 1000 : 0;
}

int Client::amount() {
  std::lock_guard<std::mutex> g(lock_);
  return amount_;
}

uint16_t Client::qrSerial() {
  std::lock_guard<std::mutex> g(lock_);
  return serial_;
}

std::string Client::qrUrl() {
  std::lock_guard<std::mutex> g(lock_);
  return serial_ ? url_ : std::string();
}

bool Client::qr(qr::Code &out) {
  std::lock_guard<std::mutex> g(lock_);
  if (serial_ == 0 || code_.size() == 0) return false;
  out = code_;
  return true;
}

// The customer gave up, or the transaction ended some other way. A paid order is never cancelled
// (the server would refuse): unless its payment was used up, it is left on the server for a refund.
void Client::cancel() {
  std::lock_guard<std::mutex> g(lock_);
  generation_++;
  wantCreate_ = wantClaim_ = claiming_ = false;
  if (phase_ == Phase::Paid) {
    if (claim_ != Claim::Granted) note(1, "Dibatalkan setelah dibayar, perlu refund: order " + id_);
  } else if (!id_.empty() && (phase_ == Phase::Waiting || phase_ == Phase::Connecting)) {
    orphan_ = id_;
    wantCancel_ = true;
    cancelTries_ = 0;
    cancelAt_ = clock_();
  }
  phase_ = Phase::Idle;
  id_.clear();
  serial_ = 0;
  code_.clear();
  url_.clear();
}

void Client::claim() {
  std::lock_guard<std::mutex> g(lock_);
  if (claiming_) return;
  claiming_ = wantClaim_ = true;
  claim_ = Claim::Pending;
  newKey_(claimKey_, sizeof(claimKey_));
  claimSaved_ = false;
  nextAt_ = clock_();
}

txsim::Payer::Claim Client::claimState() {
  std::lock_guard<std::mutex> g(lock_);
  return claim_;
}

const char *Client::failure() {
  std::lock_guard<std::mutex> g(lock_);
  return failure_;
}

// ── the network task ─────────────────────────────────────────────────────────

Client::Job Client::pick(uint32_t now, std::string &id, uint32_t &generation) {
  std::lock_guard<std::mutex> g(lock_);
  generation = generation_;
  if (recovering_ && isEnd(now, recoverAt_)) return Job::Recover;
  if (wantFinish_ && isEnd(now, finishAt_)) {
    id = claimedId_;
    return Job::Finish;
  }
  if (wantCancel_ && isEnd(now, cancelAt_)) {
    id = orphan_;
    return Job::Orphan;
  }
  if (wantClaim_ && isEnd(now, nextAt_)) {
    id = id_;
    return Job::Claim;
  }
  if (wantCreate_ && isEnd(now, nextAt_)) return Job::Create;
  if (phase_ == Phase::Waiting && isEnd(now, nextAt_)) {
    id = id_;
    return Job::Poll;
  }
  return Job::None;
}

bool Client::step() {
  const uint32_t now = clock_();
  std::string id;
  uint32_t generation = 0;
  switch (pick(now, id, generation)) {
    case Job::Recover: recover(now); return true;
    case Job::Finish: finishOrder(now); return true;
    case Job::Create: create(generation, now); return true;
    case Job::Poll: poll(id, generation, now); return true;
    case Job::Claim: claimOrder(id, generation, now); return true;
    case Job::Orphan: cancelOrder(id, "dibuang"); return true;
    default: return false;
  }
}

void Client::giveUp(uint32_t generation, const char *why) {
  std::lock_guard<std::mutex> g(lock_);
  if (generation != generation_) return;
  phase_ = Phase::Failed;
  wantCreate_ = false;
  snprintf(failure_, sizeof(failure_), "%s", why);
}

void Client::create(uint32_t generation, uint32_t now) {
  const Reply r = http_.send("POST", "/v1/orders", nullptr, nullptr);
  std::string id, state, qrText, amount, left, url;
  const bool good = r.status == 201 && jsonField(r.body, "id", id) && jsonField(r.body, "status", state) &&
                    jsonField(r.body, "qr_string", qrText) && jsonField(r.body, "amount", amount) &&
                    jsonField(r.body, "expires_in", left) && state == "pending";
  if (!good) {
    if (r.status == 401) return giveUp(generation, "Kunci perangkat ditolak server");
    if (r.status == 403) return giveUp(generation, "Server menolak sambungan ini");
    std::lock_guard<std::mutex> g(lock_);
    if (generation != generation_) return;
    if (r.status >= 400 && r.status < 500 && r.status != 429) {  // the server understood us and said no
      phase_ = Phase::Failed;
      wantCreate_ = false;
      snprintf(failure_, sizeof(failure_), "Server pembayaran bermasalah (%d)", r.status);
      return;
    }
    if (++attempts_ >= CREATE_TRIES) {
      phase_ = Phase::Failed;
      wantCreate_ = false;
      snprintf(failure_, sizeof(failure_), "Server pembayaran tidak terhubung");
      return;
    }
    nextAt_ = now + RETRY_MS;
    return;
  }

  const bool addressKept = jsonField(r.body, "qr_url", url) && url.size() <= MAX_URL && url.compare(0, 8, "https://") == 0;
  if (!addressKept) url.clear();
  const std::string &drawn = urlAsCode_ && addressKept ? url : qrText;
  if (!qr::encode(drawn.c_str(), drawn.size(), scratch_)) {
    note(2, "QR dari server tidak dapat digambar: " + std::to_string(qrText.size()) + " karakter");
    cancelOrder(id, "QR tidak dapat digambar");
    return giveUp(generation, "QR pembayaran tidak valid");
  }
  bool stale;
  {
    std::lock_guard<std::mutex> g(lock_);
    stale = generation != generation_;  // the transaction was dropped while we were asking
    if (!stale) {
      id_ = id;
      amount_ = atoi(amount.c_str());
      expiresAt_ = now + static_cast<uint32_t>(atoi(left.c_str())) * 1000;
      code_ = scratch_;
      url_ = url;
      if (++serialCounter_ == 0) ++serialCounter_;
      serial_ = serialCounter_;
      phase_ = Phase::Waiting;
      wantCreate_ = false;
      nextAt_ = now + POLL_MS;
    }
  }
  if (stale) return void(cancelOrder(id, "ditinggalkan"));
  remember(id, "", Record::Open);
  note(0, "QR pembayaran siap: order " + id + ", Rp " + amount);
}

void Client::poll(const std::string &id, uint32_t generation, uint32_t now) {
  const Reply r = http_.send("GET", ("/v1/orders/" + id).c_str(), nullptr, nullptr);
  std::string state, left;
  bool ended = false;  // the order is over for good: nothing left to tidy up after a power cut
  {
    std::lock_guard<std::mutex> g(lock_);
    if (generation != generation_) return;
    nextAt_ = now + POLL_MS;
    if (r.status == 404 || r.status == 401) {
      phase_ = Phase::Failed;
      snprintf(failure_, sizeof(failure_), "Order pembayaran hilang di server");
      ended = true;
    } else if (r.status != 200 || !jsonField(r.body, "status", state)) {
      if (++misses_ == MISSES_BEFORE_WARNING) note(1, "Server pembayaran belum menjawab, terus mencoba");
      if (isEnd(now, expiresAt_ + GRACE_MS)) {  // the server cannot be reached and the QR has run out anyway
        phase_ = Phase::Expired;
        note(1, "QR kedaluwarsa tanpa kabar dari server: order " + id_);
      }
      return;
    } else {
      misses_ = 0;
      if (state == "paid") {
        phase_ = Phase::Paid;
        note(0, "Pembayaran diterima: order " + id_);
      } else if (state == "expired" || state == "canceled") {
        phase_ = Phase::Expired;
        ended = true;
      } else if (state == "failed" || state == "refunded") {
        phase_ = Phase::Failed;
        snprintf(failure_, sizeof(failure_), "Pembayaran ditolak");
        ended = true;
      } else if (jsonField(r.body, "expires_in", left)) {
        expiresAt_ = now + static_cast<uint32_t>(atoi(left.c_str())) * 1000;  // follow the server's clock
      }
    }
  }
  if (ended) forget(id);
}

void Client::claimOrder(const std::string &id, uint32_t generation, uint32_t now) {
  std::string key;
  bool save;
  {
    std::lock_guard<std::mutex> g(lock_);
    key = claimKey_;
    save = !claimSaved_;
    claimSaved_ = true;
  }
  if (save) remember(id, key.c_str(), Record::Claiming);  // before the claim goes out: a power cut leaves its key behind
  const Reply r = http_.send("POST", ("/v1/orders/" + id + "/claim").c_str(), nullptr, key.c_str());
  bool granted = false, refused = false;
  {
    std::lock_guard<std::mutex> g(lock_);
    if (generation != generation_) return;
    if (r.status == 200) {
      claim_ = Claim::Granted;
      wantClaim_ = false;
      claimedId_ = id;
      granted = true;
      note(0, "Pembayaran dipakai: order " + id);
    } else if (r.status >= 400 && r.status < 500 && r.status != 429) {  // not paid, or already used
      claim_ = Claim::Refused;
      wantClaim_ = false;
      refused = true;
      note(2, "Pembayaran tidak dapat dipakai (" + std::to_string(r.status) + "): order " + id);
    } else {
      nextAt_ = now + 1000;  // no answer: ask again with the same key; the machine gives up after its own time
    }
  }
  if (granted) remember(id, key.c_str(), Record::Claimed);
  if (refused) forget(id);
}

// ── across power cuts ────────────────────────────────────────────────────────

void Client::remember(const std::string &id, const char *key, uint8_t stage) {
  if (!ledger_) return;
  {
    std::lock_guard<std::mutex> g(lock_);
    if (wantFinish_ && id != claimedId_) return;  // the last fill is still to be reported: its record stays
    ledgerId_ = id;
  }
  Record r;
  snprintf(r.id, sizeof(r.id), "%s", id.c_str());
  snprintf(r.key, sizeof(r.key), "%s", key);
  r.stage = stage;
  ledger_->save(r);
}

void Client::forget(const std::string &id) {
  if (!ledger_) return;
  {
    std::lock_guard<std::mutex> g(lock_);
    if (ledgerId_ != id) return;
    ledgerId_.clear();
  }
  ledger_->clear();
}

// Flash can hold anything after a bad write. A record is used only if it looks like one this code wrote:
// a known stage, and an id and key that are safe to put in a URL and a header.
static bool plain(const char *s, bool mayBeEmpty) {
  if (!*s) return mayBeEmpty;
  for (; *s; s++)
    if (!((*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || *s == '-' || *s == '_' || *s == '.')) return false;
  return true;
}

void Client::useLedger(Ledger *ledger) {
  ledger_ = ledger;
  Record found;
  if (!ledger_ || !ledger_->load(found) || found.stage == Record::None) return;
  if (found.stage > Record::Claimed || !plain(found.id, false) || !plain(found.key, found.stage != Record::Claiming)) {
    note(2, "Catatan di flash rusak, dibuang");  // nothing can be done with it, and it must not block the next boot
    ledger_->clear();
    return;
  }
  left_ = found;
  recovering_ = true;
  recoverAt_ = clock_();
  ledgerId_ = found.id;
}

// The last boot left an order behind (the power went, or the board reset, between two steps of a
// payment). Tidy it up before anything else, and say so in the log, where an operator can see it.
void Client::recover(uint32_t now) {
  const std::string id = left_.id;
  const char *path = left_.stage == Record::Open ? "/cancel" : left_.stage == Record::Claiming ? "/claim" : "/finish";
  const std::string body = left_.stage == Record::Claimed ? "{\"result\":\"interrupted\"}" : "";
  const Reply r = http_.send("POST", ("/v1/orders/" + id + path).c_str(), body.empty() ? nullptr : body.c_str(),
                             left_.stage == Record::Claiming ? left_.key : nullptr);
  const bool answered = r.status >= 0 && r.status != 429 && r.status < 500;
  if (!answered) {
    std::lock_guard<std::mutex> g(lock_);
    recoverAt_ = now + RECOVER_RETRY_MS;
    if (++recoverTries_ >= RECOVER_TRIES) {  // still there at the next boot
      recovering_ = false;
      note(2, "Sisa order dari boot sebelumnya belum bisa dibereskan: " + id);
    }
    return;
  }
  switch (left_.stage) {
    case Record::Open:
      if (r.status == 200) note(1, "Order dari boot sebelumnya dibatalkan: " + id);
      else if (r.status == 409) note(2, "PERLU REFUND: order " + id + " sudah dibayar tetapi mesin restart sebelum dipakai");
      else note(1, "Order dari boot sebelumnya tidak dikenal server: " + id);
      break;
    case Record::Claiming:
      if (r.status == 200) {  // our claim had gone through: the payment is used, the water never ran
        note(2, "PERLU REFUND: order " + id + " sudah dipakai tetapi mesin restart sebelum menuang");
        http_.send("POST", ("/v1/orders/" + id + "/finish").c_str(), "{\"result\":\"interrupted\"}", nullptr);
      } else {
        note(1, "Order dari boot sebelumnya tidak sempat dipakai: " + id);
      }
      break;
    default:
      note(2, "PERLU DICEK: order " + id + " terputus saat menuang (mesin restart)");
  }
  {
    std::lock_guard<std::mutex> g(lock_);
    recovering_ = false;
  }
  forget(id);
}

// The fill is over: tell the server how it ended. Called by the transaction when it goes back to
// the start, for a payment that was used up.
void Client::finish(bool completed) {
  std::lock_guard<std::mutex> g(lock_);
  if (claimedId_.empty()) return;
  wantFinish_ = true;
  finishResult_ = completed ? "completed" : "interrupted";
  finishTries_ = 0;
  finishAt_ = clock_();
}

void Client::finishOrder(uint32_t now) {
  std::string id, body;
  {
    std::lock_guard<std::mutex> g(lock_);
    id = claimedId_;
    body = "{\"result\":\"" + finishResult_ + "\"}";
  }
  const Reply r = http_.send("POST", ("/v1/orders/" + id + "/finish").c_str(), body.c_str(), nullptr);
  const bool answered = r.status >= 0 && r.status != 429 && r.status < 500;
  bool done = answered;
  {
    std::lock_guard<std::mutex> g(lock_);
    if (!answered) {
      finishAt_ = now + FINISH_RETRY_MS;
      if (++finishTries_ >= FINISH_TRIES) {  // the ledger still holds it: the next boot reports it
        wantFinish_ = false;
        note(2, "Hasil pengisian belum terkirim ke server: order " + id);
      }
    } else {
      wantFinish_ = false;
      claimedId_.clear();
      if (r.status != 200) note(1, "Server menolak laporan hasil pengisian (" + std::to_string(r.status) + "): order " + id);
    }
  }
  if (done) forget(id);
}

void Client::cancelOrder(const std::string &id, const char *why) {
  const Reply r = http_.send("POST", ("/v1/orders/" + id + "/cancel").c_str(), nullptr, nullptr);
  const bool answered = r.status >= 0 && r.status != 429 && r.status < 500;
  {
    std::lock_guard<std::mutex> g(lock_);
    if (answered) {
      if (orphan_ == id) wantCancel_ = false;
      note(r.status == 200 ? 0 : 1, std::string("QR ") + why + ": order " + id + " (" + std::to_string(r.status) + ")");
    } else if (orphan_ == id) {
      cancelAt_ = clock_() + 2000;
      if (++cancelTries_ >= 5) wantCancel_ = false;  // the QR runs out by itself in the end
    }
  }
  // Withdrawn (or unknown): nothing left to tidy up after a power cut. A 409 means it was paid in the
  // meantime, and then the record stays so that the next boot flags it for a refund.
  if (r.status == 200 || r.status == 404) forget(id);
}

}  // namespace pay
