// Package contract checks that the firmware's payment client and this backend understand each other.
//
// The firmware's own code (esp32/lib/payclient, compiled for the computer as esp32/contract/harness.cpp)
// runs against the real handlers of this service, with the fake Midtrans standing in for the bank. The
// unit tests on both sides use stand-ins for the other; this is the one place where the real wire format
// of one meets the real parsing of the other. It is skipped unless FULLFILL_HARNESS names the built
// harness, so a plain `go test ./...` stays self-contained. CI builds the harness and sets it.
package contract_test

import (
	"bufio"
	"context"
	"encoding/json"
	"io"
	"log/slog"
	"net/http"
	"net/http/httptest"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"github.com/farismnrr/Learn-Nextion/projects/fullfill/backend/internal/api"
	"github.com/farismnrr/Learn-Nextion/projects/fullfill/backend/internal/midtrans"
	"github.com/farismnrr/Learn-Nextion/projects/fullfill/backend/internal/midtranstest"
	"github.com/farismnrr/Learn-Nextion/projects/fullfill/backend/internal/orders"
)

const (
	serverKey = "SB-Mid-server-contract"
	deviceKey = "contract-device-key-0123456789abcdef"
	adminKey  = "contract-admin-key-0123456789abcdef"
)

type world struct {
	t       *testing.T
	harness string
	url     string
	fake    *midtranstest.Fake
}

func newWorld(t *testing.T) *world {
	t.Helper()
	harness := os.Getenv("FULLFILL_HARNESS")
	if harness == "" {
		t.Skip("FULLFILL_HARNESS is not set: build esp32/contract/harness.cpp and point it there")
	}
	w := &world{t: t, harness: harness, fake: midtranstest.New(t, serverKey)}
	log := slog.New(slog.NewTextHandler(io.Discard, nil))
	store, err := orders.OpenStore(t.TempDir(), time.Now())
	if err != nil {
		t.Fatal(err)
	}
	gw := midtrans.New(false, serverKey).WithBaseURL(w.fake.URL)
	svc := orders.NewService(store, gw, 2000, 5*time.Minute, log, time.Now)
	srv := httptest.NewServer(api.New(api.Options{
		Service: svc, Devices: map[string]string{"fullfill-contract": deviceKey},
		SignatureKeys: []string{serverKey}, Log: log, Now: time.Now,
		AdminKey: adminKey, AttentionGrace: 0,
	}))
	t.Cleanup(srv.Close)
	w.url = srv.URL
	return w
}

// run starts the harness and hands every line it prints to `on`; it returns all of them.
func (w *world) run(ledger, scenario string, on func(line string)) []string {
	w.t.Helper()
	ctx, cancel := context.WithTimeout(context.Background(), 90*time.Second)
	defer cancel()
	cmd := exec.CommandContext(ctx, w.harness, w.url, deviceKey, ledger, scenario)
	out, err := cmd.StdoutPipe()
	if err != nil {
		w.t.Fatal(err)
	}
	if err := cmd.Start(); err != nil {
		w.t.Fatal(err)
	}
	var lines []string
	sc := bufio.NewScanner(out)
	for sc.Scan() {
		lines = append(lines, sc.Text())
		if on != nil {
			on(sc.Text())
		}
	}
	_ = cmd.Wait()
	return lines
}

func has(lines []string, prefix string) (string, bool) {
	for _, l := range lines {
		if strings.HasPrefix(l, prefix) {
			return strings.TrimSpace(strings.TrimPrefix(l, prefix)), true
		}
	}
	return "", false
}

// order reads an order the way the dispenser would.
func (w *world) order(id string) map[string]any {
	w.t.Helper()
	req, _ := http.NewRequest("GET", w.url+"/v1/orders/"+id, nil)
	req.Header.Set("X-Device-Key", deviceKey)
	res, err := http.DefaultClient.Do(req)
	if err != nil {
		w.t.Fatal(err)
	}
	defer res.Body.Close()
	var o map[string]any
	_ = json.NewDecoder(res.Body).Decode(&o)
	return o
}

// report reads what the operator would see.
func (w *world) report() []map[string]any {
	w.t.Helper()
	req, _ := http.NewRequest("GET", w.url+"/v1/report/attention", nil)
	req.Header.Set("X-Admin-Key", adminKey)
	res, err := http.DefaultClient.Do(req)
	if err != nil {
		w.t.Fatal(err)
	}
	defer res.Body.Close()
	var body struct {
		Orders []map[string]any `json:"orders"`
	}
	_ = json.NewDecoder(res.Body).Decode(&body)
	return body.Orders
}

func (w *world) payWhenShown(line string) {
	if id, ok := strings.CutPrefix(line, "ORDER "); ok {
		w.fake.SetState(id, "settlement")
	}
}

