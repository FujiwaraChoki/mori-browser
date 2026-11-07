"""Mori Sync between two devices: two isolated browsers and a local mori-sync server.

The server is built from sync/server and listens on 127.0.0.1 (loopback stands in for the tailnet).
Both profiles get the same sync key the way a script would provide it (a plain "sync_key" in
"Mori Sync.json", which Mori moves into the keyring at once).
"""
from __future__ import annotations

import base64
import hashlib
import hmac
import json
import secrets
import shutil
import socket
import subprocess
import urllib.request
from pathlib import Path

from driver import REPO, Browser, Skip, expect, require, safe_env, tags

SERVER_SRC = REPO / "sync" / "server"


def _hkdf(key: bytes, info: bytes) -> bytes:
    prk = hmac.new(b"mori-sync v1", key, hashlib.sha256).digest()
    return hmac.new(prk, info + b"\x01", hashlib.sha256).digest()


def _format_key(key: bytes) -> str:
    plain = base64.b32encode(key).decode().rstrip("=")
    return "-".join(plain[i:i + 4] for i in range(0, len(plain), 4))


def _free_port() -> int:
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


class SyncServer:
    def __init__(self, hl: Path):
        if not shutil.which("go"):
            raise Skip("go is not installed")
        self.dir = hl / "sync-server"
        self.dir.mkdir(parents=True, exist_ok=True)
        binary = self.dir / "mori-sync"
        subprocess.run(["go", "build", "-o", str(binary), "."], cwd=SERVER_SRC, check=True,
                       env=safe_env(), capture_output=True, timeout=300)
        self.port = _free_port()
        self.url = f"http://127.0.0.1:{self.port}/"
        self.log = open(self.dir / "server.log", "w")
        self.proc = subprocess.Popen(
            [str(binary), "serve", "-data", str(self.dir / "data"),
             "-listen", f"127.0.0.1:{self.port}"],
            stdout=self.log, stderr=subprocess.STDOUT, env=safe_env())
        require(lambda: self.status() is not None, 20, "mori-sync did not start")
        self.token = ""

    def request(self, method, path, body=None, token=None):
        data = json.dumps(body).encode() if body is not None else None
        req = urllib.request.Request(self.url + path, data=data, method=method)
        req.add_header("Content-Type", "application/json")
        if token:
            req.add_header("Authorization", "Bearer " + token)
        # No proxy, whatever the environment says.
        opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
        with opener.open(req, timeout=10) as response:
            return json.loads(response.read())

    def status(self):
        try:
            return self.request("GET", "v1/status")
        except OSError:
            return None

    def claim(self, key: bytes):
        self.token = _hkdf(key, b"server token").hex()
        code = (self.dir / "data" / "setup-code").read_text().strip()
        token_hash = hashlib.sha256(self.token.encode()).hexdigest()
        assert self.request("POST", "v1/claim", {"setup_code": code, "token_sha256": token_hash})["claimed"]

    def records(self) -> list[dict]:
        return self.request("GET", "v1/changes?since=0&limit=1000", token=self.token)["records"]

    def collections(self) -> set[str]:
        return {r["collection"] for r in self.records() if not r.get("deleted")}

    def stop(self):
        if self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(10)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait(10)
        self.log.close()


def _configure(browser: Browser, server: SyncServer, key: bytes, files: dict | None = None):
    profile = browser.default_profile
    profile.mkdir(parents=True, exist_ok=True)
    (profile / "Mori Sync.json").write_text(json.dumps({
        "server": server.url, "device": secrets.token_hex(8), "sync_key": _format_key(key)}))
    for name, value in (files or {}).items():
        (profile / name).write_text(json.dumps(value))


def _read_json(path: Path):
    try:
        return json.loads(path.read_text())
    except (OSError, ValueError):
        return None


def _bookmark_urls(browser: Browser) -> set[str]:
    data = _read_json(browser.default_profile / "Bookmarks") or {}
    urls = set()

    def walk(node):
        if node.get("type") == "url":
            urls.add(node.get("url"))
        for child in node.get("children", []):
            walk(child)
    for root in data.get("roots", {}).values():
        if isinstance(root, dict):
            walk(root)
    return urls


