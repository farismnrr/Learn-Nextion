package orders_test

import (
	"context"
	"errors"
	"fmt"
	"io"
	"log/slog"
	"os"
	"path/filepath"
	"sync"
	"sync/atomic"
	"testing"
	"time"

	"github.com/farismnrr/Learn-Nextion/projects/fullfill/backend/internal/midtrans"
	"github.com/farismnrr/Learn-Nextion/projects/fullfill/backend/internal/midtranstest"
	"github.com/farismnrr/Learn-Nextion/projects/fullfill/backend/internal/orders"
)

const key = "SB-Mid-server-test"

type clock struct {
	mu sync.Mutex
	t  time.Time
}

func (c *clock) now() time.Time { c.mu.Lock(); defer c.mu.Unlock(); return c.t }
func (c *clock) add(d time.Duration) {
	c.mu.Lock()
	defer c.mu.Unlock()
	c.t = c.t.Add(d)
}

type rig struct {
	svc   *orders.Service
	fake  *midtranstest.Fake
	clock *clock
	dir   string
}

func newRig(t *testing.T) *rig {
	t.Helper()
	r := &rig{clock: &clock{t: time.Date(2026, 12, 18, 10, 0, 0, 0, time.UTC)}, dir: t.TempDir()}
	r.fake = midtranstest.New(t, key)
	store, err := orders.OpenStore(r.dir, r.clock.now())
	if err != nil {
		t.Fatal(err)
	}
	gw := midtrans.New(false, key).WithBaseURL(r.fake.URL)
	r.svc = orders.NewService(store, gw, 2000, 5*time.Minute, slog.New(slog.NewTextHandler(io.Discard, nil)), r.clock.now)
	return r
}

var ctx = context.Background()

func (r *rig) create(t *testing.T) orders.Order {
	t.Helper()
	o, err := r.svc.Create(ctx, "d1")
	if err != nil {
		t.Fatal(err)
	}
	return o
}

func TestCreateReusesTheOpenOrder(t *testing.T) {
	r := newRig(t)
	a := r.create(t)
	if a.Status != orders.Pending || a.Amount != 2000 || a.QRString == "" || len(a.ID) > 50 {
		t.Fatalf("bad order %+v", a)
	}
	if b := r.create(t); b.ID != a.ID || r.fake.Charges != 1 {
		t.Fatalf("a retry must get the same QR, charges=%d", r.fake.Charges)
	}
	if o2, _ := r.svc.Create(ctx, "d2"); o2.ID == a.ID {
		t.Fatal("another dispenser needs its own order")
	}
	r.clock.add(6 * time.Minute)
	if c := r.create(t); c.ID == a.ID {
		t.Fatal("an expired order must not be reused")
	}
}

func TestCreateFailureStoresNothing(t *testing.T) {
	r := newRig(t)
	r.fake.FailCharge = true
	if _, err := r.svc.Create(ctx, "d1"); err == nil {
		t.Fatal("expected an error")
	}
	r.fake.FailCharge = false
	if r.create(t).ID == "" {
		t.Fatal("must recover once Midtrans does")
	}
}

func TestPollingSeesPaymentWithoutWebhook(t *testing.T) {
	r := newRig(t)
	o := r.create(t)
	r.fake.SetState(o.ID, "settlement")
	if got, _ := r.svc.Get(ctx, o.ID); got.Status != orders.Pending {
		t.Fatal("Midtrans must not be asked again within a few seconds")
	}
	r.clock.add(5 * time.Second)
	got, err := r.svc.Get(ctx, o.ID)
	if err != nil || got.Status != orders.Paid || got.PaidAt.IsZero() {
		t.Fatalf("got %+v %v", got, err)
	}
	if _, err := r.svc.Get(ctx, "ff-unknown"); !errors.Is(err, orders.ErrNotFound) {
		t.Fatalf("got %v", err)
	}
}

