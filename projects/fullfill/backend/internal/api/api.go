// Package api is the HTTP layer. Everything under /v1/orders needs a dispenser's own key
// (X-Device-Key); the only other doors are /healthz (no data) and the Midtrans webhook,
// which is checked by its signature and by asking Midtrans again.
package api

import (
	"context"
	"crypto/sha256"
	"crypto/subtle"
	"encoding/json"
	"errors"
	"io"
	"log/slog"
	"net"
	"net/http"
	"strings"
	"sync"
	"time"

	"github.com/farismnrr/Learn-Nextion/projects/fullfill/backend/internal/midtrans"
	"github.com/farismnrr/Learn-Nextion/projects/fullfill/backend/internal/orders"
)

// Options is everything the handler needs.
type Options struct {
	Service        *orders.Service
	Devices        map[string]string // dispenser id -> key
	SignatureKeys  []string          // keys that may sign a Midtrans notification
	RequireHTTPS   bool
	AdminKey       string        // opens the report of orders that need a person; empty: the report does not exist
	AttentionGrace time.Duration // how long a paid order may stay unused before the report lists it
	Log            *slog.Logger
	Now            func() time.Time
}

type server struct {
	Options
	keys    map[[32]byte]string // sha256(key) -> dispenser id: no early exit on a wrong key
	limiter *limiter
}

// New returns the whole service as one http.Handler.
func New(o Options) http.Handler {
	s := &server{Options: o, keys: map[[32]byte]string{}, limiter: newLimiter(10, time.Minute, o.Now)}
	for id, key := range o.Devices {
		s.keys[sha256.Sum256([]byte(key))] = id
	}
	mux := http.NewServeMux()
	mux.HandleFunc("GET /healthz", func(w http.ResponseWriter, _ *http.Request) { writeJSON(w, 200, map[string]bool{"ok": true}) })
	mux.HandleFunc("POST /v1/orders", s.device(s.create))
	mux.HandleFunc("GET /v1/orders/{id}", s.device(s.get))
	mux.HandleFunc("POST /v1/orders/{id}/cancel", s.device(s.cancel))
	mux.HandleFunc("POST /v1/orders/{id}/claim", s.device(s.claim))
	mux.HandleFunc("POST /v1/orders/{id}/finish", s.device(s.finish))
	mux.HandleFunc("POST /v1/midtrans/notification", s.notification)
	if o.AdminKey != "" {
		mux.HandleFunc("GET /v1/report/attention", s.admin(s.report))
		mux.HandleFunc("POST /v1/report/attention/{id}/resolve", s.admin(s.resolve))
	}
	return s.wrap(mux)
}

func writeJSON(w http.ResponseWriter, code int, v any) {
	w.Header().Set("Content-Type", "application/json")
	w.WriteHeader(code)
	_ = json.NewEncoder(w).Encode(v)
}

func fail(w http.ResponseWriter, code int, kind, msg string) {
	writeJSON(w, code, map[string]string{"error": kind, "message": msg})
}

type statusWriter struct {
	http.ResponseWriter
	code int
}

func (w *statusWriter) WriteHeader(c int) { w.code = c; w.ResponseWriter.WriteHeader(c) }

// wrap adds the checks every request gets: HTTPS only, small bodies, a log line (never the
// headers or the query), and a recover so one bug cannot take the service down.
func (s *server) wrap(next http.Handler) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		start := s.Now()
		sw := &statusWriter{ResponseWriter: w, code: 200}
		defer func() {
			if v := recover(); v != nil {
				s.Log.Error("panic", "path", r.URL.Path, "value", v)
				fail(sw, 500, "internal", "internal error")
			}
			s.Log.Info("request", "method", r.Method, "path", r.URL.Path, "status", sw.code, "ms", s.Now().Sub(start).Milliseconds())
		}()
		if s.RequireHTTPS && r.URL.Path != "/healthz" && plainHTTP(r) {
			fail(sw, http.StatusForbidden, "https_only", "use https")
			return
		}
		r.Body = http.MaxBytesReader(sw, r.Body, 64<<10)
		next.ServeHTTP(sw, r)
	})
}

type ctxKey struct{}

