package orders

import (
	"context"
	"crypto/rand"
	"crypto/subtle"
	"encoding/hex"
	"errors"
	"log/slog"
	"sort"
	"strconv"
	"sync"
	"time"

	"github.com/farismnrr/Learn-Nextion/projects/fullfill/backend/internal/midtrans"
)

var (
	ErrNotFound       = errors.New("order not found")
	ErrNotPaid        = errors.New("order is not paid")
	ErrAlreadyClaimed = errors.New("order was already claimed")
	ErrNotClaimed     = errors.New("order is not claimed")
	ErrBadResult      = errors.New("result must be completed or interrupted")
	ErrAlreadyEnded   = errors.New("order already ended another way")
	ErrCannotCancel   = errors.New("order is already paid")
	ErrAmountMismatch = errors.New("paid amount does not match the order")
)

// Gateway is the part of Midtrans the service uses (midtrans.Client implements it).
type Gateway interface {
	ChargeQRIS(ctx context.Context, r midtrans.ChargeRequest) (midtrans.Charge, error)
	Status(ctx context.Context, orderID string) (midtrans.Status, error)
	Cancel(ctx context.Context, orderID string) (midtrans.Status, error)
}

const (
	refreshEvery = 4 * time.Second  // a polling dispenser asks Midtrans at most this often
	expiryGrace  = 30 * time.Second // after this past expiry, Midtrans can no longer accept money
)

// Service creates orders and keeps them in step with Midtrans. Midtrans is the source of
// truth: a notification only makes us ask it, so a forged one cannot mark anything paid.
type Service struct {
	store *Store
	gw    Gateway
	price int64
	ttl   time.Duration
	log   *slog.Logger
	now   func() time.Time
	locks sync.Map // device id -> *sync.Mutex, so a retrying dispenser never makes two orders
}

// NewService wires the service; now is time.Now except in tests.
func NewService(store *Store, gw Gateway, price int64, ttl time.Duration, log *slog.Logger, now func() time.Time) *Service {
	return &Service{store: store, gw: gw, price: price, ttl: ttl, log: log, now: now}
}

func newID(now time.Time) string {
	var b [4]byte
	_, _ = rand.Read(b[:])
	return "ff-" + strconv.FormatInt(now.Unix(), 36) + "-" + hex.EncodeToString(b[:])
}

// Create returns the device's open order, or starts a new QR payment for one fill.
func (s *Service) Create(ctx context.Context, device string) (Order, error) {
	mu, _ := s.locks.LoadOrStore(device, &sync.Mutex{})
	mu.(*sync.Mutex).Lock()
	defer mu.(*sync.Mutex).Unlock()

	now := s.now()
	if o, ok := s.store.PendingFor(device, now); ok {
		return o, nil
	}
	id := newID(now)
	ch, err := s.gw.ChargeQRIS(ctx, midtrans.ChargeRequest{
		OrderID: id, Amount: s.price, ExpiryMinutes: int(s.ttl / time.Minute), ItemName: "Isi air 500 ml",
	})
	if err != nil {
		return Order{}, err
	}
	o := Order{
		ID: id, DeviceID: device, Amount: s.price, Status: Pending, QRString: ch.QRString,
		QRImageURL: ch.QRImageURL, TransactionID: ch.TransactionID,
		CreatedAt: now, ExpiresAt: now.Add(s.ttl), CheckedAt: now,
	}
	if err := s.store.Add(o); err != nil {
		_, _ = s.gw.Cancel(ctx, id) // a QR nobody can find must not stay payable
		return Order{}, err
	}
	s.log.Info("order created", "order", id, "device", device, "amount", s.price)
	return o, nil
}

func mapState(state, fraud string) Status {
	switch state {
	case "settlement":
		return Paid
	case "capture":
		if fraud == "accept" {
			return Paid
		}
	case "expire":
		return Expired
	case "cancel":
		return Canceled
	case "deny", "failure":
		return Failed
	case "refund", "partial_refund", "chargeback", "partial_chargeback":
		return Refunded
	}
	return Pending // pending, or something new: do nothing about it
}

// apply moves o to what Midtrans says. A paid order that the dispenser already claimed is
// never touched again.
func apply(o *Order, st midtrans.Status, now time.Time) (changed, late bool) {
	next := mapState(st.State, st.FraudStatus)
	switch {
	case o.Status == Claimed:
		return false, false
	case next == Paid && o.Status != Paid:
		late = o.Status != Pending
		o.Status, o.PaidAt = Paid, now
		return true, late
	case next == Refunded && o.Status == Paid:
		o.Status = Refunded
		return true, false
	case o.Status == Pending && next != Pending && next != Paid && next != Refunded:
		o.Status = next
		return true, false
	}
	return false, false
}

