package api_test

import (
	"crypto/sha512"
	"encoding/hex"
	"encoding/json"
	"io"
	"log/slog"
	"net/http"
	"net/http/httptest"
	"strings"
	"sync"
	"testing"
	"time"

	"github.com/farismnrr/Learn-Nextion/projects/fullfill/backend/internal/api"
	"github.com/farismnrr/Learn-Nextion/projects/fullfill/backend/internal/midtrans"
	"github.com/farismnrr/Learn-Nextion/projects/fullfill/backend/internal/midtranstest"
	"github.com/farismnrr/Learn-Nextion/projects/fullfill/backend/internal/orders"
)

const (
	serverKey = "SB-Mid-server-test"
	sigKey    = "SB-Mid-server-second"
	key1      = "0123456789abcdef0123456789abcdef"
	key2      = "fedcba9876543210fedcba9876543210"
)

const adminKey = "admin-key-0123456789abcdefghij"

type rig struct {
	last http.Header // headers of the last answer
	h    http.Handler
	fake *midtranstest.Fake
	mu   sync.Mutex
	t    time.Time
}

func (r *rig) now() time.Time { r.mu.Lock(); defer r.mu.Unlock(); return r.t }
func (r *rig) add(d time.Duration) {
	r.mu.Lock()
	defer r.mu.Unlock()
	r.t = r.t.Add(d)
}

func newRig(t *testing.T, requireHTTPS bool) *rig {
	t.Helper()
	r := &rig{t: time.Date(2026, 12, 18, 10, 0, 0, 0, time.UTC), fake: midtranstest.New(t, serverKey)}
	log := slog.New(slog.NewTextHandler(io.Discard, nil))
	store, err := orders.OpenStore(t.TempDir(), r.now())
	if err != nil {
		t.Fatal(err)
	}
	gw := midtrans.New(false, serverKey).WithBaseURL(r.fake.URL)
	svc := orders.NewService(store, gw, 2000, 5*time.Minute, log, r.now)
	r.h = api.New(api.Options{
		Service: svc, Devices: map[string]string{"fullfill-01": key1, "fullfill-02": key2},
		SignatureKeys: []string{serverKey, sigKey}, RequireHTTPS: requireHTTPS, Log: log, Now: r.now,
		AdminKey: adminKey, AttentionGrace: time.Minute,
	})
	return r
}

func (r *rig) call(method, path, key, body string, hdr ...string) (int, map[string]any) {
	req := httptest.NewRequest(method, path, strings.NewReader(body))
	req.RemoteAddr = "203.0.113.9:4000"
	if key != "" {
		req.Header.Set("X-Device-Key", key)
	}
	for i := 0; i+1 < len(hdr); i += 2 {
		req.Header.Set(hdr[i], hdr[i+1])
	}
	w := httptest.NewRecorder()
	r.h.ServeHTTP(w, req)
	r.last = w.Header()
	var out map[string]any
	_ = json.Unmarshal(w.Body.Bytes(), &out)
	return w.Code, out
}

func sign(order, code, gross, k string) string {
	sum := sha512.Sum512([]byte(order + code + gross + k))
	return hex.EncodeToString(sum[:])
}

func notify(order, gross, k string) string {
	b, _ := json.Marshal(map[string]string{
		"order_id": order, "status_code": "200", "gross_amount": gross, "signature_key": sign(order, "200", gross, k),
		"transaction_status": "settlement", "extra": "ignored",
	})
	return string(b)
}

func TestHealthIsOpenAndEmpty(t *testing.T) {
	r := newRig(t, true)
	code, body := r.call("GET", "/healthz", "", "", "X-Forwarded-Proto", "http")
	if code != 200 || body["ok"] != true || len(body) != 1 {
		t.Fatalf("%d %v", code, body)
	}
}

func TestEveryOrderRouteNeedsAKey(t *testing.T) {
	for _, c := range [][2]string{{"POST", "/v1/orders"}, {"GET", "/v1/orders/x"}, {"POST", "/v1/orders/x/cancel"}, {"POST", "/v1/orders/x/claim"}, {"POST", "/v1/orders/x/finish"}} {
		r := newRig(t, false) // a fresh rig per route: three wrong keys each, under the limit
		for _, key := range []string{"", "wrong", key1 + "x"} {
			if code, _ := r.call(c[0], c[1], key, ""); code != 401 {
				t.Errorf("%s %s with key %q: %d, want 401", c[0], c[1], key, code)
			}
		}
	}
}

