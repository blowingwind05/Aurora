package main

import (
	"context"
	"errors"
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
	exitWithParent := flag.Bool("exit-with-parent", false, "stop when the launching process exits")
	flag.Parse()
	if flag.NArg() != 0 {
		return fmt.Errorf("unexpected positional arguments")
	}
	parent := os.Getppid()
	if *exitWithParent && parent <= 1 {
		return nil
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
	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer stop()
	if *exitWithParent {
		go watchParent(ctx, parent, stop)
	}
	finished := make(chan error, 1)
	go func() { finished <- server.ListenAndServe() }()
	var serveErr error
	select {
	case serveErr = <-finished:
	case <-ctx.Done():
	}
	shutdown, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	return errors.Join(serveErr, server.Shutdown(shutdown))
}

func watchParent(ctx context.Context, parent int, stop context.CancelFunc) {
	ticker := time.NewTicker(200 * time.Millisecond)
	defer ticker.Stop()
	for {
		select {
		case <-ctx.Done():
			return
		case <-ticker.C:
			if os.Getppid() != parent {
				stop()
				return
			}
		}
	}
}

func main() {
	if err := run(); err != nil {
		fmt.Fprintln(os.Stderr, "aurora-agent:", err)
		os.Exit(1)
	}
}
