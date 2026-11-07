package main

import (
	"crypto/rand"
	"crypto/sha256"
	"crypto/subtle"
	"encoding/base32"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"sort"
	"strings"
	"sync"
	"time"
)

// Record is one encrypted item. The server sees only the collection name, an
// opaque id (an HMAC of the real one), the version used for last-writer-wins,
// and ciphertext.
type Record struct {
	Collection string `json:"collection"`
	ID         string `json:"id"`
	// Hybrid logical clock, fixed width, so string order is time order.
	Version string `json:"version"`
	Deleted bool   `json:"deleted,omitempty"`
	// Base64 AES-256-GCM ciphertext. Empty for a deletion.
	Data string `json:"data,omitempty"`
	// Assigned by the server: the order clients read changes in.
	Seq int64 `json:"seq"`
}

type storeFile struct {
	TokenSHA256 string    `json:"token_sha256,omitempty"`
	Seq         int64     `json:"seq"`
	Records     []*Record `json:"records"`
}

// Store keeps every record in memory and rewrites one JSON file atomically
// after each change. A single person's browser data is small.
type Store struct {
	dir string

	mu          sync.Mutex
	tokenSHA256 []byte
	seq         int64
	records     map[string]*Record
	// Closed and replaced on every write, to wake long polls.
	changed   chan struct{}
	setupCode string
	// Failed setup attempts, to slow down guessing.
	failedClaims int
}

func key(collection, id string) string { return collection + "\x00" + id }

func OpenStore(dir string) (*Store, error) {
	if err := os.MkdirAll(dir, 0o700); err != nil {
		return nil, err
	}
	s := &Store{dir: dir, records: map[string]*Record{}, changed: make(chan struct{})}
	data, err := os.ReadFile(s.path())
	switch {
	case errors.Is(err, os.ErrNotExist):
	case err != nil:
		return nil, err
	default:
		var f storeFile
		if err := json.Unmarshal(data, &f); err != nil {
			return nil, fmt.Errorf("%s: %w", s.path(), err)
		}
		if f.TokenSHA256 != "" {
			s.tokenSHA256, err = hex.DecodeString(f.TokenSHA256)
			if err != nil || len(s.tokenSHA256) != sha256.Size {
				return nil, fmt.Errorf("%s: bad token_sha256", s.path())
			}
		}
		s.seq = f.Seq
		for _, r := range f.Records {
			s.records[key(r.Collection, r.ID)] = r
		}
	}
	if s.tokenSHA256 == nil {
		if err := s.newSetupCode(); err != nil {
			return nil, err
		}
	}
	return s, nil
}

func (s *Store) path() string          { return filepath.Join(s.dir, "store.json") }
func (s *Store) setupCodePath() string { return filepath.Join(s.dir, "setup-code") }

// A one-time code that lets the first device claim the server. It is printed
// at startup and kept in the data directory, readable only by its owner.
func (s *Store) newSetupCode() error {
	raw := make([]byte, 10)
	if _, err := rand.Read(raw); err != nil {
		return err
	}
	code := base32.StdEncoding.WithPadding(base32.NoPadding).EncodeToString(raw)
	code = code[:4] + "-" + code[4:8] + "-" + code[8:12] + "-" + code[12:16]
	if err := os.WriteFile(s.setupCodePath(), []byte(code+"\n"), 0o600); err != nil {
		return err
	}
	s.setupCode = code
	return nil
}

// SetupCode is the code to claim the server with, or "" once claimed.
func (s *Store) SetupCode() string {
	s.mu.Lock()
	defer s.mu.Unlock()
	return s.setupCode
}

func (s *Store) Claimed() bool {
	s.mu.Lock()
	defer s.mu.Unlock()
	return s.tokenSHA256 != nil
}

func normalizeCode(code string) string {
	code = strings.ToUpper(strings.TrimSpace(code))
	return strings.NewReplacer("-", "", " ", "").Replace(code)
}

var (
	errClaimed     = errors.New("already set up")
	errBadCode     = errors.New("wrong setup code")
	errLockedOut   = errors.New("too many wrong setup codes; restart the server for a new one")
	maxFailedClaim = 10
)