func TestWrongKeysAreRateLimited(t *testing.T) {
	r := newRig(t, false)
	for i := 0; i < 10; i++ {
		if code, _ := r.call("POST", "/v1/orders", "wrong", ""); code != 401 {
			t.Fatalf("try %d: %d", i, code)
		}
	}
	if code, _ := r.call("POST", "/v1/orders", key1, ""); code != 429 {
		t.Fatalf("even the right key is refused while the address is blocked, got %d", code)
	}
	if code, _ := r.call("POST", "/v1/orders", key1, "", "X-Forwarded-For", "198.51.100.1"); code != 429 {
		t.Fatal("X-Forwarded-For must not unblock an address that is not a local proxy")
	}
	r.add(61 * time.Second)
	if code, _ := r.call("POST", "/v1/orders", key1, ""); code != 201 {
		t.Fatalf("the block must lift after a minute, got %d", code)
	}
}

func (r *rig) viaProxy(key string, hdr ...string) int {
	req := httptest.NewRequest("POST", "/v1/orders", nil)
	req.RemoteAddr = "127.0.0.1:5000"
	req.Header.Set("X-Device-Key", key)
	for i := 0; i+1 < len(hdr); i += 2 {
		req.Header.Set(hdr[i], hdr[i+1])
	}
	w := httptest.NewRecorder()
	r.h.ServeHTTP(w, req)
	return w.Code
}

func TestLimitUsesWhatTheProxyWrote(t *testing.T) {
	r := newRig(t, false)
	// Cloudflare: CF-Connecting-IP is the client, whatever X-Forwarded-For starts with.
	for i := 0; i < 10; i++ {
		r.viaProxy("wrong", "CF-Connecting-IP", "198.51.100.7", "X-Forwarded-For", "203.0.113."+string(rune('1'+i)))
	}
	if r.viaProxy(key1, "CF-Connecting-IP", "198.51.100.7") != 429 {
		t.Fatal("the real client behind the proxy must be blocked, however it spoofs X-Forwarded-For")
	}
	if r.viaProxy(key1, "CF-Connecting-IP", "198.51.100.8") != 201 {
		t.Fatal("other clients must not be blocked with it")
	}
}

func TestLimitFallsBackToTheLastForwardedAddress(t *testing.T) {
	r := newRig(t, false)
	for i := 0; i < 10; i++ { // the caller invents the first entry; the proxy appended the last
		r.viaProxy("wrong", "X-Forwarded-For", "10.9.9."+string(rune('1'+i))+", 198.51.100.50")
	}
	if r.viaProxy(key1, "X-Forwarded-For", "10.1.1.1, 198.51.100.50") != 429 {
		t.Fatal("the proxy's own entry must be what is counted")
	}
	if r.viaProxy(key1, "X-Forwarded-For", "garbage") != 201 || r.viaProxy(key1, "CF-Connecting-IP", "not-an-ip") != 201 {
		t.Fatal("unparseable headers fall back to the socket address, which is not blocked here")
	}
}

func TestHTTPSOnly(t *testing.T) {
	r := newRig(t, true)
	if code, body := r.call("POST", "/v1/orders", key1, "", "X-Forwarded-Proto", "http"); code != 403 || body["error"] != "https_only" {
		t.Fatalf("%d %v", code, body)
	}
	if code, body := r.call("POST", "/v1/orders", key1, "", "CF-Visitor", `{"scheme":"http"}`); code != 403 || body["error"] != "https_only" {
		t.Fatalf("Cloudflare's own header must count too: %d %v", code, body)
	}
	if code, _ := r.call("POST", "/v1/orders", key1, "", "X-Forwarded-Proto", "https", "CF-Visitor", `{"scheme":"https"}`); code != 201 {
		t.Fatalf("got %d", code)
	}
}