// device authenticates the dispenser and puts its id in the context. Too many wrong keys
// from one address in a minute and that address is blocked for the rest of the minute.
func (s *server) device(next func(http.ResponseWriter, *http.Request, string)) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		ip := clientIP(r)
		if s.limiter.blocked(ip) {
			w.Header().Set("Retry-After", "60")
			fail(w, http.StatusTooManyRequests, "rate_limited", "too many wrong keys")
			return
		}
		sum := sha256.Sum256([]byte(r.Header.Get("X-Device-Key")))
		id, ok := "", false
		for h, dev := range s.keys { // every key is compared, so timing says nothing
			if subtle.ConstantTimeCompare(h[:], sum[:]) == 1 {
				id, ok = dev, true
			}
		}
		if !ok {
			s.limiter.fail(ip)
			s.Log.Warn("wrong device key", "ip", ip)
			fail(w, http.StatusUnauthorized, "unauthorized", "missing or wrong X-Device-Key")
			return
		}
		next(w, r, id)
	}
}

// admin authenticates the operator by X-Admin-Key. It shares the wrong-key limiter with the dispensers.
func (s *server) admin(next http.HandlerFunc) http.HandlerFunc {
	want := sha256.Sum256([]byte(s.AdminKey))
	return func(w http.ResponseWriter, r *http.Request) {
		ip := clientIP(r)
		if s.limiter.blocked(ip) {
			w.Header().Set("Retry-After", "60")
			fail(w, http.StatusTooManyRequests, "rate_limited", "too many wrong keys")
			return
		}
		got := sha256.Sum256([]byte(r.Header.Get("X-Admin-Key")))
		if subtle.ConstantTimeCompare(want[:], got[:]) != 1 {
			s.limiter.fail(ip)
			s.Log.Warn("wrong admin key", "ip", ip)
			fail(w, http.StatusUnauthorized, "unauthorized", "missing or wrong X-Admin-Key")
			return
		}
		next(w, r)
	}
}

// report lists the orders a person should look at (paid but never used, used but not poured, claimed
// but never reported). Orders whose QR ran out unwatched are asked about at Midtrans first, so a
// payment nobody noticed shows up here.
func (s *server) report(w http.ResponseWriter, r *http.Request) {
	ctx, cancel := context.WithTimeout(r.Context(), 25*time.Second)
	defer cancel()
	s.Service.Reconcile(ctx)
	flags := s.Service.NeedsAttention(s.AttentionGrace)
	if flags == nil {
		flags = []orders.Flag{}
	}
	var total int64
	for _, f := range flags {
		total += f.Amount
	}
	writeJSON(w, 200, map[string]any{"count": len(flags), "amount": total, "orders": flags})
}

// resolve closes the case of one order once a person has dealt with it.
func (s *server) resolve(w http.ResponseWriter, r *http.Request) {
	o, err := s.Service.Resolve(r.PathValue("id"))
	if err != nil {
		s.problem(w, err)
		return
	}
	writeJSON(w, 200, map[string]any{"id": o.ID, "resolved": true})
}

// plainHTTP is true when the request came in over http before the proxy. Cloudflare says so in
// CF-Visitor, other proxies in X-Forwarded-Proto.
func plainHTTP(r *http.Request) bool {
	return r.Header.Get("X-Forwarded-Proto") == "http" || strings.Contains(r.Header.Get("CF-Visitor"), `"scheme":"http"`)
}

// clientIP is the address the rate limit is counted on. Headers are believed only when the
// request comes from a proxy on this machine (Caddy or cloudflared), and then only the
// parts the proxy itself wrote: Cloudflare's CF-Connecting-IP, or the LAST X-Forwarded-For
// entry (the one the nearest proxy appended). The first entry is whatever the caller sent,
// so trusting it would let anyone dodge the limit by changing it.
func clientIP(r *http.Request) string {
	host, _, err := net.SplitHostPort(r.RemoteAddr)
	if err != nil {
		host = r.RemoteAddr
	}
	if ip := net.ParseIP(host); ip != nil && ip.IsLoopback() {
		if cf := strings.TrimSpace(r.Header.Get("CF-Connecting-IP")); net.ParseIP(cf) != nil {
			return cf
		}
		if xff := r.Header.Get("X-Forwarded-For"); xff != "" {
			last := strings.TrimSpace(xff[strings.LastIndex(xff, ",")+1:])
			if net.ParseIP(last) != nil {
				return last
			}
		}
	}
	return host
}

