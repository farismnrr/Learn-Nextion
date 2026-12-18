package main

import (
	"bytes"
	"context"
	"fmt"
	"io"
	"log/slog"
	"net"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"testing"
	"time"

	"github.com/farismnrr/Learn-Nextion/projects/fullfill/backend/internal/midtrans"
	"github.com/farismnrr/Learn-Nextion/projects/fullfill/backend/internal/midtranstest"
	"github.com/farismnrr/Learn-Nextion/projects/fullfill/backend/internal/orders"
)

const (
	serverKey = "SB-Mid-server-main"
	deviceKey = "main-device-key-0123456789abcdef"
)

// freeAddr is a port nobody listens on right now.
func freeAddr(t *testing.T) string {
	t.Helper()
	l, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	defer l.Close()
	return l.Addr().String()
}

func settings(t *testing.T, addr string) {
	t.Helper()
	for k, v := range map[string]string{
		"MIDTRANS_SERVER_KEY": serverKey, "DEVICE_KEYS": "fullfill-01:" + deviceKey,
		"ADDR": addr, "DATA_DIR": t.TempDir(), "REQUIRE_HTTPS": "false",
		"MIDTRANS_IS_PRODUCTION": "false", "ADMIN_KEY": "", "PRICE_IDR": "", "ORDER_TTL_MINUTES": "",
	} {
		t.Setenv(k, v)
	}
}

var quiet = slog.New(slog.NewTextHandler(io.Discard, nil))

func waitFor(t *testing.T, what string, ok func() bool) {
	t.Helper()
	for i := 0; i < 200; i++ {
		if ok() {
			return
		}
		time.Sleep(25 * time.Millisecond)
	}
	t.Fatalf("gave up waiting for %s", what)
}

func TestRunServesAndStopsCleanlyOnCancel(t *testing.T) {
	addr := freeAddr(t)
	settings(t, addr)
	ctx, cancel := context.WithCancel(context.Background())
	done := make(chan error, 1)
	go func() { done <- run(ctx, filepath.Join(t.TempDir(), "no-such.env"), quiet) }()
	waitFor(t, "the health check", func() bool {
		res, err := http.Get("http://" + addr + "/healthz")
		if err != nil {
			return false
		}
		res.Body.Close()
		return res.StatusCode == 200
	})
	res, err := http.Post("http://"+addr+"/v1/orders", "application/json", nil)
	if err != nil || res.StatusCode != 401 {
		t.Fatalf("an order needs the device key: %v %v", res, err)
	}
	res.Body.Close()
	cancel()
	select {
	case err := <-done:
		if err != nil {
			t.Fatalf("a signal is a normal way to stop: %v", err)
		}
	case <-time.After(15 * time.Second):
		t.Fatal("did not stop")
	}
}

func TestRunReadsTheEnvFileButTheRealEnvironmentWins(t *testing.T) {
	addr := freeAddr(t)
	settings(t, addr)
	t.Setenv("ADDR", "") // let the file speak for it
	os.Unsetenv("ADDR")
	file := filepath.Join(t.TempDir(), ".env")
	if err := os.WriteFile(file, []byte("ADDR="+addr+"\nPRICE_IDR=2500\n"), 0o600); err != nil {
		t.Fatal(err)
	}
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	done := make(chan error, 1)
	go func() { done <- run(ctx, file, quiet) }()
	waitFor(t, "the service from the file's address", func() bool {
		res, err := http.Get("http://" + addr + "/healthz")
		if err != nil {
			return false
		}
		res.Body.Close()
		return true
	})
	cancel()
	<-done
}

