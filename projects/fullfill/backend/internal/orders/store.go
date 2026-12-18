// Package orders keeps the payment orders: a small file-backed store and the service that
// creates them at Midtrans and follows them until they are paid, expired or claimed.
package orders

import (
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"sync"
	"time"
)

// Status is where an order stands.
type Status string

const (
	Pending  Status = "pending"  // the QR is showing, nobody paid yet
	Paid     Status = "paid"     // money received, the dispenser has not started yet
	Claimed  Status = "claimed"  // the dispenser started filling: this order can never be used again
	Expired  Status = "expired"  // nobody paid in time
	Canceled Status = "canceled" // the dispenser or the customer cancelled it
	Failed   Status = "failed"   // Midtrans denied or failed it
	Refunded Status = "refunded" // paid, then refunded before the dispenser started
)

// Order is one QR payment for one fill.
type Order struct {
	ID            string    `json:"id"`
	DeviceID      string    `json:"device_id"`
	Amount        int64     `json:"amount"`
	Status        Status    `json:"status"`
	QRString      string    `json:"qr_string"`
	QRImageURL    string    `json:"qr_image_url"`
	TransactionID string    `json:"transaction_id"`
	CreatedAt     time.Time `json:"created_at"`
	ExpiresAt     time.Time `json:"expires_at"`
	CheckedAt     time.Time `json:"checked_at"` // last time Midtrans was asked
	PaidAt        time.Time `json:"paid_at"`
	ClaimedAt     time.Time `json:"claimed_at"`
	FinishedAt    time.Time `json:"finished_at"`
	ResolvedAt    time.Time `json:"resolved_at"`         // a person looked at it (refunded, or checked it) and closed the case
	Result        string    `json:"result,omitempty"`    // how the fill ended, as the dispenser reported it: completed or interrupted
	ClaimKey      string    `json:"claim_key,omitempty"` // the dispenser's Idempotency-Key of the claim that won
}

// Done is true once the order can change no more (or no more money can arrive).
func (o Order) Done() bool { return o.Status != Pending }

const keepFinished = 30 * 24 * time.Hour

// Store holds the orders in memory and writes them to one JSON file after every change,
// so a restart keeps them. It fits a handful of dispensers; use a database beyond that.
type Store struct {
	mu   sync.Mutex
	path string
	byID map[string]*Order
}

// OpenStore loads dir/orders.json (creating dir) and drops finished orders older than 30 days.
func OpenStore(dir string, now time.Time) (*Store, error) {
	if err := os.MkdirAll(dir, 0o700); err != nil {
		return nil, err
	}
	s := &Store{path: filepath.Join(dir, "orders.json"), byID: map[string]*Order{}}
	raw, err := os.ReadFile(s.path)
	if errors.Is(err, os.ErrNotExist) {
		return s, nil
	}
	if err != nil {
		return nil, err
	}
	var list []Order
	if err := json.Unmarshal(raw, &list); err != nil {
		return nil, fmt.Errorf("%s: %w", s.path, err)
	}
	for i := range list {
		o := list[i]
		if o.Done() && now.Sub(o.CreatedAt) > keepFinished {
			continue
		}
		s.byID[o.ID] = &o
	}
	return s, nil
}

func (s *Store) saveLocked() error {
	list := make([]Order, 0, len(s.byID))
	for _, o := range s.byID {
		list = append(list, *o)
	}
	raw, err := json.Marshal(list)
	if err != nil {
		return err
	}
	tmp := s.path + ".tmp"
	if err := os.WriteFile(tmp, raw, 0o600); err != nil {
		return err
	}
	return os.Rename(tmp, s.path)
}

// Get returns a copy of the order.
func (s *Store) Get(id string) (Order, bool) {
	s.mu.Lock()
	defer s.mu.Unlock()
	o, ok := s.byID[id]
	if !ok {
		return Order{}, false
	}
	return *o, true
}

// Add stores a new order.
func (s *Store) Add(o Order) error {
	s.mu.Lock()
	defer s.mu.Unlock()
	s.byID[o.ID] = &o
	return s.saveLocked()
}

// Update runs fn on the order under the lock and saves when fn reports a change.
func (s *Store) Update(id string, fn func(*Order) (changed bool)) (Order, error) {
	s.mu.Lock()
	defer s.mu.Unlock()
	o, ok := s.byID[id]
	if !ok {
		return Order{}, ErrNotFound
	}
	if fn(o) {
		if err := s.saveLocked(); err != nil {
			return *o, err
		}
	}
	return *o, nil
}

// PendingFor returns the device's open order that has not run out of time, if any.
func (s *Store) PendingFor(device string, now time.Time) (Order, bool) {
	s.mu.Lock()
	defer s.mu.Unlock()
	for _, o := range s.byID {
		if o.DeviceID == device && o.Status == Pending && now.Before(o.ExpiresAt) {
			return *o, true
		}
	}
	return Order{}, false
}

// All returns a copy of every order.
func (s *Store) All() []Order {
	s.mu.Lock()
	defer s.mu.Unlock()
	out := make([]Order, 0, len(s.byID))
	for _, o := range s.byID {
		out = append(out, *o)
	}
	return out
}