type limiter struct {
	mu    sync.Mutex
	max   int
	every time.Duration
	now   func() time.Time
	hits  map[string][]time.Time
}

func newLimiter(max int, every time.Duration, now func() time.Time) *limiter {
	return &limiter{max: max, every: every, now: now, hits: map[string][]time.Time{}}
}

func (l *limiter) recent(ip string) []time.Time {
	cut := l.now().Add(-l.every)
	var keep []time.Time
	for _, t := range l.hits[ip] {
		if t.After(cut) {
			keep = append(keep, t)
		}
	}
	if len(keep) == 0 {
		delete(l.hits, ip)
	} else {
		l.hits[ip] = keep
	}
	return keep
}

func (l *limiter) blocked(ip string) bool {
	l.mu.Lock()
	defer l.mu.Unlock()
	return len(l.recent(ip)) >= l.max
}

func (l *limiter) fail(ip string) {
	l.mu.Lock()
	defer l.mu.Unlock()
	l.recent(ip)
	l.hits[ip] = append(l.hits[ip], l.now())
}

type orderView struct {
	ID        string `json:"id"`
	Status    string `json:"status"`
	Amount    int64  `json:"amount"`
	Currency  string `json:"currency"`
	QRString  string `json:"qr_string,omitempty"` // only while it can still be paid
	QRURL     string `json:"qr_url,omitempty"`    // Midtrans' picture of the same QR: what its sandbox simulator wants
	ExpiresIn int    `json:"expires_in"`          // seconds left, so the dispenser needs no clock
	PaidAt    string `json:"paid_at,omitempty"`
	Result    string `json:"result,omitempty"` // how a claimed fill ended
}

func (s *server) view(o orders.Order) orderView {
	v := orderView{ID: o.ID, Status: string(o.Status), Amount: o.Amount, Currency: "IDR"}
	if o.Status == orders.Pending {
		v.QRString = o.QRString
		v.QRURL = o.QRImageURL
		if left := o.ExpiresAt.Sub(s.Now()); left > 0 {
			v.ExpiresIn = int(left.Seconds())
		}
	}
	v.Result = o.Result
	if !o.PaidAt.IsZero() {
		v.PaidAt = o.PaidAt.UTC().Format(time.RFC3339)
	}
	return v
}

// own runs act on the order only if it belongs to this dispenser. The check comes first:
// anything that is not the caller's own order is "not found", and nothing has been touched.
func (s *server) own(w http.ResponseWriter, r *http.Request, device string, act func(id string) (orders.Order, error)) (orders.Order, bool) {
	id := r.PathValue("id")
	if owner, ok := s.Service.Owner(id); !ok || owner != device {
		s.problem(w, orders.ErrNotFound)
		return orders.Order{}, false
	}
	o, err := act(id)
	if err != nil {
		s.problem(w, err)
		return orders.Order{}, false
	}
	return o, true
}

func (s *server) problem(w http.ResponseWriter, err error) {
	switch {
	case errors.Is(err, orders.ErrNotFound), errors.Is(err, midtrans.ErrNotFound):
		fail(w, 404, "not_found", "no such order")
	case errors.Is(err, orders.ErrNotPaid):
		fail(w, 409, "not_paid", "the order is not paid")
	case errors.Is(err, orders.ErrAlreadyClaimed):
		fail(w, 409, "already_claimed", "the order was already used")
	case errors.Is(err, orders.ErrNotClaimed):
		fail(w, 409, "not_claimed", "the order was not claimed")
	case errors.Is(err, orders.ErrAlreadyEnded):
		fail(w, 409, "already_ended", "the order already ended another way")
	case errors.Is(err, orders.ErrBadResult):
		fail(w, 400, "bad_request", "result must be completed or interrupted")
	case errors.Is(err, orders.ErrCannotCancel):
		fail(w, 409, "cannot_cancel", "the order is already paid")
	default:
		s.Log.Error("request failed", "err", err)
		fail(w, 502, "upstream", "payment service unavailable, try again")
	}
}