func TestPaymentFlow(t *testing.T) {
	r := newRig(t, false)
	code, o := r.call("POST", "/v1/orders", key1, "")
	if code != 201 || o["status"] != "pending" || o["amount"] != float64(2000) || o["currency"] != "IDR" {
		t.Fatalf("%d %v", code, o)
	}
	id := o["id"].(string)
	if url, _ := o["qr_url"].(string); !strings.HasPrefix(url, "http") || !strings.Contains(url, o["id"].(string)) {
		t.Fatalf("a new order carries the QR picture's address: %v", o)
	}
	if !strings.HasPrefix(o["qr_string"].(string), "0002") || o["expires_in"].(float64) < 290 {
		t.Fatalf("the dispenser needs the QR text and the time left: %v", o)
	}
	if _, again := r.call("POST", "/v1/orders", key1, ""); again["id"] != id {
		t.Fatal("a retry must return the same order")
	}

	r.add(5 * time.Second)
	if _, got := r.call("GET", "/v1/orders/"+id, key1, ""); got["status"] != "pending" {
		t.Fatalf("%v", got)
	}
	if code, _ := r.call("POST", "/v1/orders/"+id+"/claim", key1, ""); code != 409 {
		t.Fatalf("claiming before paying must be refused, got %d", code)
	}

	r.fake.SetState(id, "settlement")
	r.add(5 * time.Second)
	_, paid := r.call("GET", "/v1/orders/"+id, key1, "")
	if paid["status"] != "paid" || paid["paid_at"] == nil || paid["qr_string"] != nil || paid["qr_url"] != nil {
		t.Fatalf("a paid order shows no QR: %v", paid)
	}
	if code, c := r.call("POST", "/v1/orders/"+id+"/claim", key1, ""); code != 200 || c["status"] != "claimed" {
		t.Fatalf("%d %v", code, c)
	}
	if code, c := r.call("POST", "/v1/orders/"+id+"/claim", key1, ""); code != 409 || c["error"] != "already_claimed" {
		t.Fatalf("%d %v", code, c)
	}
	if code, c := r.call("POST", "/v1/orders/"+id+"/cancel", key1, ""); code != 409 || c["error"] != "cannot_cancel" {
		t.Fatalf("%d %v", code, c)
	}
}

func TestOneDispenserCannotTouchAnothersOrder(t *testing.T) {
	r := newRig(t, false)
	_, o := r.call("POST", "/v1/orders", key1, "")
	id := o["id"].(string)
	r.fake.SetState(id, "settlement")
	r.add(5 * time.Second)
	for _, c := range [][2]string{{"GET", ""}, {"POST", "/cancel"}, {"POST", "/claim"}} {
		if code, _ := r.call(c[0], "/v1/orders/"+id+c[1], key2, ""); code != 404 {
			t.Errorf("%s%s with another dispenser's key: %d, want 404", c[0], c[1], code)
		}
	}
	if _, mine := r.call("GET", "/v1/orders/"+id, key1, ""); mine["status"] != "paid" {
		t.Fatalf("the other dispenser's attempts must have changed nothing: %v", mine)
	}
	if code, _ := r.call("POST", "/v1/orders/"+id+"/claim", key1, ""); code != 200 {
		t.Fatalf("the owner can still claim it, got %d", code)
	}
	if _, b := r.call("POST", "/v1/orders", key2, ""); b["id"] == id {
		t.Fatal("the second dispenser must get its own order")
	}
}

func TestCancel(t *testing.T) {
	r := newRig(t, false)
	_, o := r.call("POST", "/v1/orders", key1, "")
	code, c := r.call("POST", "/v1/orders/"+o["id"].(string)+"/cancel", key1, "")
	if code != 200 || c["status"] != "canceled" {
		t.Fatalf("%d %v", code, c)
	}
	if code, _ := r.call("GET", "/v1/orders/ff-missing", key1, ""); code != 404 {
		t.Fatalf("got %d", code)
	}
}

func TestGatewayFailureIsABadGateway(t *testing.T) {
	r := newRig(t, false)
	r.fake.FailCharge = true
	if code, b := r.call("POST", "/v1/orders", key1, ""); code != 502 || b["error"] != "upstream" {
		t.Fatalf("%d %v", code, b)
	}
}

