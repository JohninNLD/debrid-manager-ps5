#!/usr/bin/env python3
"""Mock TorBox, Real-Debrid and Premiumize APIs plus a file server with HTTP Range support, for testing on the PC.

    mock_torbox.py [PORT]

API (same shapes as https://api.torbox.app/v1/api): user/me, {torrents,webdl,usenet}/mylist, .../requestdl.
The only accepted API key is "test-key-0000".
Real-Debrid (same shapes as https://api.real-debrid.com/rest/1.0) under /rest/1.0: user, torrents (paged, X-Total-Count),
torrents/info/<id>, downloads, unrestrict/link. Token "rd-test-token". Direct links /rdfile/<issued>/<size>/<name>
expire after RD["ttl"] seconds (403). /control?rd_ttl=N&rd_429=N sets the link lifetime and makes the next N API calls
answer 429; /control/stats gives counts of unrestrict calls per link.
Premiumize (same shapes as https://www.premiumize.me/api) under /api: account/info, folder/list, item/details,
transfer/list, transfer/directdl; its sign-in under /token. Tokens in PM_TOKENS (at first "pm-test-token").
Direct links /pmfile/<size>/<name>.

Signing in with a device code (the only way the app accepts a key):
  TorBox:      GET /v1/api/user/auth/device/start, POST /v1/api/user/auth/device/token (JSON body)
  Real-Debrid: GET /oauth/v2/device/code, GET /oauth/v2/device/credentials, POST /oauth/v2/token
  Premiumize:  POST /token (response_type=device_code, then grant_type=device_code)
A sign-in's polls answer "not yet" until /control?<tb|rd|pm>_signin=approved (then the key or the tokens are
handed out), =denied, =expired or =slow_down; /control?<tb|rd|pm>_signin_fail=1 makes asking for a code fail.
/control?tb_signin_evil=1 makes TorBox's "complete" address a foreign one carrying the device code (the app must
not show it). /control?rd_expire=1 invalidates every Real-Debrid access token (the app then refreshes);
/control?rd_deny_refresh=1 makes that refresh refused; /control?rd_unrestrict_down=N makes the next N
unrestrict calls fail with a 503.
/control/stats gives counts of calls per link, of refreshes and the app name TorBox was shown.
Update check: /repos/<owner>/<repo>/releases/latest answers tag RELEASE["tag"] (/control?release=vX.Y.Z sets it).
Files: /files/<size>[?norange=1][&drop=<bytes>][&rate=<bytes/s>] serve <size> bytes whose byte i is i % 251.
  norange: ignore Range headers;  drop: close each connection after that many bytes (tests resume);
  rate: throttle each connection;  maxconn: answer 429 beyond that many parallel connections.
"""
import json
import os
import re
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, unquote, urlparse

KEY = "test-key-0000"
PATTERN = bytes(i % 251 for i in range(251 * 4096))
MIB = 1024 * 1024
ACTIVE = {}
ACTIVE_LOCK = threading.Lock()
TB_REQUESTDL = {}
TOKEN_BYTES = {}
ONCE_200 = set()


def content(start, length):
    out = bytearray()
    pos = start
    while length > 0:
        off = pos % 251
        take = min(length, len(PATTERN) - off)
        out += PATTERN[off:off + take]
        pos += take
        length -= take
    return bytes(out)


def file_entry(fid, name, size):
    return {"id": fid, "md5": None, "hash": "h%d" % fid, "name": name, "size": size, "zipped": False,
            "s3_path": "x/" + name, "infected": False, "mimetype": "application/octet-stream",
            "short_name": name.split("/")[-1], "absolute_path": "/x/" + name, "opensubtitles_hash": None}


