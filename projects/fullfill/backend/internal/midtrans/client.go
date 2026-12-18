// Package midtrans is a small client for the Midtrans Core API: QRIS charge, status and cancel.
package midtrans

import (
	"bytes"
	"context"
	"crypto/sha512"
	"crypto/subtle"
	"encoding/base64"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"math"
	"net/http"
	"net/url"
	"strconv"
	"strings"
	"time"
)

const (
	SandboxURL    = "https://api.sandbox.midtrans.com"
	ProductionURL = "https://api.midtrans.com"
)

// ErrNotFound means Midtrans has no transaction with that order id.
var ErrNotFound = errors.New("midtrans: transaction not found")

// APIError is an error Midtrans reported in its own status_code.
type APIError struct{ Code, Message string }

func (e *APIError) Error() string { return "midtrans: " + e.Code + " " + e.Message }

// Client talks to one Midtrans environment with one server key.
type Client struct {
	base string
	auth string
	http *http.Client
}

// New returns a client for the sandbox, or production when production is true.
func New(production bool, serverKey string) *Client {
	base := SandboxURL
	if production {
		base = ProductionURL
	}
	return &Client{
		base: base,
		auth: "Basic " + base64.StdEncoding.EncodeToString([]byte(serverKey+":")),
		http: &http.Client{Timeout: 15 * time.Second},
	}
}

// WithBaseURL points the client somewhere else (the tests use a fake server).
func (c *Client) WithBaseURL(u string) *Client {
	c.base = strings.TrimRight(u, "/")
	return c
}

// ChargeRequest describes one QRIS payment.
type ChargeRequest struct {
	OrderID       string
	Amount        int64
	ExpiryMinutes int
	ItemName      string
}

// Charge is what the dispenser needs to show the QR.
type Charge struct {
	TransactionID string
	QRString      string // the raw QRIS text to draw as a QR code
	QRImageURL    string // Midtrans' own PNG of the same QR
	ExpiryTime    string
}

// Status is the state of one transaction.
type Status struct {
	OrderID       string
	TransactionID string
	Code          string // Midtrans' status_code, such as "200" or "407"
	State         string // transaction_status: pending, settlement, expire, cancel, ...
	FraudStatus   string
	GrossAmount   string // "2000.00"
}

// Amount is GrossAmount as whole rupiah.
func (s Status) Amount() (int64, error) {
	f, err := strconv.ParseFloat(s.GrossAmount, 64)
	if err != nil || f < 0 {
		return 0, fmt.Errorf("midtrans: bad gross_amount %q", s.GrossAmount)
	}
	return int64(math.Round(f)), nil
}

type response struct {
	StatusCode        string `json:"status_code"`
	StatusMessage     string `json:"status_message"`
	TransactionID     string `json:"transaction_id"`
	OrderID           string `json:"order_id"`
	GrossAmount       string `json:"gross_amount"`
	TransactionStatus string `json:"transaction_status"`
	FraudStatus       string `json:"fraud_status"`
	QRString          string `json:"qr_string"`
	ExpiryTime        string `json:"expiry_time"`
	Actions           []struct {
		Name string `json:"name"`
		URL  string `json:"url"`
	} `json:"actions"`
}

func (c *Client) do(ctx context.Context, method, path string, body any) (response, error) {
	var rd io.Reader
	if body != nil {
		b, err := json.Marshal(body)
		if err != nil {
			return response{}, err
		}
		rd = bytes.NewReader(b)
	}
	req, err := http.NewRequestWithContext(ctx, method, c.base+path, rd)
	if err != nil {
		return response{}, err
	}
	req.Header.Set("Authorization", c.auth)
	req.Header.Set("Accept", "application/json")
	if body != nil {
		req.Header.Set("Content-Type", "application/json")
	}
	res, err := c.http.Do(req)
	if err != nil {
		return response{}, err
	}
	defer res.Body.Close()
	raw, err := io.ReadAll(io.LimitReader(res.Body, 1<<20))
	if err != nil {
		return response{}, err
	}
	var out response
	if err := json.Unmarshal(raw, &out); err != nil {
		return response{}, fmt.Errorf("midtrans: HTTP %d with a body that is not JSON", res.StatusCode)
	}
	if out.StatusCode == "" {
		out.StatusCode = strconv.Itoa(res.StatusCode)
	}
	return out, nil
}

// ChargeQRIS creates a QRIS payment that expires after ExpiryMinutes.
func (c *Client) ChargeQRIS(ctx context.Context, r ChargeRequest) (Charge, error) {
	name := r.ItemName
	if name == "" {
		name = "FullFill"
	}
	res, err := c.do(ctx, http.MethodPost, "/v2/charge", map[string]any{
		"payment_type":        "qris",
		"transaction_details": map[string]any{"order_id": r.OrderID, "gross_amount": r.Amount},
		"item_details":        []map[string]any{{"id": "fill", "price": r.Amount, "quantity": 1, "name": name}},
		"qris":                map[string]any{"acquirer": "gopay"},
		"custom_expiry":       map[string]any{"expiry_duration": r.ExpiryMinutes, "unit": "minute"},
	})
	if err != nil {
		return Charge{}, err
	}
	if res.StatusCode != "201" {
		return Charge{}, &APIError{res.StatusCode, res.StatusMessage}
	}
	ch := Charge{TransactionID: res.TransactionID, QRString: res.QRString, ExpiryTime: res.ExpiryTime}
	for _, a := range res.Actions {
		if a.Name == "generate-qr-code" {
			ch.QRImageURL = a.URL
		}
	}
	if ch.QRString == "" && ch.QRImageURL == "" {
		return Charge{}, errors.New("midtrans: the charge came back without a QR")
	}
	return ch, nil
}

func (c *Client) statusLike(ctx context.Context, method, orderID, suffix string) (Status, error) {
	res, err := c.do(ctx, method, "/v2/"+url.PathEscape(orderID)+suffix, nil)
	if err != nil {
		return Status{}, err
	}
	if res.StatusCode == "404" {
		return Status{}, ErrNotFound
	}
	if res.TransactionStatus == "" {
		return Status{}, &APIError{res.StatusCode, res.StatusMessage}
	}
	return Status{
		OrderID: res.OrderID, TransactionID: res.TransactionID, Code: res.StatusCode,
		State: res.TransactionStatus, FraudStatus: res.FraudStatus, GrossAmount: res.GrossAmount,
	}, nil
}

// Status asks Midtrans for the current state of an order. This is the source of truth.
func (c *Client) Status(ctx context.Context, orderID string) (Status, error) {
	return c.statusLike(ctx, http.MethodGet, orderID, "/status")
}

// Cancel cancels a pending order. Midtrans refuses it once the order is paid.
func (c *Client) Cancel(ctx context.Context, orderID string) (Status, error) {
	return c.statusLike(ctx, http.MethodPost, orderID, "/cancel")
}

// SignatureValid checks a notification's signature_key: SHA512(order_id + status_code +
// gross_amount + key) for any of the keys that may have signed it.
func SignatureValid(orderID, statusCode, grossAmount, signature string, keys ...string) bool {
	want, err := hex.DecodeString(strings.ToLower(strings.TrimSpace(signature)))
	if err != nil || len(want) != sha512.Size {
		return false
	}
	for _, k := range keys {
		if k == "" {
			continue
		}
		sum := sha512.Sum512([]byte(orderID + statusCode + grossAmount + k))
		if subtle.ConstantTimeCompare(sum[:], want) == 1 {
			return true
		}
	}
	return false
}
