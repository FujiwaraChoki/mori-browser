package main

import (
	"encoding/base64"
	"encoding/hex"
	"encoding/json"
	"errors"
	"net"
	"net/http"
	"regexp"
	"strconv"
	"strings"
	"time"
)

const (
	maxBody       = 32 << 20
	maxBatch      = 1000
	maxRecordData = 1 << 20
	defaultLimit  = 500
	maxLimit      = 1000
	maxWait       = 60 * time.Second
	versionFormat = `^[0-9]{13}-[0-9a-f]{4}-[0-9a-f]{8,32}$`
)

var (
	tailnetV4 = mustCIDR("100.64.0.0/10")
	tailnetV6 = mustCIDR("fd7a:115c:a1e0::/48")
	idRe      = regexp.MustCompile(`^[0-9a-f]{16,64}$`)
	nameRe    = regexp.MustCompile(`^[a-z][a-z0-9_]{0,31}$`)
	versionRe = regexp.MustCompile(versionFormat)
)

func mustCIDR(s string) *net.IPNet {
	_, n, err := net.ParseCIDR(s)
	if err != nil {
		panic(err)
	}
	return n
}

// Tailscale addresses, and loopback for "tailscale serve" in front of it.
func allowedPeer(ip net.IP) bool {
	return ip.IsLoopback() || tailnetV4.Contains(ip) || tailnetV6.Contains(ip)
}

type handler struct {
	store *Store
	mux   *http.ServeMux
}

func NewHandler(store *Store) http.Handler {
	h := &handler{store: store, mux: http.NewServeMux()}
	h.mux.HandleFunc("GET /v1/status", h.status)
	h.mux.HandleFunc("POST /v1/claim", h.claim)
	h.mux.HandleFunc("GET /v1/changes", h.authed(h.getChanges))
	h.mux.HandleFunc("POST /v1/changes", h.authed(h.postChanges))
	return h
}

func (h *handler) ServeHTTP(w http.ResponseWriter, r *http.Request) {
	host, _, err := net.SplitHostPort(r.RemoteAddr)
	ip := net.ParseIP(host)
	if err != nil || ip == nil || !allowedPeer(ip) {
		writeError(w, http.StatusForbidden, "only reachable over Tailscale")
		return
	}
	r.Body = http.MaxBytesReader(w, r.Body, maxBody)
	w.Header().Set("Cache-Control", "no-store")
	h.mux.ServeHTTP(w, r)
}

func writeJSON(w http.ResponseWriter, status int, v any) {
	w.Header().Set("Content-Type", "application/json")
	w.WriteHeader(status)
	json.NewEncoder(w).Encode(v)
}

func writeError(w http.ResponseWriter, status int, message string) {
	writeJSON(w, status, map[string]string{"error": message})
}

func (h *handler) authed(next http.HandlerFunc) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		token, ok := strings.CutPrefix(r.Header.Get("Authorization"), "Bearer ")
		if !ok || !h.store.Authorized(token) {
			// Without a claimed key there is nothing to read yet either.
			if !h.store.Claimed() {
				writeError(w, http.StatusConflict, "not set up")
				return
			}
			time.Sleep(500 * time.Millisecond)
			writeError(w, http.StatusUnauthorized, "wrong sync key")
			return
		}
		next(w, r)
	}
}

func (h *handler) status(w http.ResponseWriter, r *http.Request) {
	writeJSON(w, http.StatusOK, map[string]any{"service": "mori-sync", "version": 1, "claimed": h.store.Claimed()})
}

func (h *handler) claim(w http.ResponseWriter, r *http.Request) {
	var req struct {
		SetupCode   string `json:"setup_code"`
		TokenSHA256 string `json:"token_sha256"`
	}
	if err := json.NewDecoder(r.Body).Decode(&req); err != nil {
		writeError(w, http.StatusBadRequest, "bad request")
		return
	}
	hash, err := hex.DecodeString(req.TokenSHA256)
	if err != nil || len(hash) != 32 {
		writeError(w, http.StatusBadRequest, "bad token_sha256")
		return
	}
	switch err := h.store.Claim(req.SetupCode, hash); {
	case err == nil:
		writeJSON(w, http.StatusOK, map[string]any{"claimed": true})
	case errors.Is(err, errClaimed):
		writeError(w, http.StatusConflict, err.Error())
	case errors.Is(err, errBadCode):
		time.Sleep(time.Second)
		writeError(w, http.StatusForbidden, err.Error())
	case errors.Is(err, errLockedOut):
		writeError(w, http.StatusTooManyRequests, err.Error())
	default:
		writeError(w, http.StatusInternalServerError, "could not save")
	}
}

type changesResponse struct {
	Seq     int64    `json:"seq"`
	More    bool     `json:"more"`
	Records []Record `json:"records"`
}

func (h *handler) getChanges(w http.ResponseWriter, r *http.Request) {
	q := r.URL.Query()
	since, err := strconv.ParseInt(q.Get("since"), 10, 64)
	if q.Get("since") == "" {
		since, err = 0, nil
	}
	if err != nil || since < 0 {
		writeError(w, http.StatusBadRequest, "bad since")
		return
	}
	limit := defaultLimit
	if s := q.Get("limit"); s != "" {
		if limit, err = strconv.Atoi(s); err != nil || limit < 1 || limit > maxLimit {
			writeError(w, http.StatusBadRequest, "bad limit")
			return
		}
	}
	var wait time.Duration
	if s := q.Get("wait"); s != "" {
		secs, err := strconv.Atoi(s)
		if err != nil || secs < 0 {
			writeError(w, http.StatusBadRequest, "bad wait")
			return
		}
		wait = min(time.Duration(secs)*time.Second, maxWait)
	}
	// Long poll: with nothing new, wait for a write or the deadline.
	changed := h.store.Wait()
	records, next, more := h.store.Changes(since, limit)
	if len(records) == 0 && wait > 0 {
		timer := time.NewTimer(wait)
		select {
		case <-changed:
		case <-timer.C:
		case <-r.Context().Done():
			timer.Stop()
			return
		}
		timer.Stop()
		records, next, more = h.store.Changes(since, limit)
	}
	if records == nil {
		records = []Record{}
	}
	writeJSON(w, http.StatusOK, changesResponse{Seq: next, More: more, Records: records})
}

func (h *handler) postChanges(w http.ResponseWriter, r *http.Request) {
	var req struct {
		Records []Record `json:"records"`
	}
	if err := json.NewDecoder(r.Body).Decode(&req); err != nil {
		writeError(w, http.StatusBadRequest, "bad request")
		return
	}
	if len(req.Records) > maxBatch {
		writeError(w, http.StatusRequestEntityTooLarge, "too many records")
		return
	}
	for i := range req.Records {
		rec := &req.Records[i]
		rec.Seq = 0
		if !nameRe.MatchString(rec.Collection) || !idRe.MatchString(rec.ID) ||
			!versionRe.MatchString(rec.Version) {
			writeError(w, http.StatusBadRequest, "bad record")
			return
		}
		if !rec.Deleted {
			data, err := base64.StdEncoding.DecodeString(rec.Data)
			if err != nil || len(data) == 0 || len(data) > maxRecordData {
				writeError(w, http.StatusBadRequest, "bad record data")
				return
			}
		}
	}
	seq, stale, err := h.store.Put(req.Records)
	if err != nil {
		writeError(w, http.StatusInternalServerError, "could not save")
		return
	}
	if stale == nil {
		stale = []Record{}
	}
	writeJSON(w, http.StatusOK, map[string]any{"seq": seq, "stale": stale})
}