@tags("sync")
def test_two_devices_sync_boosts_theme_and_bookmarks(b):
    server = SyncServer(b.hl)
    peer = None
    try:
        key = secrets.token_bytes(32)
        server.claim(key)
        boost = {"host": "sync.test", "css": "body { color: red }", "js": "", "zapped": [".ad"],
                 "enabled": True}
        _configure(b, server, key, {
            "Mori Boosts.json": [boost],
            "Mori Theme.json": {"colors": ["#1F9488", "#2F78A8"]},
        })
        page = b.fixture.page("synced", "33cc33")
        b.start(page)
        require(lambda: b.wait_tab_urls([page]), 20, "setup: tab did not appear")

        # Device A's first sync sends what it has.
        expect(lambda: {"boosts", "theme", "settings"} <= server.collections(), 30,
               "device A did not upload")
        assert not any("sync.test" in json.dumps(r) for r in server.records()), \
            "the server can read a boost's site"
        expect(lambda: "key" in (_read_json(b.default_profile / "Mori Sync.json") or {}), 10,
               "the sync key was not stored encrypted")
        state = _read_json(b.default_profile / "Mori Sync.json")
        assert "sync_key" not in state, "the plain sync key stayed on disk"
        assert _format_key(key) not in json.dumps(state), "the sync key is on disk in plain text"

        # Device B joins and gets it.
        peer = Browser(b.name + "-peer", _free_port(), b.root)
        _configure(peer, server, key)
        peer.start(page)
        require(lambda: peer.wait_tab_urls([page]), 20, "setup: peer tab did not appear")
        expect(lambda: [x.get("host") for x in _read_json(peer.default_profile / "Mori Boosts.json")
                        or []] == ["sync.test"], 30, "the boost did not reach device B")
        got = next(x for x in _read_json(peer.default_profile / "Mori Boosts.json"))
        assert got["css"] == boost["css"] and got["zapped"] == [".ad"], got
        expect(lambda: (_read_json(peer.default_profile / "Mori Theme.json") or {}).get("colors")
               == ["#1F9488", "#2F78A8"], 30, "the theme did not reach device B")

        # Live: a bookmark made on B shows up on A while both run, and so does its removal.
        peer.keys("ctrl+d")
        expect(lambda: page in _bookmark_urls(peer), 15, "setup check: B did not bookmark")
        expect(lambda: page in _bookmark_urls(b), 30, "B's bookmark did not reach A")
        peer.keys("ctrl+d")
        expect(lambda: page not in _bookmark_urls(peer), 15, "setup check: B kept the bookmark")
        expect(lambda: page not in _bookmark_urls(b), 30, "B's removal did not reach A")

        # And back: a bookmark from A reaches B.
        b.keys("ctrl+d")
        expect(lambda: page in _bookmark_urls(peer), 30, "A's bookmark did not reach B")

        peer.check()
    finally:
        if peer:
            peer.teardown()
            assert not peer.crashes, f"device B crashed: {peer.crashes}"
            assert not peer.violations, f"device B reached the desktop: {peer.violations}"
        server.stop()


_ROOT_UUIDS = {"bookmark_bar": "0bc5d13f-2cba-5d74-951f-3f233fe6c908",
               "other": "82b081ec-3dd3-529c-8475-ab6c344590dd",
               "synced": "4cf2e351-0e85-532b-bb37-df045d8f8d0f"}


def _bookmarks_file(roots: dict) -> dict:
    """A Chromium "Bookmarks" file from {root: [("title", "url") | ("title", [children])]}."""
    counter = iter(range(10, 10000))

    def node(item):
        title, body = item
        base = {"id": str(next(counter)), "guid": secrets.token_hex(16), "name": title,
                "date_added": "13300000000000000"}
        base["guid"] = "-".join([base["guid"][:8], base["guid"][8:12], "4" + base["guid"][13:16],
                                 "8" + base["guid"][17:20], base["guid"][20:32]])
        if isinstance(body, list):
            return {**base, "type": "folder", "children": [node(c) for c in body]}
        return {**base, "type": "url", "url": body}

    ids = {"bookmark_bar": "1", "other": "2", "synced": "3"}
    return {"version": 1, "roots": {
        name: {"id": ids[name], "guid": _ROOT_UUIDS[name], "name": name, "type": "folder",
               "date_added": "13300000000000000", "children": [node(c) for c in roots.get(name, [])]}
        for name in ids}}


def _tree(browser: Browser) -> dict | None:
    """{root: [("title", "url") | ("title", [...])]} as the profile saved it."""
    data = _read_json(browser.default_profile / "Bookmarks")
    if not data:
        return None

    def shape(node):
        if node.get("type") == "folder":
            return (node["name"], [shape(c) for c in node.get("children", [])])
        return (node["name"], node["url"])
    return {name: [shape(c) for c in data["roots"][name].get("children", [])]
            for name in ("bookmark_bar", "other")}


@tags("sync")
def test_first_sync_merges_bookmarks_without_duplicates_and_keeps_order(b):
    """Two devices that already share bookmarks (both imported them) end up with one copy, in
    the order of the device that synced first, plus what only the second one had."""
    server = SyncServer(b.hl)
    peer = None
    try:
        key = secrets.token_bytes(32)
        server.claim(key)
        work = ("Work", [("Ex", "https://x.test/"), ("Why", "https://y.test/")])
        zed = ("Zed", "https://z.test/")
        _configure(b, server, key, {"Bookmarks": _bookmarks_file({"bookmark_bar": [work, zed]})})
        page = b.fixture.page("merge", "33cc33")
        b.start(page)
        require(lambda: b.wait_tab_urls([page]), 20, "setup: tab did not appear")
        expect(lambda: sum(r["collection"] == "bookmarks" for r in server.records()) == 4, 30,
               "device A did not upload its four bookmarks")

        peer = Browser(b.name + "-peer", _free_port(), b.root)
        _configure(peer, server, key, {"Bookmarks": _bookmarks_file({
            "bookmark_bar": [zed, ("Work", [("Ex", "https://x.test/")])],
            "other": [("Double-u", "https://w.test/")]})})
        peer.start(page)
        require(lambda: peer.wait_tab_urls([page]), 20, "setup: peer tab did not appear")

        want = {"bookmark_bar": [work, zed], "other": [("Double-u", "https://w.test/")]}
        expect(lambda: _tree(peer) == want, 30, f"device B's bookmarks: {_tree(peer)}")
        expect(lambda: _tree(b) == want, 30, f"device A's bookmarks: {_tree(b)}")
        # Settled: five bookmarks on the server, none of them duplicates.
        live = [r for r in server.records() if r["collection"] == "bookmarks" and not r.get("deleted")]
        assert len(live) == 5, f"{len(live)} live bookmark records"
        peer.check()
    finally:
        if peer:
            peer.teardown()
            assert not peer.crashes, f"device B crashed: {peer.crashes}"
            assert not peer.violations, f"device B reached the desktop: {peer.violations}"
        server.stop()