ITEMS = {
    "torrents": [
        {"id": 101, "hash": "abc", "name": "Big Buck Bunny (test)", "size": 60 * MIB + 3 * MIB, "active": False,
         "created_at": "2026-11-20T10:00:00Z", "download_state": "completed", "progress": 1, "download_speed": 0,
         "download_present": True, "download_finished": True, "cached": True,
         "files": [file_entry(0, "Big Buck Bunny (test)/movie.mkv", 60 * MIB),
                   file_entry(1, "Big Buck Bunny (test)/extras/poster.jpg", 3 * MIB)]},
        {"id": 102, "hash": "def", "name": "Still downloading", "size": 10 * MIB, "active": True,
         "created_at": "2026-11-21T10:00:00Z", "download_state": "downloading", "progress": 0.42,
         "download_present": False, "download_finished": False, "files": []},
        {"id": 103, "hash": "ghi", "name": "Stalled CDN rotate", "size": 20 * MIB, "active": False,
         "created_at": "2026-11-22T10:00:00Z", "download_state": "completed", "progress": 1, "download_speed": 0,
         "download_present": True, "download_finished": True, "cached": True,
         "files": [file_entry(0, "stalled-cdn.bin", 20 * MIB)]},
        {"id": 104, "hash": "jkl", "name": "HTTP 400 rotate", "size": 24 * MIB, "active": False,
         "created_at": "2026-11-23T10:00:00Z", "download_state": "completed", "progress": 1, "download_speed": 0,
         "download_present": True, "download_finished": True, "cached": True,
         "files": [file_entry(0, "http400-rotate.bin", 24 * MIB)]},
    ],
    "webdl": [
        {"id": 201, "name": "flaky-server.bin", "size": 40 * MIB, "created_at": "2026-11-22T10:00:00Z",
         "download_state": "completed", "progress": 1, "download_present": True, "download_finished": True,
         "files": [file_entry(5, "flaky-server.bin", 40 * MIB)]},
    ],
    "usenet": [],
}


RD_TOKEN = "rd-test-token"
RD = {"ttl": 600, "429": 0, "unrestrict": {}}
RDL = "https://real-debrid.com/d/"
# hoster link -> (file name, size, chunks, extra query for the direct link)
RD_LINKS = {
    RDL + "EPISODE1": ("e01.mkv", 20 * MIB, 4, ""),
    RDL + "SUBS1": ("e01.srt", 3 * MIB, 0, ""),
    RDL + "PACKED": ("Packed.rar", 5 * MIB, 0, ""),
    RDL + "SLOW": ("slow-rd.bin", 40 * MIB, 0, "?rate=1000000"),
    RDL + "HIST": ("history.iso", 9 * MIB, 0, ""),
}


def rd_torrent(i, name, status, files, links, progress=100):
    sel = sum(f["bytes"] for f in files if f["selected"])
    return {"id": "RDT%d" % i, "filename": name, "original_filename": name, "hash": "h%d" % i, "bytes": sel,
            "original_bytes": sum(f["bytes"] for f in files), "host": "real-debrid.com", "split": 2000,
            "progress": progress, "status": status, "added": "2026-11-2%dT10:00:00.000Z" % i, "files": files,
            "links": links, "ended": "2026-11-2%dT11:00:00.000Z" % i}


RD_TORRENTS = [
    rd_torrent(1, "Show S01", "downloaded", [
        {"id": 1, "path": "/Show S01/e01.mkv", "bytes": 20 * MIB, "selected": 1},
        {"id": 2, "path": "/Show S01/sample.txt", "bytes": 1000, "selected": 0},
        {"id": 3, "path": "/Show S01/Subs/e01.srt", "bytes": 3 * MIB, "selected": 1}],
        [RDL + "EPISODE1", RDL + "SUBS1"]),
    rd_torrent(2, "Packed", "downloaded", [
        {"id": 1, "path": "/a.bin", "bytes": MIB, "selected": 1},
        {"id": 2, "path": "/b.bin", "bytes": MIB, "selected": 1},
        {"id": 3, "path": "/c.bin", "bytes": MIB, "selected": 1}], [RDL + "PACKED"]),
    rd_torrent(3, "Still downloading", "downloading", [
        {"id": 1, "path": "/x.mkv", "bytes": 5 * MIB, "selected": 1}], [], 40),
    rd_torrent(4, "Slow one", "downloaded", [{"id": 1, "path": "/slow-rd.bin", "bytes": 40 * MIB, "selected": 1}],
               [RDL + "SLOW"]),
    rd_torrent(5, "Fifth", "downloaded", [{"id": 1, "path": "/five.bin", "bytes": MIB, "selected": 1}], [RDL + "FIVE"]),
]
RD_HISTORY = [{"id": "D1", "filename": "history.iso", "mimeType": "application/octet-stream", "filesize": 9 * MIB,
               "link": RDL + "HIST", "host": "real-debrid.com", "chunks": 16, "download": "https://expired.example/x",
               "generated": "2026-11-20T10:00:00.000Z"}]