func (s *server) create(w http.ResponseWriter, r *http.Request, device string) {
	ctx, cancel := context.WithTimeout(r.Context(), 20*time.Second)
	defer cancel()
	o, err := s.Service.Create(ctx, device)
	if err != nil {
		s.problem(w, err)
		return
	}
	writeJSON(w, http.StatusCreated, s.view(o))
}

func (s *server) get(w http.ResponseWriter, r *http.Request, device string) {
	ctx, cancel := context.WithTimeout(r.Context(), 20*time.Second)
	defer cancel()
	if o, ok := s.own(w, r, device, func(id string) (orders.Order, error) { return s.Service.Get(ctx, id) }); ok {
		writeJSON(w, 200, s.view(o))
	}
}

func (s *server) cancel(w http.ResponseWriter, r *http.Request, device string) {
	ctx, cancel := context.WithTimeout(r.Context(), 20*time.Second)
	defer cancel()
	if o, ok := s.own(w, r, device, func(id string) (orders.Order, error) { return s.Service.Cancel(ctx, id) }); ok {
		writeJSON(w, 200, s.view(o))
	}
}

// validKey is what an Idempotency-Key may look like: short, and nothing that needs escaping.
func validKey(k string) bool {
	if len(k) < 8 || len(k) > 64 {
		return false
	}
	for _, c := range k {
		if !(c >= '0' && c <= '9' || c >= 'a' && c <= 'z' || c >= 'A' && c <= 'Z' || c == '-' || c == '_' || c == '.') {
			return false
		}
	}
	return true
}

// claim uses the payment up. With an Idempotency-Key, asking again after a lost answer gets the
// same success again (and the header Idempotent-Replayed), not a refusal.
func (s *server) claim(w http.ResponseWriter, r *http.Request, device string) {
	key := r.Header.Get("Idempotency-Key")
	if key != "" && !validKey(key) {
		fail(w, 400, "bad_request", "Idempotency-Key must be 8 to 64 letters, digits, - _ .")
		return
	}
	replayed := false
	if o, ok := s.own(w, r, device, func(id string) (orders.Order, error) {
		o, again, err := s.Service.Claim(id, key)
		replayed = again
		return o, err
	}); ok {
		if replayed {
			w.Header().Set("Idempotent-Replayed", "true")
		}
		writeJSON(w, 200, s.view(o))
	}
}

// finish: the dispenser says how a claimed fill ended, {"result":"completed"|"interrupted"}.
func (s *server) finish(w http.ResponseWriter, r *http.Request, device string) {
	var in struct {
		Result string `json:"result"`
	}
	if err := json.NewDecoder(io.LimitReader(r.Body, 1024)).Decode(&in); err != nil {
		fail(w, 400, "bad_request", "send {\"result\":\"completed\"} or {\"result\":\"interrupted\"}")
		return
	}
	if o, ok := s.own(w, r, device, func(id string) (orders.Order, error) { return s.Service.Finish(id, in.Result) }); ok {
		writeJSON(w, 200, s.view(o))
	}
}

// notification is Midtrans' webhook. A bad signature is rejected; a good one only makes us
// ask Midtrans for the real state, so the body is never trusted for anything but the id.
func (s *server) notification(w http.ResponseWriter, r *http.Request) {
	var n struct {
		OrderID     string `json:"order_id"`
		StatusCode  string `json:"status_code"`
		GrossAmount string `json:"gross_amount"`
		Signature   string `json:"signature_key"`
	}
	if err := json.NewDecoder(r.Body).Decode(&n); err != nil || n.OrderID == "" {
		fail(w, 400, "bad_request", "not a Midtrans notification")
		return
	}
	if !midtrans.SignatureValid(n.OrderID, n.StatusCode, n.GrossAmount, n.Signature, s.SignatureKeys...) {
		s.Log.Warn("notification with a bad signature", "ip", clientIP(r))
		fail(w, http.StatusForbidden, "bad_signature", "signature does not match")
		return
	}
	ctx, cancel := context.WithTimeout(r.Context(), 20*time.Second)
	defer cancel()
	_, err := s.Service.Sync(ctx, n.OrderID)
	switch {
	case err == nil, errors.Is(err, orders.ErrNotFound), errors.Is(err, orders.ErrAmountMismatch):
		writeJSON(w, 200, map[string]bool{"ok": true}) // answered: retrying will not change it
	default:
		s.problem(w, err) // 502: Midtrans retries later
	}
}