func TestSyncAndAmountMismatch(t *testing.T) {
	r := newRig(t)
	o := r.create(t)
	r.fake.SetAmount(o.ID, 1)
	r.fake.SetState(o.ID, "settlement")
	if _, err := r.svc.Sync(ctx, o.ID); !errors.Is(err, orders.ErrAmountMismatch) {
		t.Fatalf("want a mismatch, got %v", err)
	}
	if got, _ := r.svc.Get(ctx, o.ID); got.Status != orders.Pending {
		t.Fatal("a wrong amount must never mark an order paid")
	}
	r.fake.SetAmount(o.ID, 2000)
	if got, err := r.svc.Sync(ctx, o.ID); err != nil || got.Status != orders.Paid {
		t.Fatalf("got %+v %v", got, err)
	}
	if _, err := r.svc.Sync(ctx, "ff-unknown"); !errors.Is(err, orders.ErrNotFound) {
		t.Fatalf("got %v", err)
	}
}

func TestSyncWhenMidtransFails(t *testing.T) {
	r := newRig(t)
	o := r.create(t)
	r.fake.Down = true
	if _, err := r.svc.Sync(ctx, o.ID); err == nil {
		t.Fatal("Midtrans being down must surface, so the webhook is retried")
	}
}

func TestClaimOnlyOnce(t *testing.T) {
	r := newRig(t)
	o := r.create(t)
	if _, _, err := r.svc.Claim(o.ID, ""); !errors.Is(err, orders.ErrNotPaid) {
		t.Fatalf("an unpaid order cannot be claimed, got %v", err)
	}
	r.fake.SetState(o.ID, "settlement")
	if _, err := r.svc.Sync(ctx, o.ID); err != nil {
		t.Fatal(err)
	}
	if got, _, err := r.svc.Claim(o.ID, ""); err != nil || got.Status != orders.Claimed {
		t.Fatalf("got %+v %v", got, err)
	}
	if _, _, err := r.svc.Claim(o.ID, ""); !errors.Is(err, orders.ErrAlreadyClaimed) {
		t.Fatalf("a second fill for one payment, got %v", err)
	}
	if _, _, err := r.svc.Claim("ff-unknown", ""); !errors.Is(err, orders.ErrNotFound) {
		t.Fatalf("got %v", err)
	}
	r.fake.SetState(o.ID, "refund")
	if got, _ := r.svc.Sync(ctx, o.ID); got.Status != orders.Claimed {
		t.Fatal("once the dispenser started, later Midtrans news changes nothing")
	}
}

func TestCancel(t *testing.T) {
	r := newRig(t)
	o := r.create(t)
	got, err := r.svc.Cancel(ctx, o.ID)
	if err != nil || got.Status != orders.Canceled {
		t.Fatalf("got %+v %v", got, err)
	}
	if again, err := r.svc.Cancel(ctx, o.ID); err != nil || again.Status != orders.Canceled {
		t.Fatalf("cancelling twice must be harmless: %+v %v", again, err)
	}
	if _, err := r.svc.Cancel(ctx, "ff-unknown"); !errors.Is(err, orders.ErrNotFound) {
		t.Fatalf("got %v", err)
	}

	paid := r.create(t)
	r.fake.SetState(paid.ID, "settlement")
	if got, err := r.svc.Cancel(ctx, paid.ID); !errors.Is(err, orders.ErrCannotCancel) || got.Status != orders.Paid {
		t.Fatalf("paid a moment ago, we only learn it from the refused cancel: %+v %v", got, err)
	}
	if _, err := r.svc.Cancel(ctx, paid.ID); !errors.Is(err, orders.ErrCannotCancel) {
		t.Fatalf("got %v", err)
	}
}

func TestCancelWhenMidtransIsDown(t *testing.T) {
	r := newRig(t)
	o := r.create(t)
	r.fake.Down = true
	if _, err := r.svc.Cancel(ctx, o.ID); err == nil {
		t.Fatal("expected an error")
	}
}

func TestExpiryAndLatePayment(t *testing.T) {
	r := newRig(t)
	o := r.create(t)
	r.fake.SetState(o.ID, "expire")
	r.clock.add(10 * time.Second)
	if got, _ := r.svc.Get(ctx, o.ID); got.Status != orders.Expired {
		t.Fatalf("got %v", got.Status)
	}
	r.fake.SetState(o.ID, "settlement") // money that arrived anyway must not be lost
	if got, err := r.svc.Sync(ctx, o.ID); err != nil || got.Status != orders.Paid {
		t.Fatalf("got %+v %v", got, err)
	}
}