// absorb applies a Midtrans status to the stored order.
func (s *Service) absorb(id string, st midtrans.Status) (Order, error) {
	var mismatch bool
	now := s.now()
	o, err := s.store.Update(id, func(o *Order) bool {
		o.CheckedAt = now
		if mapState(st.State, st.FraudStatus) == Paid && o.Status != Paid && o.Status != Claimed {
			if amt, err := st.Amount(); err != nil || amt != o.Amount {
				mismatch = true
				return true
			}
		}
		changed, late := apply(o, st, now)
		if changed {
			s.log.Info("order updated", "order", o.ID, "status", o.Status, "midtrans", st.State)
		}
		if late {
			s.log.Warn("payment arrived after the order had ended", "order", o.ID)
		}
		return true
	})
	if err == nil && mismatch {
		s.log.Error("paid amount differs from the order", "order", id, "midtrans_gross", st.GrossAmount, "expected", o.Amount)
		return o, ErrAmountMismatch
	}
	return o, err
}

// Owner returns who an order belongs to, without touching Midtrans or the order.
func (s *Service) Owner(id string) (device string, ok bool) {
	o, ok := s.store.Get(id)
	return o.DeviceID, ok
}

// Get returns the order, asking Midtrans about it first when it is still open and has not
// been checked for a few seconds. That makes polling work even if no webhook ever arrives.
func (s *Service) Get(ctx context.Context, id string) (Order, error) {
	o, ok := s.store.Get(id)
	if !ok {
		return Order{}, ErrNotFound
	}
	if o.Status != Pending || s.now().Sub(o.CheckedAt) < refreshEvery {
		return o, nil
	}
	st, err := s.gw.Status(ctx, id)
	if err != nil {
		s.log.Warn("status check failed", "order", id, "err", err)
		if s.now().After(o.ExpiresAt.Add(expiryGrace)) { // Midtrans can no longer take the money
			return s.store.Update(id, func(o *Order) bool {
				if o.Status != Pending {
					return false
				}
				o.Status = Expired
				return true
			})
		}
		return o, nil
	}
	o, err = s.absorb(id, st)
	if errors.Is(err, ErrAmountMismatch) {
		return o, nil // already logged; the order just stays open until it expires
	}
	return o, err
}

// Sync asks Midtrans for the order's state and applies it (used by the webhook).
func (s *Service) Sync(ctx context.Context, id string) (Order, error) {
	if _, ok := s.store.Get(id); !ok {
		return Order{}, ErrNotFound
	}
	st, err := s.gw.Status(ctx, id)
	if err != nil {
		return Order{}, err
	}
	return s.absorb(id, st)
}

// Cancel withdraws an open order. It is a no-op for orders that already ended, and an error
// for paid ones.
func (s *Service) Cancel(ctx context.Context, id string) (Order, error) {
	o, ok := s.store.Get(id)
	if !ok {
		return Order{}, ErrNotFound
	}
	switch o.Status {
	case Paid, Claimed:
		return o, ErrCannotCancel
	case Pending:
		st, err := s.gw.Cancel(ctx, id)
		if err != nil { // maybe it was paid a moment ago
			if o2, err2 := s.Sync(ctx, id); err2 == nil && (o2.Status == Paid || o2.Status == Claimed) {
				return o2, ErrCannotCancel
			}
			return o, err
		}
		return s.absorb(id, st)
	}
	return o, nil
}

// Claim turns a paid order into a claimed one, exactly once. The dispenser calls it right
// before it opens the valve, so a reboot or a replay can never fill twice for one payment.
//
// The dispenser sends an idempotency key with the claim. If the answer is lost on the way back it
// asks again with the same key and gets the same success (replayed is true): the order is not used
// up a second time, and the dispenser learns that its first claim went through. A different key, or
// none, on an order that is already claimed is refused.
func (s *Service) Claim(id, key string) (o Order, replayed bool, err error) {
	var result error
	now := s.now()
	o, err = s.store.Update(id, func(o *Order) bool {
		switch o.Status {
		case Paid:
			o.Status, o.ClaimedAt, o.ClaimKey = Claimed, now, key
			return true
		case Claimed:
			if key != "" && subtle.ConstantTimeCompare([]byte(key), []byte(o.ClaimKey)) == 1 {
				replayed = true
			} else {
				result = ErrAlreadyClaimed
			}
		default:
			result = ErrNotPaid
		}
		return false
	})
	if err != nil {
		return o, false, err
	}
	if result == nil && !replayed {
		s.log.Info("order claimed", "order", id)
	} else if replayed {
		s.log.Info("order claim replayed", "order", id)
	}
	return o, replayed, result
}

