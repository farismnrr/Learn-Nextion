// Command fullfill-backend creates QRIS payments at Midtrans for the FullFill dispensers and
// tells them when a QR was really paid.
package main

import (
	"context"
	"errors"
	"flag"
	"fmt"
	"io"
	"log/slog"
	"net/http"
	"os"
	"os/signal"
	"syscall"
	"time"

	"github.com/farismnrr/Learn-Nextion/projects/fullfill/backend/internal/api"
	"github.com/farismnrr/Learn-Nextion/projects/fullfill/backend/internal/config"
	"github.com/farismnrr/Learn-Nextion/projects/fullfill/backend/internal/midtrans"
	"github.com/farismnrr/Learn-Nextion/projects/fullfill/backend/internal/orders"
)

// Set by release.sh with -ldflags.
var (
	version = "dev"
	commit  = "none"
)

func main() {
	ctx, stop := signal.NotifyContext(context.Background(), syscall.SIGINT, syscall.SIGTERM)
	code := cli(ctx, os.Args[1:], os.Stdout, os.Stderr)
	stop()
	os.Exit(code)
}

// cli is main without the process around it: it returns the exit code.
func cli(ctx context.Context, args []string, stdout, stderr io.Writer) int {
	fs := flag.NewFlagSet("fullfill-backend", flag.ContinueOnError)
	fs.SetOutput(stderr)
	showVersion := fs.Bool("version", false, "print the version and exit")
	envFile := fs.String("env", ".env", "optional file of KEY=VALUE settings (real environment variables win)")
	if err := fs.Parse(args); err != nil {
		return 2
	}
	if *showVersion {
		fmt.Fprintf(stdout, "fullfill-backend %s (%s)\n", version, commit)
		return 0
	}
	log := slog.New(slog.NewJSONHandler(stdout, nil))
	if err := run(ctx, *envFile, log); err != nil {
		log.Error("stopped", "err", err)
		return 1
	}
	return 0
}

// run serves until ctx is cancelled (a signal, in production).
func run(ctx context.Context, envFile string, log *slog.Logger) error {
	if err := config.LoadDotEnv(envFile); err != nil {
		return err
	}
	cfg, err := config.Load(os.Getenv)
	if err != nil {
		return fmt.Errorf("settings: %w", err)
	}
	store, err := orders.OpenStore(cfg.DataDir, time.Now())
	if err != nil {
		return err
	}
	gw := midtrans.New(cfg.Midtrans.Production, cfg.Midtrans.ServerKey)
	svc := orders.NewService(store, gw, cfg.PriceIDR, cfg.OrderTTL, log, time.Now)
	handler := api.New(api.Options{
		Service:        svc,
		Devices:        cfg.Devices,
		SignatureKeys:  []string{cfg.Midtrans.ServerKey, cfg.Midtrans.SignatureKey},
		RequireHTTPS:   cfg.RequireHTTPS,
		AdminKey:       cfg.AdminKey,
		AttentionGrace: cfg.AttentionGrace,
		Log:            log,
		Now:            time.Now,
	})
	srv := &http.Server{
		Addr: cfg.Addr, Handler: handler,
		ReadHeaderTimeout: 5 * time.Second, ReadTimeout: 15 * time.Second,
		WriteTimeout: 30 * time.Second, IdleTimeout: 60 * time.Second,
	}

	go watch(ctx, svc, cfg.AttentionGrace, watchEvery, log)
	errc := make(chan error, 1)
	go func() { errc <- srv.ListenAndServe() }()
	env := "sandbox"
	if cfg.Midtrans.Production {
		env = "production"
	}
	log.Info("listening", "addr", cfg.Addr, "version", version, "midtrans", env, "devices", len(cfg.Devices), "price", cfg.PriceIDR)

	select {
	case err := <-errc:
		return err
	case <-ctx.Done():
	}
	shutdown, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	if err := srv.Shutdown(shutdown); err != nil && !errors.Is(err, http.ErrServerClosed) {
		return err
	}
	return nil
}

// watch looks for orders that need a person every few minutes and writes each one to the log once
// (a log alert on "needs attention" is the simplest way to be told). It also settles orders whose
// QR ran out unwatched, so a payment nobody noticed is found without anyone opening the report.
const watchEvery = 5 * time.Minute

func watch(ctx context.Context, svc *orders.Service, grace, every time.Duration, log *slog.Logger) {
	seen := map[string]bool{}
	tick := time.NewTicker(every)
	defer tick.Stop()
	for {
		c, cancel := context.WithTimeout(ctx, 2*time.Minute)
		svc.Reconcile(c)
		cancel()
		for _, f := range svc.NeedsAttention(grace) {
			if !seen[f.ID+f.Reason] {
				seen[f.ID+f.Reason] = true
				log.Warn("order needs attention", "order", f.ID, "device", f.DeviceID, "reason", f.Reason, "amount", f.Amount, "since", f.Since)
			}
		}
		select {
		case <-ctx.Done():
			return
		case <-tick.C:
		}
	}
}