func TestWebhook(t *testing.T) {
	r := newRig(t, true)
	_, o := r.call("POST", "/v1/orders", key1, "")
	id := o["id"].(string)

	if code, _ := r.call("POST", "/v1/midtrans/notification", "", notify(id, "2000.00", "SB-Mid-server-forged")); code != 403 {
		t.Fatalf("a forged signature must be refused, got %d", code)
	}
	if _, got := r.call("GET", "/v1/orders/"+id, key1, ""); got["status"] != "pending" {
		t.Fatal("a forged notification must change nothing")
	}
	// Signed correctly but Midtrans says it is not paid: the body is not trusted.
	if code, _ := r.call("POST", "/v1/midtrans/notification", "", notify(id, "2000.00", serverKey)); code != 200 {
		t.Fatalf("got %d", code)
	}
	if _, got := r.call("GET", "/v1/orders/"+id, key1, ""); got["status"] != "pending" {
		t.Fatal("a notification only makes us ask Midtrans, which says pending")
	}
	r.fake.SetState(id, "settlement")
	// The webhook cannot send X-Device-Key and does not come through the proxy as https only
	// matters for device routes: Midtrans posts over https, so the header says so.
	if code, _ := r.call("POST", "/v1/midtrans/notification", "", notify(id, "2000.00", sigKey), "X-Forwarded-Proto", "https"); code != 200 {
		t.Fatalf("the second key may sign too, got %d", code)
	}
	r.add(time.Second)
	if _, got := r.call("GET", "/v1/orders/"+id, key1, ""); got["status"] != "paid" {
		t.Fatalf("%v", got)
	}
}

func TestWebhookEdgeCases(t *testing.T) {
	r := newRig(t, false)
	if code, _ := r.call("POST", "/v1/midtrans/notification", "", "not json"); code != 400 {
		t.Fatalf("got %d", code)
	}
	if code, _ := r.call("POST", "/v1/midtrans/notification", "", `{"order_id":""}`); code != 400 {
		t.Fatalf("got %d", code)
	}
	if code, _ := r.call("POST", "/v1/midtrans/notification", "", notify("ff-unknown", "1.00", serverKey)); code != 200 {
		t.Fatalf("Midtrans' own test notifications must be answered, got %d", code)
	}
	_, o := r.call("POST", "/v1/orders", key1, "")
	id := o["id"].(string)
	r.fake.SetAmount(id, 1)
	r.fake.SetState(id, "settlement")
	if code, _ := r.call("POST", "/v1/midtrans/notification", "", notify(id, "1.00", serverKey)); code != 200 {
		t.Fatalf("a mismatch is answered (and logged), got %d", code)
	}
	r.add(5 * time.Second)
	if _, got := r.call("GET", "/v1/orders/"+id, key1, ""); got["status"] != "pending" {
		t.Fatalf("a short payment must not count: %v", got)
	}
	r.fake.Down = true
	if code, _ := r.call("POST", "/v1/midtrans/notification", "", notify(id, "1.00", serverKey)); code != 502 {
		t.Fatalf("Midtrans down must give a retryable error, got %d", code)
	}
}

func TestBodyIsLimited(t *testing.T) {
	r := newRig(t, false)
	if code, _ := r.call("POST", "/v1/midtrans/notification", "", strings.Repeat("x", 100<<10)); code != 400 {
		t.Fatalf("an oversized body must be refused, got %d", code)
	}
}

func TestClaimWithAKeyCanBeAskedAgainAfterALostAnswer(t *testing.T) {
	r := newRig(t, false)
	_, o := r.call("POST", "/v1/orders", key1, "")
	id := o["id"].(string)
	r.fake.SetState(id, "settlement")
	r.add(5 * time.Second)
	r.call("GET", "/v1/orders/"+id, key1, "") // the poll that sees it paid

	path := "/v1/orders/" + id + "/claim"
	if code, c := r.call("POST", path, key1, "", "Idempotency-Key", "bad key!"); code != 400 || c["error"] != "bad_request" {
		t.Fatalf("a key with odd characters is refused before anything is used: %d %v", code, c)
	}
	if code, _ := r.call("POST", path, key1, "", "Idempotency-Key", "short"); code != 400 {
		t.Fatalf("too short: %d", code)
	}
	if code, _ := r.call("POST", path, key1, "", "Idempotency-Key", strings.Repeat("a", 65)); code != 400 {
		t.Fatalf("too long: %d", code)
	}
	code, first := r.call("POST", path, key1, "", "Idempotency-Key", "claim-0001-aaaa")
	if code != 200 || first["status"] != "claimed" || r.last.Get("Idempotent-Replayed") != "" {
		t.Fatalf("the first claim: %d %v %v", code, first, r.last)
	}
	code, again := r.call("POST", path, key1, "", "Idempotency-Key", "claim-0001-aaaa")
	if code != 200 || again["status"] != "claimed" || r.last.Get("Idempotent-Replayed") != "true" {
		t.Fatalf("the same key gets the same success, marked as a replay: %d %v %v", code, again, r.last)
	}
	if code, c := r.call("POST", path, key1, "", "Idempotency-Key", "claim-0002-bbbb"); code != 409 || c["error"] != "already_claimed" {
		t.Fatalf("another key is refused: %d %v", code, c)
	}
	if code, _ := r.call("POST", path, key2, "", "Idempotency-Key", "claim-0001-aaaa"); code != 404 {
		t.Fatalf("another dispenser cannot replay it, it does not even see the order: %d", code)
	}
}

