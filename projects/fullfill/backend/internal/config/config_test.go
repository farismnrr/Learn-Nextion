package config

import (
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

const goodKey = "0123456789abcdef0123456789abcdef"

func env(m map[string]string) func(string) string { return func(k string) string { return m[k] } }

func base() map[string]string {
	return map[string]string{"MIDTRANS_SERVER_KEY": "SB-Mid-server-x", "DEVICE_KEYS": "fullfill-01:" + goodKey}
}

func TestLoadDefaults(t *testing.T) {
	c, err := Load(env(base()))
	if err != nil {
		t.Fatal(err)
	}
	if c.Addr != "127.0.0.1:8080" || c.PriceIDR != 2000 || c.OrderTTL != 5*time.Minute || !c.RequireHTTPS || c.Midtrans.Production {
		t.Fatalf("unexpected defaults: %+v", c)
	}
	if c.Devices["fullfill-01"] != goodKey {
		t.Fatal("device key not read")
	}
}

func TestLoadReportsEveryProblem(t *testing.T) {
	_, err := Load(env(map[string]string{"PRICE_IDR": "abc", "ORDER_TTL_MINUTES": "0", "MIDTRANS_IS_PRODUCTION": "maybe"}))
	if err == nil {
		t.Fatal("expected errors")
	}
	for _, want := range []string{"PRICE_IDR", "ORDER_TTL_MINUTES", "MIDTRANS_IS_PRODUCTION", "MIDTRANS_SERVER_KEY", "DEVICE_KEYS"} {
		if !strings.Contains(err.Error(), want) {
			t.Errorf("missing %s in %q", want, err)
		}
	}
}

func TestKeyMustMatchEnvironment(t *testing.T) {
	m := base()
	m["MIDTRANS_IS_PRODUCTION"] = "true"
	if _, err := Load(env(m)); err == nil || !strings.Contains(err.Error(), "sandbox key") {
		t.Fatalf("production with a sandbox key must fail, got %v", err)
	}
	m = base()
	m["MIDTRANS_SERVER_KEY"] = "Mid-server-live"
	if _, err := Load(env(m)); err == nil || !strings.Contains(err.Error(), "not a sandbox key") {
		t.Fatalf("sandbox with a live key must fail, got %v", err)
	}
	m["MIDTRANS_IS_PRODUCTION"] = "true"
	if _, err := Load(env(m)); err != nil {
		t.Fatalf("a live key in production is fine: %v", err)
	}
}

func TestRequireHTTPSCanBeTurnedOff(t *testing.T) {
	m := base()
	m["REQUIRE_HTTPS"] = "false"
	if c, _ := Load(env(m)); c.RequireHTTPS {
		t.Fatal("REQUIRE_HTTPS=false was ignored")
	}
}

func TestParseDevices(t *testing.T) {
	d, err := ParseDevices(" a-1:" + goodKey + " , b_2:" + goodKey[:30] + "xx ,")
	if err != nil || len(d) != 2 {
		t.Fatalf("got %v %v", d, err)
	}
	for name, raw := range map[string]string{
		"empty": "", "no colon": "abc", "bad id": "Bad Id:" + goodKey, "short key": "a:short",
		"shared key": "a:" + goodKey + ",b:" + goodKey,
	} {
		if _, err := ParseDevices(raw); err == nil {
			t.Errorf("%s should fail", name)
		}
	}
}

func TestParseDotEnv(t *testing.T) {
	got, err := ParseDotEnv(strings.NewReader("# c\n\nA=1\nexport B = \"two words\"\nC='x'\nD=key-with.dot.\n"))
	if err != nil {
		t.Fatal(err)
	}
	want := map[string]string{"A": "1", "B": "two words", "C": "x", "D": "key-with.dot."}
	for k, v := range want {
		if got[k] != v {
			t.Errorf("%s = %q, want %q", k, got[k], v)
		}
	}
	if _, err := ParseDotEnv(strings.NewReader("no equals sign")); err == nil {
		t.Fatal("a line without = must fail")
	}
}

func TestLoadDotEnv(t *testing.T) {
	if err := LoadDotEnv(filepath.Join(t.TempDir(), "missing")); err != nil {
		t.Fatalf("a missing file is fine: %v", err)
	}
	path := filepath.Join(t.TempDir(), ".env")
	if err := os.WriteFile(path, []byte("FF_TEST_NEW=from-file\nFF_TEST_SET=from-file\n"), 0o600); err != nil {
		t.Fatal(err)
	}
	t.Setenv("FF_TEST_SET", "from-env")
	t.Cleanup(func() { os.Unsetenv("FF_TEST_NEW") })
	if err := LoadDotEnv(path); err != nil {
		t.Fatal(err)
	}
	if os.Getenv("FF_TEST_NEW") != "from-file" || os.Getenv("FF_TEST_SET") != "from-env" {
		t.Fatal("the file must fill gaps and never override the environment")
	}
	bad := filepath.Join(t.TempDir(), "bad")
	_ = os.WriteFile(bad, []byte("oops"), 0o600)
	if err := LoadDotEnv(bad); err == nil {
		t.Fatal("a broken file must be reported")
	}
	if err := LoadDotEnv(t.TempDir()); err == nil {
		t.Fatal("a directory is not a readable file")
	}
}

func TestAdminKeyIsOptionalButMustBeStrongAndSeparate(t *testing.T) {
	if c, err := Load(env(base())); err != nil || c.AdminKey != "" || c.AttentionGrace != 3*time.Minute {
		t.Fatalf("off by default: %+v %v", c, err)
	}
	m := base()
	m["ADMIN_KEY"] = "admin-key-0123456789abcdefghij"
	m["ATTENTION_GRACE_MINUTES"] = "10"
	if c, err := Load(env(m)); err != nil || c.AdminKey != m["ADMIN_KEY"] || c.AttentionGrace != 10*time.Minute {
		t.Fatalf("%+v %v", c, err)
	}
	m["ADMIN_KEY"] = "short"
	if _, err := Load(env(m)); err == nil || !strings.Contains(err.Error(), "ADMIN_KEY") {
		t.Fatalf("a short key is refused: %v", err)
	}
	m["ADMIN_KEY"] = goodKey
	if _, err := Load(env(m)); err == nil || !strings.Contains(err.Error(), "dispenser") {
		t.Fatalf("the operator key must differ from a dispenser's: %v", err)
	}
	m["ADMIN_KEY"], m["ATTENTION_GRACE_MINUTES"] = "admin-key-0123456789abcdefghij", "x"
	if _, err := Load(env(m)); err == nil || !strings.Contains(err.Error(), "ATTENTION_GRACE_MINUTES") {
		t.Fatalf("%v", err)
	}
}

func TestAddressAndPathsCanBeSet(t *testing.T) {
	m := base()
	m["ADDR"], m["DATA_DIR"], m["PUBLIC_URL"] = "0.0.0.0:9000", "/var/lib/x", "https://pay.example/"
	c, err := Load(env(m))
	if err != nil || c.Addr != "0.0.0.0:9000" || c.DataDir != "/var/lib/x" || c.PublicURL != "https://pay.example" {
		t.Fatalf("%+v %v", c, err)
	}
}

func TestLoadDotEnvReportsAFileItCannotUse(t *testing.T) {
	dir := t.TempDir()
	file := filepath.Join(dir, "plain")
	if err := os.WriteFile(file, []byte("x"), 0o600); err != nil {
		t.Fatal(err)
	}
	if err := LoadDotEnv(filepath.Join(file, "inside")); err == nil { // a path through a file: not "missing", broken
		t.Fatal("a path that cannot be opened must be reported, not mistaken for no file")
	}
	bad := filepath.Join(dir, "bad.env")
	_ = os.WriteFile(bad, []byte("A=1\nnot a pair\n"), 0o600)
	if err := LoadDotEnv(bad); err == nil || !strings.Contains(err.Error(), "bad.env") {
		t.Fatalf("%v", err)
	}
	withNul := filepath.Join(dir, "nul.env")
	_ = os.WriteFile(withNul, []byte("BAD\x00KEY=1\n"), 0o600)
	if err := LoadDotEnv(withNul); err == nil {
		t.Fatal("a name the environment cannot hold is an error")
	}
}
