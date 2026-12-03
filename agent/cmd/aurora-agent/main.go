package main

import (
	"context"
	"flag"
	"fmt"
	"os"
	"os/signal"
	"syscall"
	"time"

	"github.com/blowingwind05/aurora/agent"
)

func run() error {
	listen := flag.String("listen", "127.0.0.1:43827", "TCP listen address")
	token := flag.String("token", os.Getenv("AURORA_AGENT_TOKEN"), "shared authentication token (defaults to AURORA_AGENT_TOKEN)")
	sunshineState := flag.String("sunshine-state", os.Getenv("AURORA_SUNSHINE_STATE_FILE"), "path to Sunshine sunshine_state.json for paired client certificate auth")
	trustLoopback := flag.Bool("trust-loopback", false, "trust connections originating from 127.0.0.1/::1 (e.g. WhoIs-verified AuroraTailnet)")
	shareDir := flag.String("share-dir", "", "shared directory (defaults to ~/Downloads/AuroraShare)")
	flag.Parse()
	if flag.NArg() != 0 {
		return fmt.Errorf("unexpected positional arguments")
	}
	server, err := agent.NewServer(agent.Config{
		ListenAddr:        *listen,
		AuthToken:         *token,
		SunshineStateFile: *sunshineState,
		TrustLoopback:     *trustLoopback,
		ShareRootDir:      *shareDir,
	})
	if err != nil {
		return err
	}
	defer server.Close()
	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer stop()
	finished := make(chan error, 1)
	go func() { finished <- server.ListenAndServe() }()
	select {
	case err := <-finished:
		return err
	case <-ctx.Done():
		shutdown, cancel := context.WithTimeout(context.Background(), 10*time.Second)
		defer cancel()
		return server.Shutdown(shutdown)
	}
}

func main() {
	if err := run(); err != nil {
		fmt.Fprintln(os.Stderr, "aurora-agent:", err)
		os.Exit(1)
	}
}