func TestRunRefusesToStartWhenSomethingIsWrong(t *testing.T) {
	t.Run("a bad setting", func(t *testing.T) {
		settings(t, freeAddr(t))
		t.Setenv("MIDTRANS_SERVER_KEY", "")
		err := run(context.Background(), "no-such.env", quiet)
		if err == nil || !strings.Contains(err.Error(), "settings") || !strings.Contains(err.Error(), "MIDTRANS_SERVER_KEY") {
			t.Fatalf("%v", err)
		}
	})
	t.Run("an env file that is not one", func(t *testing.T) {
		settings(t, freeAddr(t))
		file := filepath.Join(t.TempDir(), ".env")
		_ = os.WriteFile(file, []byte("this is not a setting\n"), 0o600)
		if err := run(context.Background(), file, quiet); err == nil {
			t.Fatal("expected an error")
		}
	})
	t.Run("a data directory that cannot be used", func(t *testing.T) {
		settings(t, freeAddr(t))
		blocker := filepath.Join(t.TempDir(), "file")
		_ = os.WriteFile(blocker, []byte("x"), 0o600)
		t.Setenv("DATA_DIR", filepath.Join(blocker, "inside"))
		if err := run(context.Background(), "no-such.env", quiet); err == nil {
			t.Fatal("expected an error")
		}
	})
	t.Run("a port that is taken", func(t *testing.T) {
		l, err := net.Listen("tcp", "127.0.0.1:0")
		if err != nil {
			t.Fatal(err)
		}
		defer l.Close()
		settings(t, l.Addr().String())
		done := make(chan error, 1)
		go func() { done <- run(context.Background(), "no-such.env", quiet) }()
		select {
		case err := <-done:
			if err == nil {
				t.Fatal("expected an error")
			}
		case <-time.After(10 * time.Second):
			t.Fatal("must not hang when it cannot listen")
		}
	})
}

type lines struct {
	mu  sync.Mutex
	buf bytes.Buffer
}

func (l *lines) Write(p []byte) (int, error) { l.mu.Lock(); defer l.mu.Unlock(); return l.buf.Write(p) }
func (l *lines) text() string                { l.mu.Lock(); defer l.mu.Unlock(); return l.buf.String() }

func TestWatchWritesEachCaseToTheLogOnceAndStopsWithItsContext(t *testing.T) {
	fake := midtranstest.New(t, serverKey)
	store, err := orders.OpenStore(t.TempDir(), time.Now())
	if err != nil {
		t.Fatal(err)
	}
	svc := orders.NewService(store, midtrans.New(false, serverKey).WithBaseURL(fake.URL), 2000, 5*time.Minute, quiet, time.Now)
	o, err := svc.Create(context.Background(), "fullfill-01")
	if err != nil {
		t.Fatal(err)
	}
	fake.SetState(o.ID, "settlement")
	if _, err := svc.Sync(context.Background(), o.ID); err != nil {
		t.Fatal(err)
	}

	out := &lines{}
	ctx, cancel := context.WithCancel(context.Background())
	done := make(chan struct{})
	go func() {
		watch(ctx, svc, 0, 20*time.Millisecond, slog.New(slog.NewTextHandler(out, nil)))
		close(done)
	}()
	waitFor(t, "the first alert", func() bool { return strings.Contains(out.text(), "order needs attention") })
	time.Sleep(200 * time.Millisecond) // many rounds go by
	cancel()
	select {
	case <-done:
	case <-time.After(5 * time.Second):
		t.Fatal("watch must stop with its context")
	}
	if n := strings.Count(out.text(), "order needs attention"); n != 1 {
		t.Fatalf("one line per case, not one per round: %d\n%s", n, out.text())
	}
	if !strings.Contains(out.text(), "paid_unused") || !strings.Contains(out.text(), fmt.Sprint(o.ID)) {
		t.Fatalf("the line names the case: %s", out.text())
	}
}

func TestCLI(t *testing.T) {
	var out, errs bytes.Buffer
	if code := cli(context.Background(), []string{"-version"}, &out, &errs); code != 0 || !strings.HasPrefix(out.String(), "fullfill-backend ") {
		t.Fatalf("%d %q", code, out.String())
	}
	if code := cli(context.Background(), []string{"-nonsense"}, &out, &errs); code != 2 || errs.Len() == 0 {
		t.Fatalf("an unknown flag is a usage error: %d %q", code, errs.String())
	}
	settings(t, freeAddr(t))
	t.Setenv("DEVICE_KEYS", "")
	out.Reset()
	if code := cli(context.Background(), []string{"-env", "no-such.env"}, &out, &errs); code != 1 || !strings.Contains(out.String(), "DEVICE_KEYS") {
		t.Fatalf("a service that cannot start says why and exits 1: %d %q", code, out.String())
	}
	settings(t, freeAddr(t))
	ctx, cancel := context.WithTimeout(context.Background(), 300*time.Millisecond)
	defer cancel()
	if code := cli(ctx, []string{"-env", "no-such.env"}, &out, &errs); code != 0 {
		t.Fatalf("stopping on a signal is a normal exit: %d", code)
	}
}
