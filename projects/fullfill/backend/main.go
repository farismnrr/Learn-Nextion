// Command fullfill-backend creates QRIS payments at Midtrans for the FullFill dispensers and
// tells them when a QR was really paid.
package main

import (
	"context"
	"errors"
	"flag"
	"fmt"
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
	showVersion := flag.Bool("version", false, "print the version and exit")
	envFile := flag.String("env", ".env", "optional file of KEY=VALUE settings (real environment variables win)")
	flag.Parse()
	if *showVersion {
		fmt.Printf("fullfill-backend %s (%s)\n", version, commit)
		return
	}
	log := slog.New(slog.NewJSONHandler(os.Stdout, nil))
	if err := run(*envFile, log); err != nil {
		log.Error("stopped", "err", err)
		os.Exit(1)
	}
}

func run(envFile string, log *slog.Logger) error {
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
		Service:       svc,
		Devices:       cfg.Devices,
		SignatureKeys: []string{cfg.Midtrans.ServerKey, cfg.Midtrans.SignatureKey},
		RequireHTTPS:  cfg.RequireHTTPS,
		Log:           log,
		Now:           time.Now,
	})
	srv := &http.Server{
		Addr: cfg.Addr, Handler: handler,
		ReadHeaderTimeout: 5 * time.Second, ReadTimeout: 15 * time.Second,
		WriteTimeout: 30 * time.Second, IdleTimeout: 60 * time.Second,
	}

	ctx, stop := signal.NotifyContext(context.Background(), syscall.SIGINT, syscall.SIGTERM)
	defer stop()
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