// Finish records how a claimed fill ended, as the dispenser reports it: "completed" when the water
// ran and the customer took the tumbler, "interrupted" when something stopped it (a fault, a power
// cut found at the next boot). A claimed order that is never finished is what an operator looks at.
// Saying the same thing twice is harmless; saying something else afterwards is refused.
func (s *Service) Finish(id, result string) (Order, error) {
	if result != "completed" && result != "interrupted" {
		return Order{}, ErrBadResult
	}
	var refused error
	now := s.now()
	o, err := s.store.Update(id, func(o *Order) bool {
		switch {
		case o.Status != Claimed:
			refused = ErrNotClaimed
		case !o.FinishedAt.IsZero() && o.Result != result:
			refused = ErrAlreadyEnded
		case !o.FinishedAt.IsZero():
			// the same report again
		default:
			o.FinishedAt, o.Result = now, result
			return true
		}
		return false
	})
	if err != nil {
		return o, err
	}
	if refused == nil {
		s.log.Info("order finished", "order", id, "result", result)
	}
	return o, refused
}

// Why an order needs a person.
const (
	ReasonPaidUnused     = "paid_unused"     // money came in, the dispenser never started: refund it
	ReasonInterrupted    = "interrupted"     // the payment was used but the water did not run (a fault, a power cut)
	ReasonFillUnreported = "fill_unreported" // claimed, and the dispenser never said how it ended
)

// Flag is one order that needs a person, and why.
type Flag struct {
	ID       string    `json:"id"`
	DeviceID string    `json:"device_id"`
	Amount   int64     `json:"amount"`
	Status   Status    `json:"status"`
	Reason   string    `json:"reason"`
	Since    time.Time `json:"since"`
	Result   string    `json:"result,omitempty"`
}

// NeedsAttention lists the orders a person should look at: the money is in but the customer got no
// water, or nobody can tell. An order is given `grace` to take its normal course first (a paid order is
// claimed within seconds, a fill takes a minute). Cases a person has closed (Resolve) are left out.
func (s *Service) NeedsAttention(grace time.Duration) []Flag {
	now := s.now()
	var out []Flag
	for _, o := range s.store.All() {
		if !o.ResolvedAt.IsZero() {
			continue
		}
		f := Flag{ID: o.ID, DeviceID: o.DeviceID, Amount: o.Amount, Status: o.Status, Result: o.Result}
		switch {
		case o.Status == Paid && now.Sub(o.PaidAt) >= grace:
			f.Reason, f.Since = ReasonPaidUnused, o.PaidAt
		case o.Status == Claimed && o.Result == "interrupted":
			f.Reason, f.Since = ReasonInterrupted, o.FinishedAt
		case o.Status == Claimed && o.FinishedAt.IsZero() && now.Sub(o.ClaimedAt) >= grace:
			f.Reason, f.Since = ReasonFillUnreported, o.ClaimedAt
		default:
			continue
		}
		out = append(out, f)
	}
	sort.Slice(out, func(i, j int) bool { return out[i].Since.Before(out[j].Since) })
	return out
}

// Reconcile asks Midtrans about every order whose QR ran out while it was still open here. Nobody may
// have been watching it (the board lost power, the webhook never came): if the customer paid anyway the
// order turns paid and shows up in NeedsAttention instead of staying open for ever. It returns how many
// orders it settled one way or the other.
func (s *Service) Reconcile(ctx context.Context) int {
	now := s.now()
	settled := 0
	for _, o := range s.store.All() {
		if o.Status != Pending || now.Before(o.ExpiresAt) {
			continue
		}
		before := o.Status
		got, err := s.Sync(ctx, o.ID)
		switch {
		case err != nil && now.After(o.ExpiresAt.Add(expiryGrace)):
			// Midtrans cannot be asked, but it can no longer take money for this QR either
			if u, _ := s.store.Update(o.ID, func(o *Order) bool {
				if o.Status != Pending {
					return false
				}
				o.Status = Expired
				return true
			}); u.Status != before {
				settled++
			}
		case err == nil && got.Status != before:
			settled++
		}
	}
	return settled
}

// Resolve closes the case of an order a person dealt with.
func (s *Service) Resolve(id string) (Order, error) {
	now := s.now()
	o, err := s.store.Update(id, func(o *Order) bool {
		if !o.ResolvedAt.IsZero() {
			return false
		}
		o.ResolvedAt = now
		return true
	})
	if err == nil {
		s.log.Info("order resolved", "order", id)
	}
	return o, err
}
