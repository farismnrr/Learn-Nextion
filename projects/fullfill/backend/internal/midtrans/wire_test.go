package midtrans

import (
	"context"
	"net"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
)

// The ways the conversation with Midtrans itself can go wrong, below the level of its API.

func clientFor(url string) *Client { return New(false, "SB-Mid-server-wire").WithBaseURL(url) }

// closedAddr is an address where nothing listens (it answers "refused" at once, unlike a made-up port).
func closedAddr() string {
	l, _ := net.Listen("tcp", "127.0.0.1:0")
	addr := l.Addr().String()
	l.Close()
	return "http://" + addr
}

func TestDoRefusesWhatCannotBeSent(t *testing.T) {
	c := clientFor(closedAddr())
	if _, err := c.do(context.Background(), "POST", "/x", make(chan int)); err == nil {
		t.Fatal("a body that is not JSON must not be sent")
	}
	if _, err := c.do(context.Background(), "BAD METHOD", "/x", nil); err == nil {
		t.Fatal("a method that is not one must not be sent")
	}
	if _, err := c.do(context.Background(), "GET", "/x", nil); err == nil {
		t.Fatal("nobody is listening: that is an error, not an empty answer")
	}
}

func TestDoDoesNotTrustWhatComesBack(t *testing.T) {
	cases := map[string]http.HandlerFunc{
		"an answer cut short": func(w http.ResponseWriter, r *http.Request) {
			w.Header().Set("Content-Length", "100")
			_, _ = w.Write([]byte(`{"status_code":"200"`))
			hj, _ := w.(http.Hijacker)
			conn, _, _ := hj.Hijack()
			conn.Close()
		},
		"HTML instead of JSON": func(w http.ResponseWriter, r *http.Request) {
			w.WriteHeader(502)
			_, _ = w.Write([]byte("<html>bad gateway</html>"))
		},
	}
	for name, h := range cases {
		srv := httptest.NewServer(h)
		_, err := clientFor(srv.URL).do(context.Background(), "GET", "/x", nil)
		srv.Close()
		if err == nil {
			t.Errorf("%s: expected an error", name)
		}
	}
}

func TestDoFillsInTheStatusCodeWhenMidtransLeavesItOut(t *testing.T) {
	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) { _, _ = w.Write([]byte(`{}`)) }))
	defer srv.Close()
	res, err := clientFor(srv.URL).do(context.Background(), "GET", "/x", nil)
	if err != nil || res.StatusCode != "200" {
		t.Fatalf("%+v %v", res, err)
	}
}

func TestAChargeThatFailsInEveryWayIsAnError(t *testing.T) {
	reply := func(body string) *httptest.Server {
		return httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) { _, _ = w.Write([]byte(body)) }))
	}
	noQR := reply(`{"status_code":"201","transaction_id":"t-1","actions":[{"name":"other","url":"https://x"}]}`)
	defer noQR.Close()
	if _, err := clientFor(noQR.URL).ChargeQRIS(context.Background(), ChargeRequest{OrderID: "o", Amount: 2000, ExpiryMinutes: 5}); err == nil || !strings.Contains(err.Error(), "without a QR") {
		t.Fatalf("a charge with nothing to scan is useless: %v", err)
	}
	onlyPicture := reply(`{"status_code":"201","transaction_id":"t-1","actions":[{"name":"generate-qr-code","url":"https://x/qr"}]}`)
	defer onlyPicture.Close()
	ch, err := clientFor(onlyPicture.URL).ChargeQRIS(context.Background(), ChargeRequest{OrderID: "o", Amount: 2000, ExpiryMinutes: 5})
	if err != nil || ch.QRImageURL != "https://x/qr" || ch.QRString != "" {
		t.Fatalf("a picture alone is enough to show: %+v %v", ch, err)
	}
	denied := reply(`{"status_code":"402","status_message":"Merchant cannot modify status"}`)
	defer denied.Close()
	if _, err := clientFor(denied.URL).ChargeQRIS(context.Background(), ChargeRequest{OrderID: "o", Amount: 2000}); err == nil {
		t.Fatal("a refused charge is an error")
	}
	// nobody home
	if _, err := clientFor(closedAddr()).ChargeQRIS(context.Background(), ChargeRequest{OrderID: "o", Amount: 2000}); err == nil {
		t.Fatal("an unreachable Midtrans is an error")
	}
}
