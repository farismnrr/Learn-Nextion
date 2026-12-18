package orders

import "testing"

// Midtrans' words, one by one, and what each means for an order.
func TestMapState(t *testing.T) {
	for _, c := range []struct {
		state, fraud string
		want         Status
	}{
		{"settlement", "", Paid},
		{"capture", "accept", Paid},
		{"capture", "challenge", Pending}, // a card payment held for review is not money yet
		{"capture", "deny", Pending},
		{"expire", "", Expired},
		{"cancel", "", Canceled},
		{"deny", "", Failed},
		{"failure", "", Failed},
		{"refund", "", Refunded},
		{"partial_refund", "", Refunded},
		{"chargeback", "", Refunded},
		{"partial_chargeback", "", Refunded},
		{"pending", "", Pending},
		{"authorize", "", Pending},
		{"something-new", "", Pending}, // a word we do not know changes nothing
		{"", "", Pending},
	} {
		if got := mapState(c.state, c.fraud); got != c.want {
			t.Errorf("%q/%q -> %v, want %v", c.state, c.fraud, got, c.want)
		}
	}
}
