// mori-sync: Mori's sync server for one person, reachable only over Tailscale.
//
// It stores records that Mori encrypts before sending, so it never sees
// bookmarks, boosts or settings. See docs/SYNC.md.
//
//	mori-sync serve -data /var/lib/mori-sync -listen 100.x.y.z:8787
//	mori-sync reset -data /var/lib/mori-sync
package main

import (
	"errors"
	"flag"
	"fmt"
	"log"
	"net"
	"net/http"
	"os"
	"time"
)

func usage() {
	fmt.Fprintf(os.Stderr, `usage:
  mori-sync serve -data DIR -listen ADDR   run the server
  mori-sync reset -data DIR                forget the paired key and all data
                                           (moved aside, not deleted)

ADDR must be this machine's Tailscale address (tailscale ip -4) or a loopback
address behind "tailscale serve".
`)
	os.Exit(2)
}

func main() {
	if len(os.Args) < 2 {
		usage()
	}
	switch os.Args[1] {
	case "serve":
		serve(os.Args[2:])
	case "reset":
		reset(os.Args[2:])
	default:
		usage()
	}
}

func serve(args []string) {
	fs := flag.NewFlagSet("serve", flag.ExitOnError)
	dir := fs.String("data", "", "data directory")
	listen := fs.String("listen", "", "Tailscale or loopback address and port")
	fs.Parse(args)
	if *dir == "" || *listen == "" {
		usage()
	}
	if err := checkListenAddress(*listen); err != nil {
		log.Fatal(err)
	}
	store, err := OpenStore(*dir)
	if err != nil {
		log.Fatal(err)
	}
	if code := store.SetupCode(); code != "" {
		log.Printf("not set up yet; setup code: %s (also in %s)", code, store.setupCodePath())
	}
	srv := &http.Server{
		Addr:              *listen,
		Handler:           NewHandler(store),
		ReadHeaderTimeout: 10 * time.Second,
		IdleTimeout:       2 * time.Minute,
	}
	log.Printf("listening on %s", *listen)
	if err := srv.ListenAndServe(); err != nil && !errors.Is(err, http.ErrServerClosed) {
		log.Fatal(err)
	}
}

func reset(args []string) {
	fs := flag.NewFlagSet("reset", flag.ExitOnError)
	dir := fs.String("data", "", "data directory")
	fs.Parse(args)
	if *dir == "" {
		usage()
	}
	aside, err := Reset(*dir)
	if err != nil {
		log.Fatal(err)
	}
	if aside == "" {
		fmt.Println("nothing to reset")
		return
	}
	fmt.Printf("moved the old data to %s; restart the server for a new setup code\n", aside)
}

func checkListenAddress(addr string) error {
	host, _, err := net.SplitHostPort(addr)
	if err != nil {
		return err
	}
	ip := net.ParseIP(host)
	if ip == nil {
		return fmt.Errorf("-listen needs an IP address, not %q", host)
	}
	if !allowedPeer(ip) {
		return fmt.Errorf("refusing to listen on %s: use the Tailscale address (tailscale ip -4) or a loopback address", ip)
	}
	return nil
}
