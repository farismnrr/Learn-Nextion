// Package midtranstest is a fake Midtrans Core API for the tests: a real HTTP server that
// speaks the same JSON, so the client, the service and the API are tested end to end.
package midtranstest

import (
	"encoding/base64"
	"encoding/json"
	"fmt"
	"net/http"
	"net/http/httptest"
	"sync"
	"testing"
)

// Tx is one transaction the fake holds.
type Tx struct {
	OrderID string
	Amount  int64
	State   string
}

// Fake is the server. Set Down to make every call fail, FailCharge to refuse new charges.
type Fake struct {
	*httptest.Server
	mu         sync.Mutex
	txs        map[string]*Tx
	Charges    int
	Down       bool
	FailCharge bool
}

// New starts a fake that only accepts serverKey.
func New(t testing.TB, serverKey string) *Fake {
	f := &Fake{txs: map[string]*Tx{}}
	wantAuth := "Basic " + base64.StdEncoding.EncodeToString([]byte(serverKey+":"))
	mux := http.NewServeMux()
	reply := func(w http.ResponseWriter, v map[string]any) {
		w.Header().Set("Content-Type", "application/json")
		_ = json.NewEncoder(w).Encode(v)
	}
	guard := func(h http.HandlerFunc) http.HandlerFunc {
		return func(w http.ResponseWriter, r *http.Request) {
			f.mu.Lock()
			down := f.Down
			f.mu.Unlock()
			if down {
				http.Error(w, "down", http.StatusBadGateway)
				return
			}
			if r.Header.Get("Authorization") != wantAuth {
				reply(w, map[string]any{"status_code": "401", "status_message": "Access denied"})
				return
			}
			h(w, r)
		}
	}
	view := func(tx *Tx, code string) map[string]any {
		return map[string]any{
			"status_code": code, "status_message": "ok", "transaction_id": "tx-" + tx.OrderID,
			"order_id": tx.OrderID, "gross_amount": fmt.Sprintf("%d.00", tx.Amount),
			"transaction_status": tx.State, "payment_type": "qris",
		}
	}
	mux.HandleFunc("POST /v2/charge", guard(func(w http.ResponseWriter, r *http.Request) {
		var req struct {
			TD struct {
				OrderID string `json:"order_id"`
				Gross   int64  `json:"gross_amount"`
			} `json:"transaction_details"`
		}
		if err := json.NewDecoder(r.Body).Decode(&req); err != nil || req.TD.OrderID == "" {
			reply(w, map[string]any{"status_code": "400", "status_message": "bad request"})
			return
		}
		f.mu.Lock()
		defer f.mu.Unlock()
		if f.FailCharge {
			reply(w, map[string]any{"status_code": "500", "status_message": "gateway error"})
			return
		}
		f.Charges++
		tx := &Tx{OrderID: req.TD.OrderID, Amount: req.TD.Gross, State: "pending"}
		f.txs[tx.OrderID] = tx
		v := view(tx, "201")
		v["qr_string"] = "00020101021226600014ID.CO.QRIS.WWW.TEST" + tx.OrderID
		v["acquirer"] = "gopay"
		v["expiry_time"] = "2099-01-01 00:00:00"
		v["actions"] = []map[string]any{{"name": "generate-qr-code", "method": "GET", "url": f.URL + "/qr/" + tx.OrderID}}
		reply(w, v)
	}))
	mux.HandleFunc("GET /v2/{id}/status", guard(func(w http.ResponseWriter, r *http.Request) {
		f.mu.Lock()
		defer f.mu.Unlock()
		tx, ok := f.txs[r.PathValue("id")]
		if !ok {
			reply(w, map[string]any{"status_code": "404", "status_message": "Transaction doesn't exist."})
			return
		}
		code := "200"
		switch tx.State {
		case "pending":
			code = "201"
		case "expire":
			code = "407"
		}
		reply(w, view(tx, code))
	}))
	mux.HandleFunc("POST /v2/{id}/cancel", guard(func(w http.ResponseWriter, r *http.Request) {
		f.mu.Lock()
		defer f.mu.Unlock()
		tx, ok := f.txs[r.PathValue("id")]
		switch {
		case !ok:
			reply(w, map[string]any{"status_code": "404", "status_message": "Transaction doesn't exist."})
		case tx.State == "settlement":
			reply(w, map[string]any{"status_code": "412", "status_message": "Transaction status cannot be updated."})
		default:
			tx.State = "cancel"
			reply(w, view(tx, "200"))
		}
	}))
	f.Server = httptest.NewServer(mux)
	t.Cleanup(f.Server.Close)
	return f
}

// SetState moves a transaction to a Midtrans state such as settlement or expire.
func (f *Fake) SetState(orderID, state string) {
	f.mu.Lock()
	defer f.mu.Unlock()
	f.txs[orderID].State = state
}

// SetAmount changes what Midtrans reports as the paid amount (to test a mismatch).
func (f *Fake) SetAmount(orderID string, amount int64) {
	f.mu.Lock()
	defer f.mu.Unlock()
	f.txs[orderID].Amount = amount
}

// Tx returns a copy of a transaction.
func (f *Fake) Tx(orderID string) (Tx, bool) {
	f.mu.Lock()
	defer f.mu.Unlock()
	tx, ok := f.txs[orderID]
	if !ok {
		return Tx{}, false
	}
	return *tx, true
}