func TestFinishOverHTTP(t *testing.T) {
	r := newRig(t, false)
	_, o := r.call("POST", "/v1/orders", key1, "")
	id := o["id"].(string)
	path := "/v1/orders/" + id + "/finish"
	if code, c := r.call("POST", path, key1, `{"result":"completed"}`); code != 409 || c["error"] != "not_claimed" {
		t.Fatalf("not claimed yet: %d %v", code, c)
	}
	r.fake.SetState(id, "settlement")
	r.add(5 * time.Second)
	r.call("GET", "/v1/orders/"+id, key1, "")
	r.call("POST", "/v1/orders/"+id+"/claim", key1, "")
	for _, bad := range []string{"", "not json", `{"result":"fine"}`, `{}`} {
		if code, c := r.call("POST", path, key1, bad); code != 400 || c["error"] != "bad_request" {
			t.Fatalf("%q: %d %v", bad, code, c)
		}
	}
	if code, _ := r.call("POST", path, key2, `{"result":"completed"}`); code != 404 {
		t.Fatalf("another dispenser cannot finish it: %d", code)
	}
	if code, c := r.call("POST", path, key1, `{"result":"completed"}`); code != 200 || c["result"] != "completed" {
		t.Fatalf("%d %v", code, c)
	}
	if code, _ := r.call("POST", path, key1, `{"result":"completed"}`); code != 200 {
		t.Fatalf("the same again: %d", code)
	}
	if code, c := r.call("POST", path, key1, `{"result":"interrupted"}`); code != 409 || c["error"] != "already_ended" {
		t.Fatalf("%d %v", code, c)
	}
	if code, _ := r.call("POST", path, "", `{"result":"completed"}`); code != 401 {
		t.Fatalf("no key: %d", code)
	}
}

func TestTheReportNeedsTheAdminKeyAndListsWhatAPersonMustLookAt(t *testing.T) {
	r := newRig(t, false)
	if code, c := r.call("GET", "/v1/report/attention", "", ""); code != 401 || c["error"] != "unauthorized" {
		t.Fatalf("no key: %d %v", code, c)
	}
	if code, _ := r.call("GET", "/v1/report/attention", "", "", "X-Admin-Key", key1); code != 401 {
		t.Fatalf("a dispenser's key must not open the report: %d", code)
	}
	if code, c := r.call("GET", "/v1/report/attention", "", "", "X-Admin-Key", adminKey); code != 200 || c["count"].(float64) != 0 {
		t.Fatalf("nothing to report yet: %d %v", code, c)
	}

	// paid, and nobody ever claims it
	_, o := r.call("POST", "/v1/orders", key1, "")
	id := o["id"].(string)
	r.fake.SetState(id, "settlement")
	r.add(5 * time.Second)
	r.call("GET", "/v1/orders/"+id, key1, "")
	r.add(30 * time.Second)
	if _, c := r.call("GET", "/v1/report/attention", "", "", "X-Admin-Key", adminKey); c["count"].(float64) != 0 {
		t.Fatalf("a fresh payment is given its grace: %v", c)
	}
	r.add(2 * time.Minute)
	code, c := r.call("GET", "/v1/report/attention", "", "", "X-Admin-Key", adminKey)
	list, _ := c["orders"].([]any)
	if code != 200 || len(list) != 1 || c["amount"].(float64) != 2000 {
		t.Fatalf("%d %v", code, c)
	}
	first := list[0].(map[string]any)
	if first["id"] != id || first["reason"] != "paid_unused" || first["device_id"] != "fullfill-01" {
		t.Fatalf("%v", first)
	}

	// a person closes the case
	if code, _ := r.call("POST", "/v1/report/attention/"+id+"/resolve", "", ""); code != 401 {
		t.Fatalf("closing a case needs the key too: %d", code)
	}
	if code, _ := r.call("POST", "/v1/report/attention/ff-unknown/resolve", "", "", "X-Admin-Key", adminKey); code != 404 {
		t.Fatalf("%d", code)
	}
	if code, c := r.call("POST", "/v1/report/attention/"+id+"/resolve", "", "", "X-Admin-Key", adminKey); code != 200 || c["resolved"] != true {
		t.Fatalf("%d %v", code, c)
	}
	if _, c := r.call("GET", "/v1/report/attention", "", "", "X-Admin-Key", adminKey); c["count"].(float64) != 0 {
		t.Fatalf("a resolved case is gone: %v", c)
	}
}

