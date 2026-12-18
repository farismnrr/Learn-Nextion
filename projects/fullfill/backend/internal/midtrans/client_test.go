package midtrans_test

import (
	"context"
	"crypto/sha512"
	"encoding/hex"
	"errors"
	"strings"
	"testing"

	"github.com/farismnrr/Learn-Nextion/projects/fullfill/backend/internal/midtrans"
	"github.com/farismnrr/Learn-Nextion/projects/fullfill/backend/internal/midtranstest"
)

const key = "SB-Mid-server-test"

func setup(t *testing.T) (*midtrans.Client, *midtranstest.Fake) {
	f := midtranstest.New(t, key)
	return midtrans.New(false, key).WithBaseURL(f.URL + "/"), f
}

func TestChargeStatusCancel(t *testing.T) {
	c, f := setup(t)
	ctx := context.Background()
	ch, err := c.ChargeQRIS(ctx, midtrans.ChargeRequest{OrderID: "o1", Amount: 2000, ExpiryMinutes: 5})
	if err != nil {
		t.Fatal(err)
	}
	if !strings.HasPrefix(ch.QRString, "0002") || ch.QRImageURL == "" || ch.TransactionID == "" {
		t.Fatalf("incomplete charge: %+v", ch)
	}
	st, err := c.Status(ctx, "o1")
	if err != nil || st.State != "pending" || st.Code != "201" {
		t.Fatalf("status: %+v %v", st, err)
	}
	if amt, err := st.Amount(); err != nil || amt != 2000 {
		t.Fatalf("amount %d %v", amt, err)
	}
	f.SetState("o1", "expire")
	if st, _ = c.Status(ctx, "o1"); st.State != "expire" || st.Code != "407" {
		t.Fatalf("expired status: %+v", st)
	}
	if _, err := c.Cancel(ctx, "o1"); err != nil {
		t.Fatalf("cancel: %v", err)
	}
	f.SetState("o1", "settlement")
	var api *midtrans.APIError
	if _, err := c.Cancel(ctx, "o1"); !errors.As(err, &api) || api.Code != "412" {
		t.Fatalf("a paid order must refuse cancel, got %v", err)
	}
}

func TestErrors(t *testing.T) {
	c, f := setup(t)
	ctx := context.Background()
	if _, err := c.Status(ctx, "nope"); !errors.Is(err, midtrans.ErrNotFound) {
		t.Fatalf("want ErrNotFound, got %v", err)
	}
	if _, err := c.Cancel(ctx, "nope"); !errors.Is(err, midtrans.ErrNotFound) {
		t.Fatalf("want ErrNotFound, got %v", err)
	}
	var api *midtrans.APIError
	f.FailCharge = true
	if _, err := c.ChargeQRIS(ctx, midtrans.ChargeRequest{OrderID: "x", Amount: 1}); !errors.As(err, &api) || api.Code != "500" || !strings.Contains(api.Error(), "gateway error") {
		t.Fatalf("got %v", err)
	}
	wrong := midtrans.New(false, "SB-other").WithBaseURL(f.URL)
	if _, err := wrong.ChargeQRIS(ctx, midtrans.ChargeRequest{OrderID: "x", Amount: 1}); !errors.As(err, &api) || api.Code != "401" {
		t.Fatalf("a wrong key must give 401, got %v", err)
	}
	if _, err := wrong.Status(ctx, "x"); !errors.As(err, &api) {
		t.Fatalf("a status without a transaction_status is an API error, got %v", err)
	}
	f.Down = true
	if _, err := c.Status(ctx, "x"); err == nil || !strings.Contains(err.Error(), "not JSON") {
		t.Fatalf("a dead gateway must be an error, got %v", err)
	}
	f.Close()
	if _, err := c.Status(ctx, "x"); err == nil {
		t.Fatal("an unreachable gateway must be an error")
	}
}

func TestStatusAmount(t *testing.T) {
	if n, err := (midtrans.Status{GrossAmount: "2000.00"}).Amount(); err != nil || n != 2000 {
		t.Fatalf("%d %v", n, err)
	}
	for _, bad := range []string{"", "x", "-1.00"} {
		if _, err := (midtrans.Status{GrossAmount: bad}).Amount(); err == nil {
			t.Errorf("%q must fail", bad)
		}
	}
}

func TestEnvironments(t *testing.T) {
	if midtrans.New(true, "k") == nil || midtrans.New(false, "k") == nil {
		t.Fatal("clients must exist")
	}
}

func sign(order, code, gross, k string) string {
	sum := sha512.Sum512([]byte(order + code + gross + k))
	return hex.EncodeToString(sum[:])
}

func TestSignatureValid(t *testing.T) {
	good := sign("o1", "200", "2000.00", "k1")
	if !midtrans.SignatureValid("o1", "200", "2000.00", good, "k2", "", "k1") {
		t.Fatal("any configured key may have signed it")
	}
	if !midtrans.SignatureValid("o1", "200", "2000.00", strings.ToUpper(good), "k1") {
		t.Fatal("hex case must not matter")
	}
	for name, ok := range map[string]bool{
		"wrong amount": midtrans.SignatureValid("o1", "200", "1.00", good, "k1"),
		"wrong key":    midtrans.SignatureValid("o1", "200", "2000.00", good, "k9"),
		"no keys":      midtrans.SignatureValid("o1", "200", "2000.00", good),
		"not hex":      midtrans.SignatureValid("o1", "200", "2000.00", "zz", "k1"),
		"too short":    midtrans.SignatureValid("o1", "200", "2000.00", good[:20], "k1"),
	} {
		if ok {
			t.Errorf("%s must be rejected", name)
		}
	}
}