func TestTheWholeWayThroughTheRealWire(t *testing.T) {
	w := newWorld(t)
	ledger := filepath.Join(t.TempDir(), "flash")
	lines := w.run(ledger, "journey", w.payWhenShown)
	t.Log(strings.Join(lines, "\n"))

	id, ok := has(lines, "ORDER ")
	if !ok || !strings.HasPrefix(id, "ff-") {
		t.Fatalf("the board never showed a QR: %v", lines)
	}
	if _, ok := has(lines, "GRANTED"); !ok {
		t.Fatalf("a paid order must be granted: %v", lines)
	}
	if v, _ := has(lines, "REPLAY "); v != "200" {
		t.Fatalf("the same claim key must be answered with the same success, got %q", v)
	}
	if v, _ := has(lines, "OTHER "); v != "409" {
		t.Fatalf("another key must be refused, got %q", v)
	}
	if v, _ := has(lines, "NONE "); v != "409" {
		t.Fatalf("no key must be refused, got %q", v)
	}
	if _, ok := has(lines, "DONE"); !ok {
		t.Fatalf("the harness did not finish: %v", lines)
	}
	o := w.order(id)
	if o["status"] != "claimed" || o["result"] != "completed" {
		t.Fatalf("the server's side of the story: %v", o)
	}
	if _, err := os.Stat(ledger); err == nil {
		t.Fatal("nothing may be left in the flash after a finished fill")
	}
	if list := w.report(); len(list) != 0 {
		t.Fatalf("a normal sale is nobody's business: %v", list)
	}
}

func TestAQrNobodyPaidIsCancelledAfterAPowerCut(t *testing.T) {
	w := newWorld(t)
	ledger := filepath.Join(t.TempDir(), "flash")
	lines := w.run(ledger, "crash-open", nil)
	id, ok := has(lines, "ORDER ")
	if !ok {
		t.Fatalf("no QR was shown: %v", lines)
	}
	if o := w.order(id); o["status"] != "pending" {
		t.Fatalf("the power cut left it open: %v", o)
	}
	after := w.run(ledger, "recover", nil)
	if _, ok := has(after, "RECOVERED"); !ok {
		t.Fatalf("%v", after)
	}
	if o := w.order(id); o["status"] != "canceled" {
		t.Fatalf("the next boot must withdraw the QR: %v", o)
	}
	if _, err := os.Stat(ledger); err == nil {
		t.Fatal("the record must be gone once it is dealt with")
	}
}

func TestAPaymentLostToAPowerCutIsFlaggedForARefund(t *testing.T) {
	w := newWorld(t)
	ledger := filepath.Join(t.TempDir(), "flash")
	lines := w.run(ledger, "crash-paid", w.payWhenShown)
	id, ok := has(lines, "ORDER ")
	if !ok {
		t.Fatalf("no QR was shown: %v", lines)
	}
	if _, ok := has(lines, "PAID"); !ok {
		t.Fatalf("the customer's payment never reached the board: %v", lines)
	}
	after := w.run(ledger, "recover", nil)
	flag := false
	for _, l := range after {
		flag = flag || (strings.HasPrefix(l, "LOG 2 ") && strings.Contains(l, "PERLU REFUND") && strings.Contains(l, id))
	}
	if !flag {
		t.Fatalf("a paid, unused order must be flagged in the log: %v", after)
	}
	if o := w.order(id); o["status"] != "paid" {
		t.Fatalf("a paid order stays paid until a person refunds it: %v", o)
	}
	list := w.report()
	if len(list) != 1 || list[0]["id"] != id || list[0]["reason"] != "paid_unused" {
		t.Fatalf("and the operator's report must list it: %v", list)
	}
}

func TestAPaymentUsedBeforeAPowerCutIsReportedInterruptedAtTheNextBoot(t *testing.T) {
	w := newWorld(t)
	ledger := filepath.Join(t.TempDir(), "flash")
	lines := w.run(ledger, "crash-claimed", w.payWhenShown)
	id, ok := has(lines, "ORDER ")
	if _, granted := has(lines, "GRANTED"); !ok || !granted {
		t.Fatalf("the claim never went through: %v", lines)
	}
	if o := w.order(id); o["status"] != "claimed" || o["result"] != nil {
		t.Fatalf("claimed, and nobody has said how it ended: %v", o)
	}
	after := w.run(ledger, "recover", nil)
	flag := false
	for _, l := range after {
		flag = flag || (strings.HasPrefix(l, "LOG 2 ") && strings.Contains(l, "PERLU DICEK") && strings.Contains(l, id))
	}
	if !flag {
		t.Fatalf("the board must say so in its log: %v", after)
	}
	if o := w.order(id); o["result"] != "interrupted" {
		t.Fatalf("the server must be told: %v", o)
	}
	list := w.report()
	if len(list) != 1 || list[0]["id"] != id || list[0]["reason"] != "interrupted" {
		t.Fatalf("and the operator's report lists it: %v", list)
	}
	if _, err := os.Stat(ledger); err == nil {
		t.Fatal("the record is gone once it has been reported")
	}
}