RD_TOKEN = "rd-test-token"
RD["access"] = {RD_TOKEN}
RD["refresh"] = 0
RD_OAUTH = {"issued": 0}

# What the polls of each sign-in answer until /control changes it, and whether asking for a code fails.
SIGN = {"tb": "pending", "rd": "pending", "pm": "pending"}
SIGN_FAIL = {"tb": 0, "rd": 0, "pm": 0}
SIGN_EXTRA = {"tb_evil": 0, "app": ""}
TB_DEVICE = "tb-device-secret-1"
RD_DEVICE = "rd-device-secret-1"
RD_CLIENT = ("rd-client-1", "rd-secret-1")
PM_CLIENT = "pm-client-1"
PM_DEVICE = "pm-device-secret-1"

PM_TOKENS = {"pm-test-token"}
PM = {"directdl": {}}
PML = "https://1fichier.com/?PM"
# hoster link -> [(path, size)] of what Premiumize would download for it
PM_HLINKS = {
    PML + "OVIE": [("Movie Pack/movie.mkv", 20 * MIB), ("Movie Pack/Extras/trailer.mp4", 4 * MIB)],
    PML + "AME": [("game.pkg", 16 * MIB)],
}
# file id -> (name, size)
PM_FILES = {"f1": ("movie.mkv", 20 * MIB), "f2": ("game.pkg", 16 * MIB), "f3": ("trailer.mp4", 4 * MIB)}
# folder id -> [("folder" or "file", id, name)]
PM_FOLDERS = {
    "": [("folder", "fpack", "Movie Pack"), ("file", "f1", "movie.mkv"), ("file", "f2", "game.pkg")],
    "fpack": [("file", "f3", "trailer.mp4")],
}
PM_FOLDERS["root"] = PM_FOLDERS[""]
PM_TRANSFERS = [
    {"id": "t1", "name": "Movie Pack", "status": "finished", "progress": 1.0, "message": "", "folder_id": "fpack",
     "file_id": None, "created_at": 1764000000},
    {"id": "t2", "name": "movie.mkv", "status": "finished", "progress": 1.0, "message": "", "folder_id": "root",
     "file_id": "f1", "created_at": 1764100000},
    {"id": "t3", "name": "Busy", "status": "running", "progress": 0.42, "message": "Downloading from server",
     "folder_id": None, "file_id": None, "created_at": 1764200000},
    {"id": "t4", "name": "Broken", "status": "error", "progress": 0.0, "message": "Host error", "folder_id": None,
     "file_id": None, "created_at": 1764300000},
]
RELEASE = {"tag": "v9.9.9"}