func TestMidtransDownPastExpiry(t *testing.T) {
	r := newRig(t)
	o := r.create(t)
	r.fake.Down = true
	r.clock.add(10 * time.Second)
	if got, _ := r.svc.Get(ctx, o.ID); got.Status != orders.Pending {
		t.Fatal("still inside the order's time: keep waiting")
	}
	r.clock.add(6 * time.Minute)
	if got, _ := r.svc.Get(ctx, o.ID); got.Status != orders.Expired {
		t.Fatalf("Midtrans can no longer take the money, got %v", got.Status)
	}
}

func TestOtherStates(t *testing.T) {
	for state, want := range map[string]orders.Status{
		"deny": orders.Failed, "failure": orders.Failed, "cancel": orders.Canceled,
		"capture": orders.Pending, "something-new": orders.Pending,
	} {
		r := newRig(t)
		o := r.create(t)
		r.fake.SetState(o.ID, state)
		if got, _ := r.svc.Sync(ctx, o.ID); got.Status != want {
			t.Errorf("%s -> %v, want %v", state, got.Status, want)
		}
	}
	r := newRig(t)
	o := r.create(t)
	r.fake.SetState(o.ID, "settlement")
	_, _ = r.svc.Sync(ctx, o.ID)
	r.fake.SetState(o.ID, "partial_refund")
	if got, _ := r.svc.Sync(ctx, o.ID); got.Status != orders.Refunded {
		t.Fatalf("refund before the fill: %v", got.Status)
	}
}

func TestStoreSurvivesRestartAndPrunes(t *testing.T) {
	r := newRig(t)
	o := r.create(t)
	r.fake.SetState(o.ID, "settlement")
	_, _ = r.svc.Sync(ctx, o.ID)

	st, err := orders.OpenStore(r.dir, r.clock.now())
	if err != nil {
		t.Fatal(err)
	}
	if got, ok := st.Get(o.ID); !ok || got.Status != orders.Paid {
		t.Fatalf("the order must survive a restart: %+v %v", got, ok)
	}
	if st, _ = orders.OpenStore(r.dir, r.clock.now().Add(31*24*time.Hour)); st != nil {
		if _, ok := st.Get(o.ID); ok {
			t.Fatal("finished orders older than 30 days are dropped")
		}
	}
	if info, err := os.Stat(filepath.Join(r.dir, "orders.json")); err != nil || info.Mode().Perm() != 0o600 {
		t.Fatalf("the file holds payment data, mode must be 0600: %v %v", info, err)
	}
}

func TestStoreErrors(t *testing.T) {
	dir := t.TempDir()
	_ = os.WriteFile(filepath.Join(dir, "orders.json"), []byte("{not json"), 0o600)
	if _, err := orders.OpenStore(dir, time.Now()); err == nil {
		t.Fatal("a corrupt file must stop the service, not silently lose orders")
	}
	file := filepath.Join(t.TempDir(), "file")
	_ = os.WriteFile(file, nil, 0o600)
	if _, err := orders.OpenStore(file, time.Now()); err == nil {
		t.Fatal("a data dir that is a file must fail")
	}
	unreadable := t.TempDir()
	_ = os.Mkdir(filepath.Join(unreadable, "orders.json"), 0o700) // reading a directory fails
	if _, err := orders.OpenStore(unreadable, time.Now()); err == nil {
		t.Fatal("an unreadable file must fail")
	}
}

func TestSaveFailureIsReported(t *testing.T) {
	r := newRig(t)
	o := r.create(t)
	if err := os.Chmod(r.dir, 0o500); err != nil {
		t.Skip("cannot make the dir read-only here")
	}
	t.Cleanup(func() { _ = os.Chmod(r.dir, 0o700) })
	if os.Geteuid() == 0 {
		t.Skip("root ignores permissions")
	}
	r.fake.SetState(o.ID, "settlement")
	if _, err := r.svc.Sync(ctx, o.ID); err == nil {
		t.Fatal("an order that could not be saved must not be reported as handled")
	}
	if _, err := r.svc.Create(ctx, "d9"); err == nil {
		t.Fatal("an order that could not be saved must not be created")
	}
	if tx, _ := r.fake.Tx(o.ID); tx.State == "" {
		t.Fatal("fake lost the transaction")
	}
}

