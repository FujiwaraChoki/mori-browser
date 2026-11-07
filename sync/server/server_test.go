package main

import (
	"bytes"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

const token = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"

func tokenHash() string {
	h := sha256.Sum256([]byte(token))
	return hex.EncodeToString(h[:])
}

type client struct {
	t      *testing.T
	h      http.Handler
	remote string
	auth   string
}

func newClient(t *testing.T, store *Store) *client {
	return &client{t: t, h: NewHandler(store), remote: "100.101.102.103:4000", auth: token}
}

func (c *client) do(method, path string, body any) (int, map[string]any) {
	c.t.Helper()
	var buf bytes.Buffer
	if body != nil {
		json.NewEncoder(&buf).Encode(body)
	}
	req := httptest.NewRequest(method, path, &buf)
	req.RemoteAddr = c.remote
	if c.auth != "" {
		req.Header.Set("Authorization", "Bearer "+c.auth)
	}
	rec := httptest.NewRecorder()
	c.h.ServeHTTP(rec, req)
	var out map[string]any
	json.Unmarshal(rec.Body.Bytes(), &out)
	return rec.Code, out
}

func openStore(t *testing.T) (*Store, string) {
	dir := t.TempDir()
	s, err := OpenStore(dir)
	if err != nil {
		t.Fatal(err)
	}
	return s, dir
}

func claim(t *testing.T, c *client, s *Store) {
	t.Helper()
	code, out := c.do("POST", "/v1/claim", map[string]string{"setup_code": s.SetupCode(), "token_sha256": tokenHash()})
	if code != 200 {
		t.Fatalf("claim: %d %v", code, out)
	}
}

func rec(id, version, data string) map[string]any {
	return map[string]any{"collection": "boosts", "id": id, "version": version, "data": data}
}

const (
	idA = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
	idB = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"
	v1  = "1700000000000-0000-00000000000000aa"
	v2  = "1700000000001-0000-00000000000000aa"
	v3  = "1700000000002-0000-00000000000000bb"
)

func TestSetupCodeClaimsOnce(t *testing.T) {
	s, dir := openStore(t)
	c := newClient(t, s)
	if _, err := os.Stat(filepath.Join(dir, "setup-code")); err != nil {
		t.Fatal("setup code file missing")
	}
	code, _ := c.do("GET", "/v1/changes", nil)
	if code != http.StatusConflict {
		t.Fatalf("unclaimed server answered %d", code)
	}
	code, _ = c.do("POST", "/v1/claim", map[string]string{"setup_code": "WRONG-CODE", "token_sha256": tokenHash()})
	if code != http.StatusForbidden {
		t.Fatalf("wrong code: %d", code)
	}
	setup := strings.ToLower(s.SetupCode())
	code, _ = c.do("POST", "/v1/claim", map[string]string{"setup_code": setup, "token_sha256": tokenHash()})
	if code != 200 {
		t.Fatalf("claim with lowercased code: %d", code)
	}
	if _, err := os.Stat(filepath.Join(dir, "setup-code")); !os.IsNotExist(err) {
		t.Fatal("setup code file left behind")
	}
	code, _ = c.do("POST", "/v1/claim", map[string]string{"setup_code": setup, "token_sha256": tokenHash()})
	if code != http.StatusConflict {
		t.Fatalf("second claim: %d", code)
	}
	// The claim survives a restart, and no new setup code appears.
	s2, err := OpenStore(dir)
	if err != nil {
		t.Fatal(err)
	}
	if !s2.Claimed() || s2.SetupCode() != "" {
		t.Fatal("claim not persisted")
	}
}

func TestLockOutAfterWrongCodes(t *testing.T) {
	s, _ := openStore(t)
	for i := 0; i < maxFailedClaim; i++ {
		if err := s.Claim("nope", make([]byte, 32)); err != errBadCode {
			t.Fatal(err)
		}
	}
	if err := s.Claim(s.SetupCode(), make([]byte, 32)); err != errLockedOut {
		t.Fatalf("right code after lockout: %v", err)
	}
}

func TestOnlyTailscalePeers(t *testing.T) {
	s, _ := openStore(t)
	c := newClient(t, s)
	for _, remote := range []string{"192.168.1.5:1", "8.8.8.8:1", "[2001:db8::1]:1", "10.0.0.1:1"} {
		c.remote = remote
		if code, _ := c.do("GET", "/v1/status", nil); code != http.StatusForbidden {
			t.Errorf("%s: %d", remote, code)
		}
	}
	for _, remote := range []string{"100.64.0.1:1", "100.127.255.254:1", "127.0.0.1:1", "[fd7a:115c:a1e0::1]:1", "[::1]:1"} {
		c.remote = remote
		if code, _ := c.do("GET", "/v1/status", nil); code != 200 {
			t.Errorf("%s: %d", remote, code)
		}
	}
	for _, addr := range []string{"0.0.0.0:8787", "192.168.1.5:8787", ":8787", "[::]:8787"} {
		if checkListenAddress(addr) == nil {
			t.Errorf("would listen on %s", addr)
		}
	}
	for _, addr := range []string{"100.101.102.103:8787", "127.0.0.1:8787"} {
		if err := checkListenAddress(addr); err != nil {
			t.Errorf("%s: %v", addr, err)
		}
	}
}

func TestWrongTokenRejected(t *testing.T) {
	s, _ := openStore(t)
	c := newClient(t, s)
	claim(t, c, s)
	c.auth = strings.Repeat("f", 64)
	if code, _ := c.do("GET", "/v1/changes", nil); code != http.StatusUnauthorized {
		t.Fatalf("wrong token: %d", code)
	}
	c.auth = ""
	if code, _ := c.do("POST", "/v1/changes", map[string]any{"records": []any{rec(idA, v1, "eA==")}}); code != http.StatusUnauthorized {
		t.Fatalf("no token: %d", code)
	}
}

func TestLastWriterWinsAndChangesSince(t *testing.T) {
	s, dir := openStore(t)
	c := newClient(t, s)
	claim(t, c, s)
	code, out := c.do("POST", "/v1/changes", map[string]any{"records": []any{rec(idA, v2, "YQ=="), rec(idB, v1, "Yg==")}})
	if code != 200 || out["seq"].(float64) != 2 {
		t.Fatalf("put: %d %v", code, out)
	}
	// An older version loses and is reported stale.
	code, out = c.do("POST", "/v1/changes", map[string]any{"records": []any{rec(idA, v1, "eA==")}})
	if code != 200 || len(out["stale"].([]any)) != 1 {
		t.Fatalf("stale put: %d %v", code, out)
	}
	_, out = c.do("GET", "/v1/changes?since=0", nil)
	records := out["records"].([]any)
	if len(records) != 2 || records[0].(map[string]any)["data"] != "YQ==" {
		t.Fatalf("changes: %v", out)
	}
	// A deletion is a newer version without data.
	del := map[string]any{"collection": "boosts", "id": idA, "version": v3, "deleted": true, "data": "ignored"}
	c.do("POST", "/v1/changes", map[string]any{"records": []any{del}})
	_, out = c.do("GET", "/v1/changes?since=2", nil)
	records = out["records"].([]any)
	if len(records) != 1 || records[0].(map[string]any)["deleted"] != true || records[0].(map[string]any)["data"] != nil {
		t.Fatalf("after delete: %v", out)
	}
	if out["seq"].(float64) != 3 {
		t.Fatalf("seq: %v", out["seq"])
	}
	// Paging.
	_, out = c.do("GET", "/v1/changes?since=0&limit=1", nil)
	if out["more"] != true || out["seq"].(float64) != 2 {
		t.Fatalf("page: %v", out)
	}
	// Everything survives a restart.
	s2, err := OpenStore(dir)
	if err != nil {
		t.Fatal(err)
	}
	if got, next, _ := s2.Changes(0, 10); len(got) != 2 || next != 3 {
		t.Fatalf("reloaded: %v %d", got, next)
	}
}

func TestRejectsMalformedRecords(t *testing.T) {
	s, _ := openStore(t)
	c := newClient(t, s)
	claim(t, c, s)
	bad := []map[string]any{
		{"collection": "Boosts", "id": idA, "version": v1, "data": "YQ=="},
		{"collection": "boosts", "id": "not-hex", "version": v1, "data": "YQ=="},
		{"collection": "boosts", "id": idA, "version": "yesterday", "data": "YQ=="},
		{"collection": "boosts", "id": idA, "version": v1, "data": "%%%"},
		{"collection": "boosts", "id": idA, "version": v1},
	}
	for _, r := range bad {
		if code, _ := c.do("POST", "/v1/changes", map[string]any{"records": []any{r}}); code != http.StatusBadRequest {
			t.Errorf("%v: %d", r, code)
		}
	}
	if got, _, _ := s.Changes(0, 10); len(got) != 0 {
		t.Fatal("a malformed batch was partly stored")
	}
}

func TestLongPollWakesOnWrite(t *testing.T) {
	s, _ := openStore(t)
	c := newClient(t, s)
	claim(t, c, s)
	done := make(chan map[string]any)
	go func() {
		_, out := c.do("GET", "/v1/changes?since=0&wait=10", nil)
		done <- out
	}()
	time.Sleep(100 * time.Millisecond)
	start := time.Now()
	writer := newClient(t, s)
	writer.do("POST", "/v1/changes", map[string]any{"records": []any{rec(idA, v1, "YQ==")}})
	select {
	case out := <-done:
		if len(out["records"].([]any)) != 1 {
			t.Fatalf("woke without the record: %v", out)
		}
		if time.Since(start) > 2*time.Second {
			t.Fatal("long poll woke late")
		}
	case <-time.After(5 * time.Second):
		t.Fatal("long poll did not wake")
	}
}

func TestResetMovesDataAside(t *testing.T) {
	s, dir := openStore(t)
	c := newClient(t, s)
	claim(t, c, s)
	aside, err := Reset(dir)
	if err != nil || aside == "" {
		t.Fatal(err)
	}
	if _, err := os.Stat(aside); err != nil {
		t.Fatal("old data not kept")
	}
	s2, err := OpenStore(dir)
	if err != nil || s2.Claimed() || s2.SetupCode() == "" {
		t.Fatal("reset store should want a new setup code")
	}
}