class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):
        if "-v" in sys.argv:
            super().log_message(fmt, *args)

    def send_json(self, code, obj):
        body = json.dumps(obj).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def fail(self, code, error, detail):
        self.send_json(code, {"success": False, "error": error, "detail": detail, "data": None})

    def rd_fail(self, code, error, error_code):
        self.send_json(code, {"error": error, "error_code": error_code})

    def rd_api(self, method, path, q, form):
        if RD["429"] > 0:
            RD["429"] -= 1
            return self.rd_fail(429, "too_many_requests", 34)
        auth = self.headers.get("Authorization", "")
        if not auth.startswith("Bearer ") or auth[7:] not in RD["access"]:
            return self.rd_fail(401, "bad_token", 8)
        if method == "GET" and path == "user":
            return self.send_json(200, {"id": 7, "username": "rdtester", "email": "rd@example.com", "points": 10,
                                        "locale": "en", "avatar": "", "type": "premium", "premium": 86400 * 30,
                                        "expiration": "2027-02-01T00:00:00.000Z"})
        if method == "GET" and path in ("torrents", "downloads"):
            items = RD_TORRENTS if path == "torrents" else RD_HISTORY
            limit = int(q.get("limit", 100))
            page = int(q.get("page", 1))
            chunk = items[(page - 1) * limit: page * limit]
            if path == "torrents":
                chunk = [{k: v for k, v in t.items() if k not in ("files", "original_filename", "original_bytes")}
                         for t in chunk]
            body = json.dumps(chunk).encode()
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("X-Total-Count", str(len(items)))
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        m = re.match(r"^torrents/info/(\w+)$", path)
        if method == "GET" and m:
            t = next((t for t in RD_TORRENTS if t["id"] == m.group(1)), None)
            return self.send_json(200, t) if t else self.rd_fail(404, "unknown_ressource", 7)
        if method == "POST" and path == "unrestrict/link":
            link = form.get("link", "")
            RD["unrestrict"][link] = RD["unrestrict"].get(link, 0) + 1
            if RD.get("unrestrict_down", 0) > 0: # the service is unreachable for now: not the link's fault
                RD["unrestrict_down"] -= 1
                return self.rd_fail(503, "service_unavailable", 25)
            if link.startswith("https://unsupported.example/"):
                return self.rd_fail(503, "hoster_unsupported", 16)
            if link not in RD_LINKS:
                return self.rd_fail(503, "unavailable_file", 24)
            name, size, chunks, extra = RD_LINKS[link]
            host = "http://%s" % self.headers.get("Host")
            return self.send_json(200, {"id": "U1", "filename": name, "mimeType": "application/octet-stream",
                                        "filesize": size, "link": link, "host": "example.com", "chunks": chunks,
                                        "crc": 1, "download": "%s/rdfile/%d/%d/%s%s" % (host, int(time.time()), size,
                                                                                          name, extra),
                                        "streamable": 0})
        return self.rd_fail(404, "unknown_method", 3)

    def pm_ok(self, obj):
        self.send_json(200, dict({"status": "success"}, **obj))

    def pm_fail(self, code, message, http=200):
        self.send_json(http, {"status": "error", "code": code, "message": message})

    # The body of a POST: {value by field}, and the same as lists. A JSON body gives the JSON object.
    def read_body(self):
        n = int(self.headers.get("Content-Length", 0))
        raw = self.rfile.read(n).decode()
        if "json" in self.headers.get("Content-Type", ""):
            return json.loads(raw or "{}"), {}
        parsed = parse_qs(raw)
        return {k: v[0] for k, v in parsed.items()}, parsed

    # ---------- signing in with a device code ----------
    # TorBox: the code to show, then (POST, JSON) the key once SIGN["tb"] is "approved".
    def tb_signin_get(self, ep, q):
        if ep != "user/auth/device/start":
            return self.fail(404, "ENDPOINT_NOT_FOUND", "Endpoint not found.")
        SIGN_EXTRA["app"] = q.get("app", "")
        if SIGN_FAIL["tb"]:
            return self.fail(500, "SERVER_ERROR", "Something went wrong.")
        app = q.get("app", "")
        code = "123456"
        complete = "https://torbox.app/oauth/device?app=%s&code=%s" % (app, code)
        if SIGN_EXTRA["tb_evil"]: # a foreign page that carries the device code: the app must not show it
            complete = "https://evil.example/link?c=%s" % TB_DEVICE
        return self.send_json(200, {
            "success": True, "error": None, "detail": "Successfully created your device code authorization.",
            "data": {"device_code": TB_DEVICE, "code": code, "interval": 5, "expires_in": 600,
                     "verification_url": "https://torbox.app/oauth/device?app=%s" % app,
                     "verification_url_complete": complete, "friendly_verification_url": "https://tor.box/link"}})

    def tb_signin_token(self, body):
        if body.get("device_code") != TB_DEVICE:
            return self.fail(404, "ITEM_NOT_FOUND", "The item you queried cannot be found.")
        state = SIGN["tb"]
        if state == "approved":
            return self.send_json(200, {"success": True, "error": None, "detail": "ok", "data": KEY})
        if state == "expired":
            return self.fail(404, "ITEM_NOT_FOUND", "The item you queried cannot be found.")
        if state == "denied":
            return self.fail(400, "ACCESS_DENIED", "The user denied the request.")
        if state == "slow_down":
            return self.fail(429, "RATE_LIMIT", "Slow down.")
        return self.fail(400, "DEVICE_CODE_NOT_USED", "The user has not authorized this device code yet. Keep polling.")

    # Real-Debrid: the codes; the user's own OAuth client once approved; then a token (or a new one for a refresh).
    def rd_signin(self, method, path, form):
        if path == "device/code":
            if SIGN_FAIL["rd"]:
                return self.rd_fail(503, "service_unavailable", 25)
            return self.send_json(200, {
                "device_code": RD_DEVICE, "user_code": "AB12C", "interval": 5, "expires_in": 900,
                "verification_url": "https://real-debrid.com/device",
                "direct_verification_url": "https://real-debrid.com/authorize?client_id=X&device_id=%s" % RD_DEVICE})
        if path == "device/credentials":
            if form.get("code") != RD_DEVICE:
                return self.rd_fail(404, "unknown_ressource", 7)
            if SIGN["rd"] != "approved": # seen on the service while the code waits
                return self.send_json(403, {"error": None, "error_code": None})
            return self.send_json(200, {"client_id": RD_CLIENT[0], "client_secret": RD_CLIENT[1]})
        if path == "token":
            if form.get("client_id") != RD_CLIENT[0] or form.get("client_secret") != RD_CLIENT[1]:
                return self.rd_fail(403, "bad_client", 12)
            if form.get("code") == RD_DEVICE: # the sign-in itself
                if SIGN["rd"] != "approved":
                    return self.rd_fail(400, "bad_token", 8)
            else: # a refresh: with the last refresh token issued
                if form.get("code") != "rd-refresh-%d" % RD_OAUTH["issued"]: # the last one issued
                    return self.rd_fail(400, "bad_token", 8)
                RD["refresh"] += 1
                if RD.get("deny_refresh"):
                    return self.rd_fail(400, "bad_token", 8)
            RD_OAUTH["issued"] += 1
            RD["access"].add("rd-access-%d" % RD_OAUTH["issued"])
            return self.send_json(200, {"access_token": "rd-access-%d" % RD_OAUTH["issued"],
                                        "refresh_token": "rd-refresh-%d" % RD_OAUTH["issued"],
                                        "expires_in": 3600, "token_type": "Bearer"})
        return self.rd_fail(404, "unknown_method", 3)

    # Premiumize: the codes, then the access token once approved. The client ID must be the build's.
    def pm_signin(self, form):
        if form.get("response_type") == "device_code":
            if SIGN_FAIL["pm"] or form.get("client_id") != PM_CLIENT:
                return self.send_json(400, {"error": "invalid_client", "error_description": "Wrong client"})
            return self.send_json(200, {"verification_uri": "https://www.premiumize.me/device", "user_code": "PMAB-1234",
                                        "device_code": PM_DEVICE, "expires_in": 600, "interval": 5})
        if form.get("grant_type") == "device_code":
            if form.get("code") != PM_DEVICE or form.get("client_id") != PM_CLIENT:
                return self.send_json(400, {"error": "invalid_grant"})
            state = SIGN["pm"]
            if state == "approved":
                PM_TOKENS.add("pm-test-token")
                return self.send_json(200, {"access_token": "pm-test-token", "token_type": "Bearer", "expires_in": 3600,
                                            "scope": "full"})
            if state in ("denied", "expired"):
                return self.send_json(400, {"error": "access_denied" if state == "denied" else "invalid_grant"})
            if state == "slow_down":
                return self.send_json(400, {"error": "slow_down"})
            return self.send_json(400, {"error": "authorization_pending"})
        return self.send_json(400, {"error": "unsupported_grant_type"})

    # ---------- Premiumize's API ----------
    def pm_api(self, method, path, q, form):
        auth = self.headers.get("Authorization", "")
        if not auth.startswith("Bearer ") or auth[7:] not in PM_TOKENS:
            return self.pm_fail("authentication_failed", "You are not logged in.", 401)
        host = "http://%s" % self.headers.get("Host")
        if path == "/api/account/info":
            return self.pm_ok({"customer_id": "1234567", "premium_until": 1893456000, "limit_used": 0.42,
                               "booster_points": 0})
        if path == "/api/folder/list":
            fid = q.get("id", "")
            if fid not in PM_FOLDERS:
                return self.pm_fail("not_found", "Folder not found.")
            content = []
            for kind, i, name in PM_FOLDERS[fid]:
                entry = {"id": i, "name": name, "type": kind, "created_at": 1764000000}
                if kind == "file":
                    entry.update({"size": PM_FILES[i][1], "mime_type": "video/x-matroska",
                                   "link": "%s/pmfile/%d/%s" % (host, PM_FILES[i][1], name)})
                content.append(entry)
            root = fid in ("", "root")
            out = {"name": "My Files" if root else "Movie Pack", "parent_id": None, "folder_id": fid}
            if q.get("includebreadcrumbs") == "true":
                out["breadcrumbs"] = [{"id": "root", "name": "My Files"}] + (
                    [] if root else [{"id": "fpack", "name": "Movie Pack"}])
            out["content"] = content
            return self.pm_ok(out)
        if path == "/api/item/details":
            i = q.get("id", "")
            if i not in PM_FILES:
                return self.pm_fail("not_found", "File not found.")
            name, size = PM_FILES[i]
            return self.pm_ok({"id": i, "name": name, "size": size, "created_at": 1764000000, "folder_id": "root",
                               "mime_type": "video/x-matroska", "link": "%s/pmfile/%d/%s" % (host, PM_FILES[i][1], name)})
        if path == "/api/transfer/list":
            return self.pm_ok({"transfers": PM_TRANSFERS})
        if path == "/api/transfer/directdl":
            src = form.get("src", "")
            PM["directdl"][src] = PM["directdl"].get(src, 0) + 1
            if src.startswith("https://unsupported.example/"):
                return self.pm_fail("service_unsupported", "This host is not supported.")
            if src not in PM_HLINKS:
                return self.pm_fail("service_down", "The host is down.")
            return self.pm_ok({"content": [{"path": p, "size": sz, "link": "%s/pmfile/%d/%s" % (host, sz, p.split("/")[-1])}
                                          for p, sz in PM_HLINKS[src]]})
        return self.pm_fail("not_found", "Unknown endpoint.", 404)

    def do_POST(self):
        u = urlparse(self.path)
        form, raw = self.read_body()
        if u.path.startswith("/rest/1.0/"):
            return self.rd_api("POST", u.path[len("/rest/1.0/"):], {}, form)
        if u.path.startswith("/oauth/v2/"):
            return self.rd_signin("POST", u.path[len("/oauth/v2/"):], form)
        if u.path == "/token":
            return self.pm_signin(form)
        if u.path.startswith("/api/"):
            return self.pm_api("POST", u.path, parse_qs(u.query), form)
        if u.path == "/v1/api/user/auth/device/token":
            return self.tb_signin_token(form)


    def do_GET(self):
        u = urlparse(self.path)
        q = {k: v[0] for k, v in parse_qs(u.query).items()}
        if u.path.startswith("/local/"):
            return self.serve_local(unquote(u.path[len("/local/"):]))
        if u.path.startswith("/files/"):
            return self.serve_file(u.path, q)
        if u.path.startswith("/rest/1.0/"):
            return self.rd_api("GET", u.path[len("/rest/1.0/"):], q, {})
        if u.path.startswith("/oauth/v2/"):
            return self.rd_signin("GET", u.path[len("/oauth/v2/"):], q)
        if u.path.startswith("/api/"):
            return self.pm_api("GET", u.path, q, {})
        if u.path == "/v1/api/user/auth/device/start":
            return self.tb_signin_get(u.path[len("/v1/api/"):], q)
        if re.match(r"^/repos/[^/]+/[^/]+/releases/latest$", u.path):
            if not RELEASE["tag"]:
                return self.send_json(404, {"message": "Not Found"})
            return self.send_json(200, {"tag_name": RELEASE["tag"], "name": "Debrid Manager for PS5 " + RELEASE["tag"],
                                        "html_url": "https://github.com/example/torbox-ps5/releases/tag/" + RELEASE["tag"],
                                        "published_at": "2026-12-01T00:00:00Z", "assets": []})
        m = re.match(r"^/pmfile/(\d+)/", u.path)
        if m:
            return self.serve_file("/files/" + m.group(1), q)
        if u.path == "/control":
            if "release" in q:
                RELEASE["tag"] = q["release"] if q["release"] != "none" else ""
            if "rd_ttl" in q:
                RD["ttl"] = int(q["rd_ttl"])
            if "rd_429" in q:
                RD["429"] = int(q["rd_429"])
            if "once_200" in q:
                with ACTIVE_LOCK:
                    ONCE_200.add(q["once_200"])
            for service in ("tb", "rd", "pm"):
                if service + "_signin" in q:
                    SIGN[service] = q[service + "_signin"]
                if service + "_signin_fail" in q:
                    SIGN_FAIL[service] = int(q[service + "_signin_fail"])
            if "tb_signin_evil" in q:
                SIGN_EXTRA["tb_evil"] = int(q["tb_signin_evil"])
            if "rd_expire" in q:
                RD["access"].clear()
            if "rd_unrestrict_down" in q:
                RD["unrestrict_down"] = int(q["rd_unrestrict_down"])
            if "rd_deny_refresh" in q:
                RD["deny_refresh"] = int(q["rd_deny_refresh"])
            return self.send_json(200, {"ok": True})
        if u.path == "/control/stats":
            return self.send_json(200, {"unrestrict": RD["unrestrict"], "tb_requestdl": TB_REQUESTDL,
                                        "pm_directdl": PM["directdl"], "rd_refresh": RD["refresh"],
                                         "rd_access": sorted(RD["access"]), "tb_app": SIGN_EXTRA["app"]})
        m = re.match(r"^/rdfile/(\d+)/(\d+)/", u.path)
        if m:
            if time.time() - int(m.group(1)) > RD["ttl"]:
                return self.send_json(403, {"error": "link expired"})
            return self.serve_file("/files/" + m.group(2), q)
        m = re.match(r"^/v1/api/(.*)$", u.path)
        if not m:
            return self.fail(404, "ENDPOINT_NOT_FOUND", "Endpoint not found.")
        ep = m.group(1)
        auth = self.headers.get("Authorization", "")
        token = q.get("token") or (auth[7:] if auth.startswith("Bearer ") else "")
        if not token:
            return self.fail(401, "NO_AUTH", "Please provide a valid API token.")
        if token != KEY:
            return self.fail(401, "BAD_TOKEN", "Your token is invalid or has expired.")
        if ep == "user/me":
            return self.send_json(200, {"success": True, "error": None, "detail": "ok", "data": {
                "id": 1, "email": "tester@example.com", "plan": 2, "premium_expires_at": "2027-01-01T00:00:00Z"}})
        m = re.match(r"^(torrents|webdl|usenet)/(mylist|requestdl)$", ep)
        if not m:
            return self.fail(404, "ENDPOINT_NOT_FOUND", "Endpoint not found.")
        kind, op = m.groups()
        if op == "mylist":
            data = ITEMS[kind]
            if not data:
                return self.send_json(200, {"success": True, "error": None, "detail": "none", "data": []})
            return self.send_json(200, {"success": True, "error": None, "detail": "ok", "data": data})
        idname = {"torrents": "torrent_id", "webdl": "web_id", "usenet": "usenet_id"}[kind]
        item = next((i for i in ITEMS[kind] if str(i["id"]) == q.get(idname)), None)
        if not item:
            return self.fail(404, "DOWNLOAD_NOT_FOUND", "Download not found.")
        host = "http://%s" % self.headers.get("Host")
        if q.get("zip_link") == "true":
            size = item["size"]
        else:
            f = next((f for f in item["files"] if str(f["id"]) == q.get("file_id")), None)
            if not f:
                return self.fail(404, "FILE_NOT_FOUND", "File not found.")
            size = f["size"]
        extra = "&drop=%d" % (7 * MIB) if kind == "webdl" else ""
        if kind == "torrents":
            sid = str(item["id"])
            with ACTIVE_LOCK:
                n = TB_REQUESTDL.get(sid, 0) + 1
                TB_REQUESTDL[sid] = n
            if item["id"] == 103 and n == 1:
                extra += "&stall=1"
            if item["id"] == 104:
                extra += "&tok=t104_%d" % n
                if n == 1:
                    extra += "&drop=%d&http400_after=%d" % (2 * MIB, 4 * MIB)
        return self.send_json(200, {"success": True, "error": None, "detail": "ok",
                                    "data": "%s/files/%d?x=1%s" % (host, size, extra)})

    def serve_local(self, name):
        """A real file from $MOCK_DIR (archives for the unpack tests), with Range support."""
        with open(os.path.join(os.environ["MOCK_DIR"], os.path.basename(name)), "rb") as f:
            data = f.read()
        start, end, code = 0, len(data) - 1, 200
        m = re.match(r"bytes=(\d*)-(\d*)$", self.headers.get("Range") or "")
        if m:
            start = int(m.group(1) or 0)
            end = min(int(m.group(2)) if m.group(2) else len(data) - 1, len(data) - 1)
            code = 206
        self.send_response(code)
        if code == 206:
            self.send_header("Content-Range", "bytes %d-%d/%d" % (start, end, len(data)))
        self.send_header("Content-Length", str(end - start + 1))
        self.end_headers()
        self.wfile.write(data[start : end + 1])

    def serve_file(self, path, q):
        limit = int(q.get("maxconn", 0))
        with ACTIVE_LOCK:
            busy = limit and ACTIVE.get(path, 0) >= limit
            if not busy:
                ACTIVE[path] = ACTIVE.get(path, 0) + 1
        if busy:
            ra = q.get("retry_after")
            body = json.dumps({"success": False, "error": "TOO_MANY", "detail": "too many connections", "data": None}).encode()
            self.send_response(429)
            self.send_header("Content-Type", "application/json")
            if ra:
                self.send_header("Retry-After", ra)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        try:
            self.serve_file_body(path, q)
        finally:
            with ACTIVE_LOCK:
                ACTIVE[path] -= 1

    def serve_file_body(self, path, q):
        if q.get("bad_if_range") and self.headers.get("If-Range"):
            self.send_response(400)
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        tok = q.get("tok", "")
        cap400 = int(q.get("http400_after", 0))
        if tok and cap400:
            with ACTIVE_LOCK:
                if TOKEN_BYTES.get(tok, 0) >= cap400:
                    self.send_response(400)
                    self.send_header("Content-Length", "0")
                    self.end_headers()
                    return
        if q.get("bad_probe_zero") and self.headers.get("Range") == "bytes=0-0":
            body = b"zero-byte range rejected"
            self.send_response(400)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
            return
        force_norange = bool(q.get("norange"))
        if q.get("tag"):
            with ACTIVE_LOCK:
                if q["tag"] in ONCE_200:
                    ONCE_200.discard(q["tag"])
                    force_norange = True
        size = int(path.split("/")[2])
        start, end, code = 0, size - 1, 200
        rng = self.headers.get("Range")
        if rng and not force_norange:
            m = re.match(r"bytes=(\d*)-(\d*)$", rng)
            if m:
                start = int(m.group(1) or 0)
                end = min(int(m.group(2)) if m.group(2) else size - 1, size - 1)
                if start >= size:
                    self.send_response(416)
                    self.send_header("Content-Range", "bytes */%d" % size)
                    self.send_header("Content-Length", "0")
                    self.end_headers()
                    return
                code = 206
        length = end - start + 1
        self.send_response(code)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Content-Length", str(length))
        if q.get("etag"):
            tag = "flipped" if q.get("etag_flip") and start > 0 else q["etag"]
            self.send_header("ETag", '"%s"' % tag)
        if not force_norange:
            self.send_header("Accept-Ranges", "bytes")
        if code == 206:
            self.send_header("Content-Range", "bytes %d-%d/%d" % (start, end, size))
        self.end_headers()
        if q.get("stall") and length > 1:
            try:
                self.wfile.write(content(start, 1))
                self.wfile.flush()
                time.sleep(30)
            except (BrokenPipeError, ConnectionResetError, OSError):
                pass
            return
        drop = int(q.get("drop", 0))
        rate = int(q.get("rate", 0))
        sent, pos = 0, start
        t0 = time.time()
        try:
            while sent < length:
                n = min(256 * 1024, length - sent)
                if drop and sent + n > drop:
                    n = drop - sent
                    if n > 0:
                        self.wfile.write(content(pos, n))
                    self.close_connection = True
                    return
                self.wfile.write(content(pos, n))
                if tok:
                    with ACTIVE_LOCK:
                        TOKEN_BYTES[tok] = TOKEN_BYTES.get(tok, 0) + n
                sent += n
                pos += n
                if rate:
                    ahead = sent / rate - (time.time() - t0)
                    if ahead > 0:
                        time.sleep(ahead)
        except (BrokenPipeError, ConnectionResetError):
            pass


def main():
    port = int(next((a for a in sys.argv[1:] if a.isdigit()), "8765"))
    srv = ThreadingHTTPServer(("127.0.0.1", port), Handler)
    srv.daemon_threads = True
    print("mock TorBox on http://127.0.0.1:%d/v1/api" % port, flush=True)
    srv.serve_forever()


if __name__ == "__main__":
    main()