func TestWrongAdminKeysAreRateLimited(t *testing.T) {
	r := newRig(t, false)
	for i := 0; i < 10; i++ {
		r.call("GET", "/v1/report/attention", "", "", "X-Admin-Key", "wrong")
	}
	if code, c := r.call("GET", "/v1/report/attention", "", "", "X-Admin-Key", adminKey); code != 429 || c["error"] != "rate_limited" {
		t.Fatalf("a guessing client is blocked even with the right key: %d %v", code, c)
	}
}

func TestWithoutAnAdminKeyThereIsNoReport(t *testing.T) {
	log := slog.New(slog.NewTextHandler(io.Discard, nil))
	store, err := orders.OpenStore(t.TempDir(), time.Now())
	if err != nil {
		t.Fatal(err)
	}
	fake := midtranstest.New(t, serverKey)
	svc := orders.NewService(store, midtrans.New(false, serverKey).WithBaseURL(fake.URL), 2000, 5*time.Minute, log, time.Now)
	h := api.New(api.Options{Service: svc, Devices: map[string]string{"fullfill-01": key1}, SignatureKeys: []string{serverKey}, Log: log, Now: time.Now})
	for _, path := range []string{"/v1/report/attention"} {
		w := httptest.NewRecorder()
		req := httptest.NewRequest("GET", path, nil)
		req.Header.Set("X-Admin-Key", "")
		h.ServeHTTP(w, req)
		if w.Code != 404 && w.Code != 405 {
			t.Fatalf("the report must not exist: %d", w.Code)
		}
	}
}

func TestABugInAHandlerBecomesA500NotACrash(t *testing.T) {
	log := slog.New(slog.NewTextHandler(io.Discard, nil))
	// no Service at all: the handler dereferences nil, which is exactly the kind of bug this guards against
	h := api.New(api.Options{Devices: map[string]string{"fullfill-01": key1}, Log: log, Now: time.Now})
	req := httptest.NewRequest("POST", "/v1/orders", nil)
	req.RemoteAddr = "203.0.113.9:4000"
	req.Header.Set("X-Device-Key", key1)
	w := httptest.NewRecorder()
	h.ServeHTTP(w, req)
	if w.Code != 500 || !strings.Contains(w.Body.String(), "internal") {
		t.Fatalf("%d %s", w.Code, w.Body.String())
	}
	if req2 := httptest.NewRequest("GET", "/healthz", nil); true {
		w2 := httptest.NewRecorder()
		h.ServeHTTP(w2, req2)
		if w2.Code != 200 {
			t.Fatal("and the service keeps answering")
		}
	}
}

func TestWhoIsCallingWhenTheAddressIsOdd(t *testing.T) {
	r := newRig(t, false)
	for i := 0; i < 10; i++ { // a client with no port in its address still counts as one caller
		req := httptest.NewRequest("GET", "/v1/orders/x", nil)
		req.RemoteAddr = "not-an-address"
		req.Header.Set("X-Device-Key", "wrong")
		r.h.ServeHTTP(httptest.NewRecorder(), req)
	}
	req := httptest.NewRequest("GET", "/v1/orders/x", nil)
	req.RemoteAddr = "not-an-address"
	req.Header.Set("X-Device-Key", key1)
	w := httptest.NewRecorder()
	r.h.ServeHTTP(w, req)
	if w.Code != 429 {
		t.Fatalf("ten wrong keys from one address block it, whatever the address looks like: %d", w.Code)
	}
}