// Claim stores the device's token hash if `code` is the setup code.
func (s *Store) Claim(code string, tokenSHA256 []byte) error {
	s.mu.Lock()
	defer s.mu.Unlock()
	if s.tokenSHA256 != nil {
		return errClaimed
	}
	if s.failedClaims >= maxFailedClaim {
		return errLockedOut
	}
	want := []byte(normalizeCode(s.setupCode))
	if subtle.ConstantTimeCompare([]byte(normalizeCode(code)), want) != 1 {
		s.failedClaims++
		return errBadCode
	}
	s.tokenSHA256 = tokenSHA256
	if err := s.saveLocked(); err != nil {
		s.tokenSHA256 = nil
		return err
	}
	s.setupCode = ""
	os.Remove(s.setupCodePath())
	return nil
}

// Authorized reports whether `token` is the claimed device token.
func (s *Store) Authorized(token string) bool {
	s.mu.Lock()
	want := s.tokenSHA256
	s.mu.Unlock()
	if want == nil || token == "" {
		return false
	}
	got := sha256.Sum256([]byte(token))
	return subtle.ConstantTimeCompare(got[:], want) == 1
}

// Changes returns records written after `since`, oldest first, at most
// `limit`, and the sequence number to ask from next time.
func (s *Store) Changes(since int64, limit int) (records []Record, next int64, more bool) {
	s.mu.Lock()
	defer s.mu.Unlock()
	for _, r := range s.records {
		if r.Seq > since {
			records = append(records, *r)
		}
	}
	sort.Slice(records, func(i, j int) bool { return records[i].Seq < records[j].Seq })
	if len(records) > limit {
		records = records[:limit]
		return records, records[len(records)-1].Seq, true
	}
	return records, s.seq, false
}

// Wait returns a channel closed on the next write.
func (s *Store) Wait() <-chan struct{} {
	s.mu.Lock()
	defer s.mu.Unlock()
	return s.changed
}

// Put keeps each record whose version is newer than the stored one
// (last writer wins) and reports the ones that lost.
func (s *Store) Put(in []Record) (seq int64, stale []Record, err error) {
	s.mu.Lock()
	defer s.mu.Unlock()
	accepted := false
	before := s.seq
	var undo []*Record
	var undoKeys []string
	for _, r := range in {
		k := key(r.Collection, r.ID)
		old := s.records[k]
		if old != nil && old.Version >= r.Version {
			stale = append(stale, Record{Collection: r.Collection, ID: r.ID, Version: old.Version})
			continue
		}
		s.seq++
		r := r
		r.Seq = s.seq
		if r.Deleted {
			r.Data = ""
		}
		undo = append(undo, old)
		undoKeys = append(undoKeys, k)
		s.records[k] = &r
		accepted = true
	}
	if accepted {
		if err := s.saveLocked(); err != nil {
			for i := len(undoKeys) - 1; i >= 0; i-- {
				if undo[i] == nil {
					delete(s.records, undoKeys[i])
				} else {
					s.records[undoKeys[i]] = undo[i]
				}
			}
			s.seq = before
			return 0, nil, err
		}
		close(s.changed)
		s.changed = make(chan struct{})
	}
	return s.seq, stale, nil
}

func (s *Store) saveLocked() error {
	f := storeFile{Seq: s.seq, Records: make([]*Record, 0, len(s.records))}
	if s.tokenSHA256 != nil {
		f.TokenSHA256 = hex.EncodeToString(s.tokenSHA256)
	}
	for _, r := range s.records {
		f.Records = append(f.Records, r)
	}
	sort.Slice(f.Records, func(i, j int) bool { return f.Records[i].Seq < f.Records[j].Seq })
	data, err := json.Marshal(&f)
	if err != nil {
		return err
	}
	tmp, err := os.CreateTemp(s.dir, ".store-*.json")
	if err != nil {
		return err
	}
	defer os.Remove(tmp.Name())
	if _, err := tmp.Write(data); err != nil {
		tmp.Close()
		return err
	}
	if err := tmp.Sync(); err != nil {
		tmp.Close()
		return err
	}
	if err := tmp.Close(); err != nil {
		return err
	}
	if err := os.Rename(tmp.Name(), s.path()); err != nil {
		return err
	}
	if d, err := os.Open(s.dir); err == nil {
		d.Sync()
		d.Close()
	}
	return nil
}

// Reset moves the store aside (nothing is deleted), so the next start asks
// for a new setup code.
func Reset(dir string) (string, error) {
	path := filepath.Join(dir, "store.json")
	if _, err := os.Stat(path); errors.Is(err, os.ErrNotExist) {
		return "", nil
	}
	aside := filepath.Join(dir, "store-"+time.Now().UTC().Format("20060102T150405Z")+".json")
	return aside, os.Rename(path, aside)
}