func TestClaimIsIdempotentForTheSameKey(t *testing.T) {
	r := newRig(t)
	o := r.create(t)
	r.fake.SetState(o.ID, "settlement")
	if _, err := r.svc.Sync(ctx, o.ID); err != nil {
		t.Fatal(err)
	}
	first, replayed, err := r.svc.Claim(o.ID, "key-one-aaaa")
	if err != nil || replayed || first.Status != orders.Claimed {
		t.Fatalf("the first claim wins: %+v replayed=%v %v", first, replayed, err)
	}
	again, replayed, err := r.svc.Claim(o.ID, "key-one-aaaa")
	if err != nil || !replayed || again.Status != orders.Claimed || !again.ClaimedAt.Equal(first.ClaimedAt) {
		t.Fatalf("the same key after a lost answer gets the same success: %+v replayed=%v %v", again, replayed, err)
	}
	if _, _, err := r.svc.Claim(o.ID, "key-two-bbbb"); !errors.Is(err, orders.ErrAlreadyClaimed) {
		t.Fatalf("another key is another claim: %v", err)
	}
	if _, _, err := r.svc.Claim(o.ID, ""); !errors.Is(err, orders.ErrAlreadyClaimed) {
		t.Fatalf("no key is no proof: %v", err)
	}
}

func TestClaimRaceHasOneWinner(t *testing.T) {
	r := newRig(t)
	o := r.create(t)
	r.fake.SetState(o.ID, "settlement")
	if _, err := r.svc.Sync(ctx, o.ID); err != nil {
		t.Fatal(err)
	}
	const n = 16
	var wins, replays, refused int32
	var wg sync.WaitGroup
	for i := 0; i < n; i++ {
		wg.Add(1)
		go func(i int) {
			defer wg.Done()
			key := "same-key-0001"
			if i%2 == 1 { // half of the callers use a different key
				key = fmt.Sprintf("other-key-%04d", i)
			}
			_, replayed, err := r.svc.Claim(o.ID, key)
			switch {
			case err != nil:
				atomic.AddInt32(&refused, 1)
			case replayed:
				atomic.AddInt32(&replays, 1)
			default:
				atomic.AddInt32(&wins, 1)
			}
		}(i)
	}
	wg.Wait()
	if wins != 1 {
		t.Fatalf("exactly one claim may win, got %d (replays %d, refused %d)", wins, replays, refused)
	}
}

func TestFinishRecordsHowAClaimedFillEnded(t *testing.T) {
	r := newRig(t)
	o := r.create(t)
	if _, err := r.svc.Finish(o.ID, "completed"); !errors.Is(err, orders.ErrNotClaimed) {
		t.Fatalf("an order that is not even paid cannot be finished: %v", err)
	}
	r.fake.SetState(o.ID, "settlement")
	if _, err := r.svc.Sync(ctx, o.ID); err != nil {
		t.Fatal(err)
	}
	if _, err := r.svc.Finish(o.ID, "completed"); !errors.Is(err, orders.ErrNotClaimed) {
		t.Fatalf("paid but not used: %v", err)
	}
	if _, _, err := r.svc.Claim(o.ID, "key-for-finish"); err != nil {
		t.Fatal(err)
	}
	if _, err := r.svc.Finish(o.ID, "done!"); !errors.Is(err, orders.ErrBadResult) {
		t.Fatalf("only two results exist: %v", err)
	}
	got, err := r.svc.Finish(o.ID, "interrupted")
	if err != nil || got.Result != "interrupted" || got.FinishedAt.IsZero() {
		t.Fatalf("%+v %v", got, err)
	}
	if again, err := r.svc.Finish(o.ID, "interrupted"); err != nil || !again.FinishedAt.Equal(got.FinishedAt) {
		t.Fatalf("the same report twice is harmless and keeps the first time: %+v %v", again, err)
	}
	if _, err := r.svc.Finish(o.ID, "completed"); !errors.Is(err, orders.ErrAlreadyEnded) {
		t.Fatalf("a fill does not end twice in different ways: %v", err)
	}
	if _, err := r.svc.Finish("ff-unknown", "completed"); !errors.Is(err, orders.ErrNotFound) {
		t.Fatalf("%v", err)
	}
}
