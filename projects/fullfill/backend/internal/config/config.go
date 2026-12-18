// Package config reads the settings from the environment (and an optional .env file).
package config

import (
	"bufio"
	"errors"
	"fmt"
	"io"
	"os"
	"regexp"
	"strconv"
	"strings"
	"time"
)

// Midtrans holds the payment gateway settings.
type Midtrans struct {
	Production   bool
	MerchantID   string
	ServerKey    string // charges and status checks
	SignatureKey string // optional second key that may sign notifications
	ClientKey    string // not used by this service, kept so one .env serves every app
}

// Config is everything the service needs to run.
type Config struct {
	Addr      string
	DataDir   string
	PublicURL string
	// Devices maps a dispenser id to its own secret. The dispenser sends the secret as
	// X-Device-Key and the server learns who it is from the key, never from the request.
	Devices        map[string]string
	AdminKey       string        // lets an operator read the report of orders that need a person; empty turns it off
	AttentionGrace time.Duration // how long a paid order may stay unused before it is reported
	RequireHTTPS   bool          // refuse requests the proxy says came in over plain http
	PriceIDR       int64         // one fill of one tumbler; the server decides it, never the dispenser
	OrderTTL       time.Duration
	Midtrans       Midtrans
}

// Load builds a Config from get (os.Getenv in production) and reports every problem at once.
func Load(get func(string) string) (Config, error) {
	c := Config{
		Addr:      orDefault(get("ADDR"), "127.0.0.1:8080"),
		DataDir:   orDefault(get("DATA_DIR"), "data"),
		PublicURL: strings.TrimRight(get("PUBLIC_URL"), "/"),
		Midtrans: Midtrans{
			MerchantID:   get("MIDTRANS_MERCHANT_ID"),
			ServerKey:    get("MIDTRANS_SERVER_KEY"),
			SignatureKey: get("MIDTRANS_SIGNATURE_SECRET_KEY"),
			ClientKey:    get("MIDTRANS_CLIENT_KEY"),
		},
	}
	var errs []error

	price, err := intEnv(get, "PRICE_IDR", 2000, 1, 10_000_000)
	errs = append(errs, err)
	c.PriceIDR = int64(price)
	ttl, err := intEnv(get, "ORDER_TTL_MINUTES", 5, 1, 60)
	errs = append(errs, err)
	c.OrderTTL = time.Duration(ttl) * time.Minute

	if v := get("MIDTRANS_IS_PRODUCTION"); v != "" {
		prod, err := strconv.ParseBool(v)
		if err != nil {
			errs = append(errs, fmt.Errorf("MIDTRANS_IS_PRODUCTION: %q is not true or false", v))
		}
		c.Midtrans.Production = prod
	}

	switch key := c.Midtrans.ServerKey; {
	case key == "":
		errs = append(errs, errors.New("MIDTRANS_SERVER_KEY is required"))
	case c.Midtrans.Production && strings.HasPrefix(key, "SB-"):
		errs = append(errs, errors.New("MIDTRANS_IS_PRODUCTION=true but the server key is a sandbox key"))
	case !c.Midtrans.Production && !strings.HasPrefix(key, "SB-"):
		errs = append(errs, errors.New("MIDTRANS_IS_PRODUCTION=false but the server key is not a sandbox key (SB-...)"))
	}
	devices, err := ParseDevices(get("DEVICE_KEYS"))
	errs = append(errs, err)
	c.Devices = devices
	c.RequireHTTPS = get("REQUIRE_HTTPS") != "false"
	if c.AdminKey = get("ADMIN_KEY"); c.AdminKey != "" && len(c.AdminKey) < 24 {
		errs = append(errs, errors.New("ADMIN_KEY needs at least 24 characters (or leave it empty to turn the report off)"))
	}
	if c.AdminKey != "" {
		for _, key := range c.Devices {
			if key == c.AdminKey {
				errs = append(errs, errors.New("ADMIN_KEY must not be the key of a dispenser"))
			}
		}
	}
	grace, err := intEnv(get, "ATTENTION_GRACE_MINUTES", 3, 0, 1440)
	errs = append(errs, err)
	c.AttentionGrace = time.Duration(grace) * time.Minute
	return c, errors.Join(errs...)
}

var deviceID = regexp.MustCompile(`^[a-z0-9][a-z0-9_-]{0,31}$`)

// ParseDevices reads "id:key,id:key". Every key needs at least 24 characters and no two
// dispensers may share one, so a stolen key only exposes its own dispenser.
func ParseDevices(raw string) (map[string]string, error) {
	out := map[string]string{}
	seen := map[string]bool{}
	for _, pair := range strings.Split(raw, ",") {
		pair = strings.TrimSpace(pair)
		if pair == "" {
			continue
		}
		id, key, ok := strings.Cut(pair, ":")
		switch {
		case !ok || !deviceID.MatchString(id):
			return nil, fmt.Errorf("DEVICE_KEYS: %q is not id:key (id is a-z, 0-9, - or _)", id)
		case len(key) < 24:
			return nil, fmt.Errorf("DEVICE_KEYS: the key of %q needs at least 24 characters", id)
		case seen[key]:
			return nil, fmt.Errorf("DEVICE_KEYS: %q reuses another dispenser's key", id)
		}
		seen[key] = true
		out[id] = key
	}
	if len(out) == 0 {
		return nil, errors.New("DEVICE_KEYS is required, for example fullfill-01:<24+ random characters>")
	}
	return out, nil
}

func orDefault(v, def string) string {
	if v == "" {
		return def
	}
	return v
}

func intEnv(get func(string) string, name string, def, lo, hi int) (int, error) {
	raw := get(name)
	if raw == "" {
		return def, nil
	}
	n, err := strconv.Atoi(raw)
	if err != nil || n < lo || n > hi {
		return def, fmt.Errorf("%s: %q must be a whole number from %d to %d", name, raw, lo, hi)
	}
	return n, nil
}

// ParseDotEnv reads KEY=VALUE lines. Blank lines and lines starting with # are skipped,
// "export " is allowed and one pair of quotes around the value is removed.
func ParseDotEnv(r io.Reader) (map[string]string, error) {
	out := map[string]string{}
	sc := bufio.NewScanner(r)
	for n := 1; sc.Scan(); n++ {
		line := strings.TrimSpace(sc.Text())
		if line == "" || strings.HasPrefix(line, "#") {
			continue
		}
		line = strings.TrimSpace(strings.TrimPrefix(line, "export "))
		key, val, ok := strings.Cut(line, "=")
		key = strings.TrimSpace(key)
		if !ok || key == "" {
			return nil, fmt.Errorf("line %d: expected KEY=VALUE", n)
		}
		val = strings.TrimSpace(val)
		if len(val) >= 2 && (val[0] == '"' || val[0] == '\'') && val[len(val)-1] == val[0] {
			val = val[1 : len(val)-1]
		}
		out[key] = val
	}
	return out, sc.Err()
}

// LoadDotEnv copies the file's pairs into the process environment without overriding
// anything that is already set. A missing file is not an error.
func LoadDotEnv(path string) error {
	f, err := os.Open(path)
	if errors.Is(err, os.ErrNotExist) {
		return nil
	}
	if err != nil {
		return err
	}
	defer f.Close()
	pairs, err := ParseDotEnv(f)
	if err != nil {
		return fmt.Errorf("%s: %w", path, err)
	}
	for k, v := range pairs {
		if _, set := os.LookupEnv(k); !set {
			if err := os.Setenv(k, v); err != nil {
				return err
			}
		}
	}
	return nil
}
