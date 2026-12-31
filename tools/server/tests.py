"""python tests.py: a real server on a free port, a temporary data folder, real HTTP."""
import base64
import concurrent.futures
import contextlib
import hashlib
import http.client
import io
import json
import os
import random
import secrets
import socket
import sqlite3
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest

import admin
import api
import store as st
from store import Settings, Store, ttr

HERE = os.path.dirname(os.path.abspath(__file__))
IP = "203.0.113.77"


def varint(v):
    out = bytearray()
    while v > 127:
        out.append(v & 127 | 128)
        v >>= 7
    return bytes(out) + bytes([v])


def recording(seed=0, count=240, tail=b"", raw_header=None, **changes):
    """Order 0 columns only: enough for ttr.py, which has its own tests for the rest."""
    rng = random.Random(seed)
    header = {"format": 1, "rate": 120, "count": count, "from": 0, "to": count, "name": "Private title", "map": "Stadium_P", "created": "2026-01-02 03:04", "plugin": "1.3.0",
              "game": "1", "device": "controller", "body": 23, "deadzone": .1, "columns": [[n, s] for n, s in ttr.COLUMNS], **changes}
    text = raw_header or json.dumps(header).encode()
    body = b""
    for c in range(len(ttr.COLUMNS)):
        body += b"\0"
        body += b"".join(varint(rng.randrange(1, 4000) * 2) for _ in range(count)) if c < 3 else varint(0) + varint(count - 1)
    return b"TTR1" + struct.pack("<I", len(text)) + text + body + tail


def columns(data):
    return data[8 + struct.unpack("<I", data[4:8])[0]:]


def info(**changes):
    d = {"install": "a" * 32, "name": "Flip reset \u00e9", "difficulty": 3, "platform": "epic", "language": "fr", "consent": 1, **changes}
    return {k: v for k, v in d.items() if v is not ...}


def b64(value):
    raw = value if isinstance(value, bytes) else json.dumps(value).encode()
    return base64.urlsafe_b64encode(raw).decode().rstrip("=")


class Case(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.data, self.now, self.server = self.dir.name, 1_800_000_000, None  # 08:00 UTC
        self.logs = io.StringIO()
        out = contextlib.redirect_stdout(self.logs)
        out.__enter__()
        self.addCleanup(self.dir.cleanup)
        self.addCleanup(out.__exit__, None, None, None)
        self.addCleanup(self.halt)

    def run_server(self, **settings):
        self.halt()
        settings = {"burst": 10000, "per_minute": 10000, **settings}  # speed has its own tests
        self.store = Store(Settings(data=self.data, **settings), lambda: self.now)
        self.server = api.Server(self.store, ("127.0.0.1", 0))
        self.port = self.server.server_address[1]
        threading.Thread(target=self.server.serve_forever, args=(.02,), daemon=True).start()

    def halt(self):
        if self.server:
            self.server.stop()
            self.server = None

    def ask(self, method, path, body=None, headers=None, ip=IP):
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=15)
        try:
            c.request(method, path, body, {"CF-Connecting-IP": ip, **(headers or {})})
            r = c.getresponse()
            text = r.read()
            return r.status, json.loads(text) if text else None
        finally:
            c.close()

    def send(self, data=None, ip=IP, header=None, token=None, **changes):
        """The answer also holds the token, as the plugin remembers it."""
        token = secrets.token_hex(32) if token is None else token
        status, got = self.ask("POST", "/v1/recordings", recording() if data is None else data, {"X-TT-Info": header or b64(info(**changes)), "X-TT-Token": token}, ip)
        return status, {**got, "token": token} if status == 201 else got

    def drop(self, got, ip=IP, what=""):
        return self.ask("DELETE", f"/v1/recordings/{got['id']}{what}", headers={"X-TT-Token": got["token"]}, ip=ip)

    def status(self, clips, ip=IP):
        return self.ask("POST", "/v1/status", json.dumps({"clips": clips}), ip=ip)

    def board(self):
        self.store.board = (None, [])  # as if 60 seconds had passed
        status, got = self.ask("GET", "/v1/contributors")
        self.assertEqual(status, 200)
        return got["contributors"]

    def table(self, name):
        return [dict(r) for r in self.store.db.execute("SELECT * FROM " + name)]

    def raw(self, data, close=False):
        with socket.create_connection(("127.0.0.1", self.port), timeout=15) as s:
            s.sendall(data)
            if close:
                s.shutdown(socket.SHUT_WR)
            out = b""
            while got := s.recv(65536):
                out += got
        return int(out.split(b" ")[1]), json.loads(out.partition(b"\r\n\r\n")[2] or b"null")

    def refused(self, answer, code):
        self.assertEqual(answer, (st.CODES[code], {"error": code}))

    def rows(self):
        with contextlib.closing(sqlite3.connect(os.path.join(self.data, "recordings.db"))) as db:
            db.row_factory = sqlite3.Row
            return [dict(r) for r in db.execute("SELECT * FROM recordings")]

    def files(self):
        return sorted(os.listdir(os.path.join(self.data, "recordings")))

    def nothing_stored(self):
        self.assertEqual((self.rows(), self.files()), ([], []))


class Sending(Case):
    def test_accepted_and_scrubbed(self):
        self.run_server()
        sent = recording(secret="C:/Users/someone", **{"from": 60, "to": 180})
        status, got = self.send(sent, nickname="Player", situation="  ")
        self.assertEqual(status, 201)
        self.assertRegex(got["id"], "^[0-9a-f]{16}$")
        self.assertRegex(got["token"], "^[0-9a-f]{64}$")
        with open(os.path.join(self.data, "recordings", got["id"] + ".ttr"), "rb") as f:
            kept = f.read()
        header, cols = ttr.read(kept)
        self.assertEqual((header["name"], header["created"], header["map"], header["body"]), ("", "", "Stadium_P", 23))
        self.assertNotIn("secret", header)
        self.assertEqual(columns(kept), columns(sent))
        self.assertEqual(cols, ttr.read(sent)[1])
        row, = self.rows()
        self.assertEqual({k: row[k] for k in ("name", "situation", "nickname", "difficulty", "platform", "language", "seconds", "size", "map", "received", "state")},
                         {"name": "Flip reset \u00e9", "situation": None, "nickname": "Player", "difficulty": 3, "platform": "epic", "language": "fr", "seconds": 1.0, "size": len(kept),
                          "map": "Stadium_P", "received": "2027-01-15", "state": "waiting"})
        self.assertEqual(row["token"], hashlib.sha256(got["token"].encode()).hexdigest())
        blob = self.everything()
        for private in (got["token"], "a" * 32, "Private title", "2026-01-02", "someone"):
            self.assertNotIn(private.encode(), blob)
        if os.name == "posix":
            self.assertEqual(os.stat(os.path.join(self.data, "server.key")).st_mode & 0o777, 0o600)

    def everything(self):
        blob = b""
        for folder, _, names in os.walk(self.data):
            for n in names:
                with open(os.path.join(folder, n), "rb") as f:
                    blob += f.read()
        return blob

    def test_bad_info(self):
        self.run_server(attempts=1000)
        deep = b"[" * 3000
        for bad in (dict(extra=1), dict(name=...), dict(name=""), dict(name="  "), dict(name="x" * 61), dict(name=5), dict(name="a\nb"), dict(name="a\x1b[2J"), dict(name="a\u202eb"),
                    dict(name="\ud800"), dict(situation="x" * 301), dict(situation=None), dict(nickname="x" * 33), dict(nickname=["x"]), dict(install=...), dict(install="A" * 32),
                    dict(install="a" * 31), dict(install="a" * 32 + "\n"), dict(difficulty=0), dict(difficulty=6), dict(difficulty=True), dict(difficulty=3.0), dict(difficulty="3"),
                    dict(difficulty=...), dict(platform="psn"), dict(language="fra"), dict(language="FR"), dict(consent=...), dict(consent="1"), dict(consent=True)):
            with self.subTest(bad):
                self.refused(self.send(**bad), "bad_info")
        good = json.dumps(info())
        for bad in ("!!!!", "a", b64(b"\xff\xfe"), b64(b"[]"), b64(b"{"), b64(deep), b64(good[:-1].encode() + b',"name":"again"}'), b64((good + " " * 4096).encode()), "a" * 6000):
            with self.subTest(bad[:20]):
                self.refused(self.send(header=bad), "bad_info")
        self.refused(self.ask("POST", "/v1/recordings", recording()), "bad_info")
        self.refused(self.send(consent=2), "old_terms")
        self.nothing_stored()
        self.assertEqual(self.send(name="\u00e9" * 60, header=b64(json.dumps(info(name="\u00e9" * 60, situation="\U0001f3ae" * 300), ensure_ascii=False).encode()) + "=")[0], 201)

    def test_bad_files(self):
        self.run_server(attempts=1000)
        good = recording()
        header = json.dumps({"format": 1, "rate": 120, "count": 10 ** 400, "from": 0, "to": 5}).encode()
        for name, bad in {"empty": b"", "short": good[:7], "cut": good[:-1], "longer": good + b"\0", "magic": b"X" + good[1:], "json": recording(raw_header=b"{"), "deep": recording(raw_header=b"[" * 9000),
                          "count": recording(raw_header=header), "body": recording(body=10 ** 400), "nan": recording(deadzone=float("nan")), "trim": recording(to=0), "columns": recording(columns=[]),
                          "map": recording(map="a\x1b[2J"), "surrogate": recording(device="\ud800"), "type": recording(map=5)}.items():
            with self.subTest(name):
                self.refused(self.send(bad), "bad_file")
        rng = random.Random(1)
        for _ in range(60):  # damaged at random: refused or stored valid, never an error of ours
            b = bytearray(good)
            b[rng.randrange(len(b))] = rng.randrange(256)
            self.assertIn(self.send(bytes(b), install=f"{rng.getrandbits(128):032x}", ip=f"198.51.100.{rng.randrange(250)}")[0], (201, 400, 409))
        for n in self.files():
            with open(os.path.join(self.data, "recordings", n), "rb") as f:
                ttr.read(f.read())
        self.assertNotIn("error", self.logs.getvalue())
        self.run_server(max_seconds=1)
        self.refused(self.send(), "too_long")

    def test_bad_http(self):
        self.run_server()
        head = f"POST /v1/recordings HTTP/1.1\r\nHost: x\r\nX-TT-Info: {b64(info())}\r\nX-TT-Token: {'7' * 64}\r\n".encode()
        self.refused(self.raw(head + b"\r\n"), "length_required")
        self.refused(self.raw(head + b"Transfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n0\r\n\r\n", close=True), "length_required")
        self.refused(self.raw(head + b"Content-Length: 5\r\nTransfer-Encoding: chunked\r\n\r\nhello"), "length_required")
        self.refused(self.raw(head + b"Content-Length: -5\r\n\r\n", close=True), "bad_request")
        self.refused(self.raw(head + b"Content-Length: 5\r\nContent-Length: 6\r\n\r\nhello", close=True), "bad_request")
        self.refused(self.raw(head + b"Content-Length: 99999999\r\n\r\n", close=True), "too_big")
        self.refused(self.raw(head + b"Content-Length: 5000\r\n\r\nhello", close=True), "incomplete")
        self.refused(self.raw(b"nonsense\r\n\r\n"), "bad_request")
        self.refused(self.send(b"x" * (ttr.MAX_FILE + 1)), "too_big")  # the answer arrives although the body was not read
        for method, path in (("GET", "/"), ("GET", "/v1/recordings"), ("GET", "/v1/recordings/" + "0" * 16), ("PUT", "/v1/recordings"), ("POST", "/v1/config"), ("GET", "/v1/config?x"), ("DELETE", "/v1/recordings")):
            self.refused(self.ask(method, path), "not_found")
        self.assertEqual(self.ask("HEAD", "/health")[0], 404)
        self.assertEqual(self.ask("GET", "/health"), (200, {"ok": True}))
        self.nothing_stored()

    def test_duplicate(self):
        self.run_server()
        self.assertEqual(self.send()[0], 201)
        self.refused(self.send(recording(map="Other", name="Other"), install="b" * 32, ip="192.0.2.1"), "duplicate")
        self.assertEqual(self.send(recording(to=200))[0], 201)
        self.assertEqual((len(self.rows()), len(self.files())), (2, 2))

    def test_answer_lost(self):
        """Sent again with the same token: the same clip, nothing counted twice, even with no place left."""
        self.run_server(per_install=1)
        token = "7" * 64
        first = self.send(token=token)
        self.assertEqual((first[0], first[1]["id"]), (201, st.id_of(token)))
        self.assertEqual(self.send(token=token), first)
        self.assertEqual(self.send(recording(5), token=token), first)
        self.assertEqual((len(self.rows()), len(self.files()), self.table("players")[0]["sent"]), (1, 1, 1))
        self.assertEqual(self.drop(first[1]), (204, None))
        self.nothing_stored()

    def test_token_needed(self):
        self.run_server()
        for wrong in ("", "7" * 63, "g" * 64, "A" * 64):
            self.refused(self.send(token=wrong), "bad_info")
        self.nothing_stored()

    def test_pause_and_config(self):
        self.run_server()
        config = {"accepting": True, "terms": 1, "max_seconds": 30, "max_bytes": 1048576, "per_day": 5, "per_day_sends": 50}
        self.assertEqual(self.ask("GET", "/v1/config"), (200, config))
        _, got = self.send()
        self.store.pause(True)
        self.assertEqual(self.ask("GET", "/v1/config"), (200, {**config, "accepting": False}))
        self.refused(self.send(recording(1)), "paused")
        self.assertEqual(self.status([[got["id"], got["token"]]])[0], 200)
        self.assertEqual(self.drop(got), (204, None))
        self.store.pause(False)
        self.assertEqual(self.send(recording(1))[0], 201)

    def test_full(self):
        self.run_server()
        base = self.store.size()
        self.run_server(max_data=base + 40000)
        answers = [self.send(recording(i, 1000), install=f"{i:032x}") for i in range(12)]
        self.assertEqual(answers[0][0], 201)
        self.refused(answers[-1], "full")
        total = sum(os.path.getsize(os.path.join(f, n)) for f, _, names in os.walk(self.data) for n in names)
        self.assertLess(total, base + 40000 + 200000)  # the journal grows after the check, by a few pages per upload

    def test_disk_full(self):
        self.run_server()
        def broken(path, data):
            raise st.Refused("full")
        self.store._write = broken
        self.refused(self.send(), "full")
        del self.store._write
        self.nothing_stored()
        self.assertEqual(self.send()[0], 201)


class Limits(Case):
    def test_install_quota(self):
        self.run_server()
        for i in range(5):
            self.assertEqual(self.send(recording(i))[0], 201)
        self.refused(self.send(recording(9), ip="192.0.2.1"), "quota_install")
        self.assertEqual(self.send(recording(9), install="b" * 32)[0], 201)
        self.run_server()  # a restart gives nothing back, a deletion does, by the player or by the admin
        self.refused(self.send(recording(9)), "quota_install")
        self.store.delete(self.rows()[0]["id"])
        status, got = self.send(recording(10))
        self.assertEqual(status, 201)
        self.refused(self.send(recording(11)), "quota_install")
        self.assertEqual(self.drop(got)[0], 204)
        self.assertEqual(self.send(recording(11))[0], 201)
        self.now += 86400
        self.assertEqual(self.send(recording(12))[0], 201)

    def test_send_and_delete_in_a_loop(self):
        self.run_server()
        for i in range(50):
            status, got = self.send(recording(i, 10))
            self.assertEqual(status, 201)
            if i == 25:
                self.run_server()  # a restart does not start the count again
            self.assertEqual(self.drop(got)[0], 204)
        self.refused(self.send(recording(99)), "quota_sends")
        self.refused(self.send(recording(99), ip="192.0.2.1"), "quota_sends")
        self.nothing_stored()
        self.assertEqual(self.table("players"), [])
        self.assertEqual(self.send(recording(99), install="b" * 32)[0], 201)
        self.now += 86400
        self.assertEqual(self.send(recording(100))[0], 201)

    def test_sends_of_an_ip_and_of_everybody(self):
        self.run_server(sends_ip=3, sends_day=5)
        for i in range(5):
            self.assertEqual(self.drop(self.send(recording(i), install=f"{i:032x}", ip="192.0.2.1" if i < 3 else "192.0.2.2")[1], ip="192.0.2.1")[0], 204)
            if i == 2:
                self.refused(self.send(recording(9), install="b" * 32, ip="192.0.2.1"), "quota_sends")
        self.refused(self.send(recording(9), install="b" * 32), "quota_total")

    def test_ip_place_given_back(self):
        self.run_server(per_ip=2)
        a, b = (self.send(recording(i), install=f"{i:032x}")[1] for i in range(2))
        other = self.send(recording(5), install="c" * 32, ip="192.0.2.1")[1]
        self.assertEqual(self.drop(a, ip="192.0.2.1")[0], 204)  # from elsewhere: no place back, for either
        self.assertEqual(self.drop(other)[0], 204)
        self.refused(self.send(recording(2), install="b" * 32), "quota_ip")
        self.assertEqual(self.drop(b)[0], 204)
        self.assertEqual(self.send(recording(2), install="b" * 32)[0], 201)
        self.refused(self.send(recording(3), install="b" * 32), "quota_ip")

    def test_ip_quota(self):
        self.run_server(per_ip=2)
        for i in range(2):
            self.assertEqual(self.send(recording(i), install=f"{i:032x}", ip=f"2001:db8:1:2::{i}")[0], 201)
        self.refused(self.send(recording(2), install="b" * 32, ip="2001:db8:1:2:ffff::1"), "quota_ip")
        self.assertEqual(self.send(recording(2), install="b" * 32, ip="2001:db8:1:3::1")[0], 201)
        salt = self.store.visitors.salt
        self.now += 86400
        self.assertEqual(self.send(recording(3), install="b" * 32, ip="2001:db8:1:2::1")[0], 201)
        self.assertNotEqual(salt, self.store.visitors.salt)
        self.assertEqual((len(self.store.visitors.sends), len(self.store.visitors.online)), (1, 1))

    def test_socket_ip(self):
        self.run_server(per_ip=1, trust_cf=0)
        self.assertEqual(self.send(ip="192.0.2.1")[0], 201)
        self.refused(self.send(recording(1), ip="192.0.2.2"), "quota_ip")

    def test_total_quota(self):
        self.run_server(per_day=3)
        for i in range(3):
            self.assertEqual(self.send(recording(i), install=f"{i:032x}", ip=f"192.0.2.{i}")[0], 201)
        self.refused(self.send(recording(9), install="b" * 32), "quota_total")
        self.store.delete(self.rows()[0]["id"])
        self.assertEqual(self.send(recording(9), install="b" * 32)[0], 201)

    def race(self, vary_install, vary_ip):
        files, gate = [recording(i) for i in range(30)], threading.Barrier(30)

        def one(i):
            gate.wait()
            return self.send(files[i], install=f"{i:032x}" if vary_install else "a" * 32, ip=f"192.0.2.{i}" if vary_ip else IP)
        with concurrent.futures.ThreadPoolExecutor(30) as pool:
            answers = list(pool.map(one, range(30)))
        self.assertEqual(sum(a[0] == 201 for a in answers), 5, answers)
        self.assertEqual((len(self.rows()), len(self.files())), (5, 5))
        return {a[1]["error"] for a in answers if a[0] != 201}

    def test_race_install(self):
        self.run_server()
        self.assertEqual(self.race(False, True), {"quota_install"})

    def test_race_ip(self):
        self.run_server(per_ip=5)
        self.assertEqual(self.race(True, False), {"quota_ip"})

    def test_race_total(self):
        self.run_server(per_day=5)
        self.assertEqual(self.race(True, True), {"quota_total"})

    def test_race_sends(self):
        for settings, vary, code in ((dict(sends_install=8, per_install=99), (False, True), "quota_sends"), (dict(sends_ip=8, per_ip=99), (True, False), "quota_sends"), (dict(sends_day=8), (True, True), "quota_total")):
            with self.subTest(code):
                self.run_server(**settings)
                for i in range(3):  # three sends already used, nothing online
                    self.assertEqual(self.drop(self.send(recording(100 + i), install=("%032x" % i) if vary[0] else "a" * 32, ip=f"192.0.2.{i}" if vary[1] else IP)[1])[0], 204)
                self.assertEqual(self.race(*vary), {code})
                for r in self.rows():
                    self.store.delete(r["id"])
                self.now += 86400

    def test_race_minute(self):
        self.run_server(per_minute=5)
        self.assertEqual(self.race(True, True), {"too_fast"})

    def test_same_clip_deleted_by_many(self):
        self.run_server()
        got, other = self.send()[1], self.send(recording(1))[1]
        with concurrent.futures.ThreadPoolExecutor(8) as pool:
            codes = sorted(a[0] for a in pool.map(lambda _: self.drop(got), range(8)))
        self.assertEqual(codes, [204] + [404] * 7)
        self.assertEqual([p["sent"] for p in self.table("players")], [1])
        self.assertEqual(self.status([[other["id"], other["token"]]])[1]["clips"], {other["id"]: "waiting"})

    def headers_of(self, method, path, ip=IP):
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=15)
        try:
            c.request(method, path, headers={"CF-Connecting-IP": ip})
            r = c.getresponse()
            return r.status, json.loads(r.read()), r.getheader("Retry-After")
        finally:
            c.close()

    def test_speed_of_an_ip(self):
        self.run_server(burst=10, attempts=1000)
        self.refused(self.ask("DELETE", "/v1/recordings/x"), "not_found")  # uploads, deletions and status share the bucket
        self.refused(self.ask("DELETE", "/v1/recordings/x/nickname"), "not_found")
        self.refused(self.send(b"bad"), "bad_file")
        for _ in range(7):
            self.assertEqual(self.status([])[0], 200)
        self.assertEqual(self.headers_of("DELETE", "/v1/recordings/x"), (429, {"error": "too_fast"}, "6"))
        self.refused(self.send(), "too_fast")
        self.refused(self.status([]), "too_fast")
        self.assertEqual(self.ask("GET", "/v1/config")[0], 200)
        self.assertEqual(self.send(ip="192.0.2.1")[0], 201)
        self.now += 4
        self.assertEqual(self.headers_of("DELETE", "/v1/recordings/x")[2], "2")
        self.now += 2
        self.assertEqual(self.status([])[0], 200)
        self.refused(self.status([]), "too_fast")
        self.now += 3600 * 5  # never more than the burst
        self.assertEqual([self.status([])[0] for _ in range(11)], [200] * 10 + [429])
        self.now -= 100  # clock set back: nobody is locked out
        self.refused(self.status([]), "too_fast")
        self.now += 6
        self.assertEqual(self.status([])[0], 200)

    def test_too_fast_is_not_an_attempt(self):
        self.run_server(burst=1, attempts=1)
        self.assertEqual(self.status([])[0], 200)
        for _ in range(5):
            self.refused(self.status([]), "too_fast")
        self.now += 6
        self.assertEqual(self.status([])[0], 200)

    def test_speed_of_everybody(self):
        self.run_server(per_minute=3)
        for i in range(3):
            self.assertEqual(self.send(recording(i), install=f"{i:032x}", ip=f"192.0.2.{i}")[0], 201)
            self.now += 10
        self.refused(self.send(recording(3)), "too_fast")
        self.assertEqual(self.status([])[0], 200)
        with self.assertRaises(st.Refused) as e:
            self.store.visitors.crowd(self.now)
        self.assertEqual(e.exception.wait, 30)
        self.now += 30
        self.assertEqual(self.send(recording(3))[0], 201)
        self.refused(self.send(recording(4)), "too_fast")

    def test_many_ips(self):
        v = st.Visitors(Settings(max_ips=100))
        for i in range(5000):
            v.hurry(f"10.0.{i >> 8}.{i & 255}", 0)
            v.attempt(f"10.0.{i >> 8}.{i & 255}", 0)
        self.assertEqual((len(v.buckets), len(v.tries)), (100, 100))
        for _ in range(9):
            v.hurry("10.0.19.135", 0)  # the last one seen is still counted
        with self.assertRaises(st.Refused):
            v.hurry("10.0.19.135", 0)

    def test_attempts(self):
        self.run_server(attempts=4)
        self.assertEqual(self.send()[0], 201)  # does not count
        with concurrent.futures.ThreadPoolExecutor(12) as pool:
            codes = [a[1]["error"] for a in pool.map(lambda _: self.send(b"bad"), range(12))]
        self.assertEqual((codes.count("bad_file"), codes.count("too_many_attempts")), (4, 8))
        self.refused(self.send(recording(1)), "too_many_attempts")
        self.refused(self.ask("DELETE", "/v1/recordings/" + "0" * 16), "too_many_attempts")
        self.assertEqual(self.send(recording(1), ip="192.0.2.1")[0], 201)
        self.now += 3600
        self.assertEqual(self.send(recording(2))[0], 201)

    def test_slow_clients(self):
        self.run_server(timeout=2, workers=4)
        head = f"POST /v1/recordings HTTP/1.1\r\nHost: x\r\nX-TT-Info: {b64(info())}\r\nX-TT-Token: {'7' * 64}\r\nContent-Length: 5000\r\n\r\n".encode()
        slow, stop = [socket.create_connection(("127.0.0.1", self.port), timeout=10) for _ in range(3)], threading.Event()
        for s in slow:
            s.sendall(head)

        def trickle():
            while not stop.wait(.2):
                for s in slow:
                    with contextlib.suppress(OSError):
                        s.sendall(b"x")
        feeder = threading.Thread(target=trickle)
        feeder.start()
        try:
            start = time.monotonic()
            self.assertEqual(self.send(recording(1))[0], 201)
            self.assertLess(time.monotonic() - start, 1)
            for s in slow:  # one byte now and then does not extend the time allowed
                self.assertIn(b" 408 ", s.recv(4096).split(b"\r\n")[0])
            self.assertLess(time.monotonic() - start, 4)
        finally:
            stop.set()
            feeder.join()
            for s in slow:
                s.close()


class Keeping(Case):
    def test_delete(self):
        self.run_server()
        _, got = self.send()
        path = "/v1/recordings/" + got["id"]
        self.refused(self.ask("DELETE", path), "not_found")
        self.refused(self.ask("DELETE", path, headers={"X-TT-Token": "0" * 64}), "not_found")
        self.refused(self.ask("DELETE", path, headers={"X-TT-Token": "\u00e9"}), "not_found")
        self.refused(self.ask("DELETE", "/v1/recordings/" + "0" * 16, headers={"X-TT-Token": got["token"]}), "not_found")
        self.refused(self.ask("DELETE", "/v1/recordings/../server.key", headers={"X-TT-Token": got["token"]}), "not_found")
        self.assertEqual(len(self.files()), 1)
        self.assertEqual(self.ask("DELETE", path, headers={"X-TT-Token": got["token"]}), (204, None))
        self.nothing_stored()
        self.refused(self.ask("DELETE", path, headers={"X-TT-Token": got["token"]}), "not_found")

    def test_expiry(self):
        self.run_server()
        ids = [self.send(recording(i))[1]["id"] for i in range(2)]
        ids += [self.send(recording(i), install="b" * 32, nickname="Gone")[1]["id"] for i in (2, 3, 4)]
        self.store.move(ids[0], "accepted")
        self.store.link("x", [ids[1]])
        self.store.move(ids[2], "review")
        self.store.move(ids[3], "refused")
        self.now += 365 * 86400
        self.store.expire()
        self.assertEqual(len(self.files()), 5)
        self.now += 86400
        self.store.expire()
        self.assertEqual((self.files(), {r["id"] for r in self.rows()}), (sorted(i + ".ttr" for i in ids[:2]), set(ids[:2])))
        self.assertEqual([p["nickname"] for p in self.table("players")], [None])  # the one who has nothing left is forgotten
        self.assertEqual(self.store.db.execute("SELECT COUNT(*) FROM sent").fetchone()[0], 0)

    def test_leftovers(self):
        self.run_server()
        ids = [self.send(recording(i))[1]["id"] for i in range(2)]
        self.halt()
        folder = os.path.join(self.data, "recordings")
        os.remove(os.path.join(folder, ids[0] + ".ttr"))
        for n in ("f" * 16 + ".ttr", "e" * 16 + ".ttr.tmp"):
            open(os.path.join(folder, n), "wb").close()
        self.run_server()
        self.assertEqual((self.files(), [r["id"] for r in self.rows()]), ([ids[1] + ".ttr"], [ids[1]]))
        self.halt()
        for i in range(20):  # a lost database must not delete every file
            open(os.path.join(folder, f"{i:016x}.ttr"), "wb").close()
        self.run_server()
        self.assertEqual(len(self.files()), 21)
        self.assertIn("nothing was cleaned", self.logs.getvalue())

    def test_no_ip_anywhere(self):
        self.run_server(per_ip=1)
        self.send()
        self.send(recording(1))
        self.send(b"bad")
        self.ask("GET", "/" + IP)
        self.ask("DELETE", "/v1/recordings/" + IP)
        def crash(*_):
            raise RuntimeError(IP)
        self.store.add = crash
        self.refused(self.send(recording(2), ip="192.0.2.1"), "server_error")
        self.halt()
        logs = self.logs.getvalue()
        blob = logs.encode()
        for folder, _, names in os.walk(self.data):
            for n in names:
                with open(os.path.join(folder, n), "rb") as f:
                    blob += n.encode() + f.read()
        for ip in (IP, "192.0.2.1", "127.0.0.1"):
            for form in (ip.encode(), socket.inet_aton(ip), self.store.visitors._key(ip, self.now), self.store.visitors._key(ip, self.now).hex().encode()):
                self.assertNotIn(form, blob)
        self.assertNotIn("Flip", logs)
        lines = [x for x in logs.splitlines() if "ms" in x]
        self.assertEqual(len(lines), 6)
        for line in lines:
            self.assertRegex(line, r"^[-0-9]+T[0-9:]+Z (GET|POST|DELETE) (/v1/recordings(/\{id\})?|other) \d{3} \d+ms$")

    @unittest.skipIf(os.name == "nt", "needs bash")
    def test_notify(self):
        """The real script and the real admin; only docker and curl are replaced."""
        self.run_server()
        with tempfile.TemporaryDirectory() as box:
            def tool(name, text):
                with open(os.path.join(box, name), "w") as f:
                    f.write("#!/bin/bash\n" + text)
                os.chmod(f.name, 0o755)
            tool("docker", f'[ -e {box}/down ] && exit 1\ncd {HERE} && TT_DATA={self.data} exec {sys.executable} "${{@:4}}"\n')
            tool("curl", f'[ -e {box}/offline ] && exit 6\nprintf "%s|" "$@" >> {box}/sent\n')
            env = {**os.environ, "PATH": box + os.pathsep + os.environ["PATH"], "BACKUP_STATE": box}

            def run():
                code = subprocess.run([os.path.join(HERE, "notify.sh")], env=env, capture_output=True).returncode
                path = os.path.join(box, "sent")
                text = ""
                if os.path.exists(path):
                    with open(path, encoding="utf-8") as f:
                        text = f.read()
                    os.remove(path)
                return code, text

            def flag(name, on):
                open(os.path.join(box, name), "w").close() if on else os.remove(os.path.join(box, name))
            one = self.send(recording(1), nickname="Secret", name="Hidden")[1]
            self.assertEqual(run(), (0, ""))  # no topic
            with open(os.path.join(box, "ntfy"), "w") as f:
                f.write("topic\n")
            code, text = run()
            self.assertEqual(code, 0)
            self.assertIn("Title: 1 nouveau clip, 1 nouveau pseudo|", text)
            self.assertIn("vérification : 1 clip, 1 pseudo.|https://ntfy.sh/topic|", text)
            for private in ("Secret", "Hidden", one["id"]):
                self.assertNotIn(private, text)
            self.assertEqual(run(), (0, ""))  # told once
            two, three = (self.send(recording(n))[1] for n in (2, 3))
            flag("offline", True)
            self.assertEqual(run(), (1, ""))
            flag("offline", False)
            flag("down", True)
            self.assertEqual(run(), (1, ""))
            flag("down", False)
            code, text = run()  # told after the failures
            self.assertIn("Title: 2 nouveaux clips|", text)
            self.assertIn("vérification : 3 clips, 1 pseudo.", text)
            token = {"X-TT-Token": one["token"]}
            self.assertEqual(self.ask("PUT", f"/v1/recordings/{one['id']}/nickname", '{"nickname": "Other"}', token)[0], 204)
            code, text = run()  # a changed nickname alone
            self.assertIn("Title: 1 nouveau pseudo|", text)
            self.assertNotIn("Other", text)
            self.assertEqual(run(), (0, ""))
            self.store.approve(one["id"])
            self.assertEqual(run(), (0, ""))
            for got in (one, two, three):
                self.assertEqual(self.drop(got)[0], 204)
            self.assertEqual(run(), (0, ""))
            self.send(recording(4))
            self.assertIn("Title: 1 nouveau clip|", run()[1])

    def test_admin(self):
        self.run_server()
        id = self.send()[1]["id"]
        self.store.db.execute("UPDATE recordings SET name = ?", ("bad\x1b[2J\r\u202ename",))  # as if a check had been missed
        os.environ["TT_DATA"] = self.data
        self.addCleanup(os.environ.pop, "TT_DATA")

        def run(*args):
            out = io.TextIOWrapper(io.BytesIO(), "utf-8", newline="\n")
            with contextlib.redirect_stdout(out):
                result = admin.main(list(args))
                out.flush()
            return result, out.buffer.getvalue().decode()
        for command in (("list",), ("show", id)):
            out = run(*command)[1]
            self.assertIn("bad[2Jname", out)
            self.assertNotRegex(out, "[\x1b\u202e]")
        self.assertNotIn(self.rows()[0]["token"], run("show", id)[1])
        self.assertEqual(run("list", "used")[1], "")
        self.assertIn(id, run("list", "waiting")[1])
        self.assertIn("states:", run("list", "nope")[0])
        for command, state in (("review", "review"), ("refuse", "refused"), ("accept", "accepted")):
            self.assertIsNone(run(command, id)[0])
            self.assertEqual(self.rows()[0]["state"], state)
        self.assertIn("cannot become accepted", run("accept", id)[0])
        self.assertIsNone(run("lesson", "08_flip", id)[0])
        self.assertIn("08_flip", run("show", id)[1])
        self.assertIn("unlink", run("refuse", id)[0])
        self.assertIn("no nickname", run("approve", id)[0])
        self.store.db.execute("UPDATE players SET nickname = 'Bob'")
        self.assertIn(f"not approved: {id} Bob", run("contributors")[1])
        self.assertEqual(run("approve", id)[1], "approved: Bob\n")
        self.assertRegex(run("contributors")[1], r"^ +1 lessons +1 accepted +1 sent  Bob\n$")
        run("unapprove", id)
        self.assertIsNone(self.table("players")[0]["approved"])
        self.assertIn("accepted", run("unlink", "08_flip", id)[1])
        self.assertEqual(run("lesson", "x")[0], admin.__doc__)
        run("pause")
        self.refused(self.send(recording(1)), "paused")
        self.assertIn("paused", run("stats")[1])
        run("resume")
        self.assertEqual(run("show", "nope")[0], "unknown id nope")
        self.assertEqual(run("explode")[0], admin.__doc__)
        run("delete", id)
        self.nothing_stored()


class Community(Case):
    def clip(self, seed, who="a", nickname=None, **k):
        status, got = self.send(recording(seed, 10), install=who * 32, ip=f"192.0.2.{ord(who)}", **({"nickname": nickname} if nickname else {}), **k)
        self.assertEqual(status, 201)
        return got

    def test_accepted_cannot_be_deleted(self):
        self.run_server()
        got = self.clip(0)
        self.store.move(got["id"], "review")
        self.store.move(got["id"], "accepted")
        self.refused(self.drop(got), "accepted")
        self.refused(self.drop({**got, "token": "0" * 64}), "not_found")
        self.store.link("08_flip", [got["id"]])
        self.refused(self.drop(got), "accepted")
        self.assertEqual((len(self.files()), self.table("players")[0]["sent"]), (1, 1))
        self.store.delete(got["id"])
        self.nothing_stored()
        self.assertEqual((self.table("lessons"), self.table("lesson_clips"), self.table("players")), ([], [], []))
        for state in ("review", "refused"):
            got = self.clip(1)
            self.store.move(got["id"], state)
            self.assertEqual(self.drop(got)[0], 204)

    def test_moves(self):
        self.run_server()
        id = self.clip(0)["id"]
        def no(work, *args):
            before = self.rows(), self.table("lessons"), self.table("lesson_clips")
            with self.assertRaises(st.Wrong):
                work(*args)
            self.assertEqual(before, (self.rows(), self.table("lessons"), self.table("lesson_clips")))
        self.store.move(id, "refused")
        no(self.store.move, id, "refused")
        no(self.store.link, "x", [id])
        self.store.move(id, "accepted")
        no(self.store.move, id, "review")
        other = self.clip(1)["id"]
        no(self.store.link, "x", [other, "0" * 16])  # all or nothing
        no(self.store.link, "Bad key", [other])
        no(self.store.unlink, "x", other)
        self.store.link("x", [id, other])
        self.store.link("y", [id])
        self.store.link("y", [id])
        for state in ("review", "accepted", "refused"):
            no(self.store.move, id, state)
        self.store.unlink("x", id)
        self.assertEqual({r["id"]: r["state"] for r in self.rows()}, {id: "used", other: "used"})
        self.store.unlink("y", id)
        self.assertEqual({r["id"]: r["state"] for r in self.rows()}, {id: "accepted", other: "used"})
        self.assertEqual([x["key"] for x in self.table("lessons")], ["x"])

    def test_forget_nickname(self):
        self.run_server()
        mine = [self.clip(i, "a", "Bob") for i in range(3)]
        self.clip(3, "b", "Eve")
        self.store.approve(mine[0]["id"])
        self.store.move(mine[1]["id"], "accepted")
        self.store.link("x", [mine[2]["id"]])
        self.assertEqual([p["nickname"] for p in self.ask("GET", "/v1/contributors")[1]["contributors"]], ["Bob"])
        self.refused(self.drop({**mine[0], "token": "0" * 64}, what="/nickname"), "not_found")
        self.assertEqual(self.drop(mine[2], what="/nickname"), (204, None))
        self.assertEqual(self.ask("GET", "/v1/contributors")[1], {"contributors": [], "lessons": {}})  # at once, not in 60 seconds
        self.assertEqual([r["nickname"] for r in self.rows()], [None, None, None, "Eve"])
        self.assertEqual({(p["nickname"], p["approved"], p["sent"]) for p in self.table("players")}, {(None, None, 3), ("Eve", None, 1)})
        self.assertEqual([r["state"] for r in self.rows()], ["waiting", "accepted", "used", "waiting"])
        self.halt()
        for n in os.listdir(self.data):
            if os.path.isfile(os.path.join(self.data, n)):
                with open(os.path.join(self.data, n), "rb") as f:
                    self.assertNotIn(b"Bob", f.read())

    def rename(self, got, name, **k):
        return self.ask("PUT", f"/v1/recordings/{got['id']}/nickname", json.dumps({"nickname": name}), {"X-TT-Token": got["token"]}, **k)

    def nick(self, got):
        return tuple(self.status([[got["id"], got["token"]]])[1]["nick"].values())[:4]

    def test_nickname_limit(self):
        self.run_server(burst=1000)
        got = self.clip(0, "a", "One")
        left = lambda: self.status([[got["id"], got["token"]]])[1]["nick"]["left"]
        self.assertEqual(left(), 2)
        self.clip(1, "b", "Eve")
        self.assertEqual(self.rename(got, "One")[0], 204)  # the same: not a change
        self.refused(self.rename(got, "Eve"), "nick_taken")  # nothing changed either
        self.assertEqual(left(), 2)
        self.assertEqual(self.drop(got, what="/nickname")[0], 204)
        self.assertEqual(self.drop(got, what="/nickname")[0], 204)  # nothing left to erase
        self.assertEqual(left(), 1)
        self.assertEqual(self.rename(got, "Two")[0], 204)
        self.refused(self.rename(got, "Three"), "nick_limit")
        self.assertEqual(self.nick(got), ("Two", "", "", ""))
        self.clip(2, "a", "Three")  # the clip is kept, not the nickname
        self.assertEqual(self.nick(got), ("Two", "", "Three", "limit"))
        self.assertEqual(self.drop(got, what="/nickname")[0], 204)  # always possible
        self.assertEqual((self.nick(got), left()), (("", "", "", ""), 0))
        self.refused(self.rename(got, "Two"), "nick_limit")
        self.now += st.DAY
        self.assertEqual((left(), self.rename(got, "Two")[0], left()), (3, 204, 2))

    def test_nickname_limit_new_start(self):
        self.run_server(names=1)
        got = self.clip(0, "a", "One")
        self.assertEqual(self.drop(got)[0], 204)  # nothing left of this player
        got = self.clip(1, "a", "Two")
        self.assertEqual(self.nick(got), ("", "", "Two", "limit"))

    def test_change_nickname(self):
        self.run_server(burst=1000, names=100)
        bob, eve = self.clip(0, "a", "Bob"), self.clip(1, "b")
        self.assertEqual(self.nick(bob), ("Bob", "", "", ""))
        self.store.approve(bob["id"])
        self.store.link("x", [bob["id"]])
        self.assertEqual(self.nick(eve), ("", "", "", ""))
        for taken in ("Bob", "BOB", " b ob ", "\uff22ob"):
            self.refused(self.rename(eve, taken), "nick_taken")
        self.assertEqual(self.nick(eve), ("", "", "", ""))
        self.assertEqual(self.rename(bob, " Bobby "), (204, None))
        self.assertEqual(self.nick(bob), ("Bobby", "Bob", "", ""))
        self.assertEqual([p["nickname"] for p in self.board()], ["Bob"])  # nothing changes before the admin says so
        self.assertEqual(self.ask("GET", "/v1/contributors")[1]["lessons"], {"x": ["Bob"]})
        for taken in ("bob", "bobby"):  # the one shown and the one asked for are both his
            self.refused(self.rename(eve, taken), "nick_taken")
        self.store.approve(bob["id"])
        self.assertEqual([p["nickname"] for p in self.board()], ["Bobby"])
        self.assertEqual(self.ask("GET", "/v1/contributors")[1]["lessons"], {"x": ["Bobby"]})
        self.assertEqual(self.rename(eve, "Bob")[0], 204)  # free again
        self.assertEqual(self.store.refuse_nickname(eve["id"]), "Bob")
        self.assertEqual(self.nick(eve), ("", "", "Bob", "checked"))
        with self.assertRaises(st.Wrong):
            self.store.refuse_nickname(eve["id"])
        self.assertEqual(self.rename(eve, "Eve")[0], 204)
        self.assertEqual(self.nick(eve), ("Eve", "", "", ""))
        self.rename(bob, "Rude")
        self.store.refuse_nickname(bob["id"])
        self.assertEqual(self.nick(bob), ("Bobby", "Bobby", "Rude", "checked"))  # the one shown stays
        self.store.refuse_nickname(bob["id"])
        self.assertEqual((self.nick(bob), self.board()), (("", "", "Bobby", "checked"), []))
        self.rename(bob, "Bobby")
        self.assertEqual(self.drop(bob, what="/nickname")[0], 204)
        self.assertEqual(self.nick(bob), ("", "", "", ""))
        self.assertEqual(self.rename(bob, "Bobby")[0], 204)  # given again after erasing it: checked again
        self.assertEqual((self.nick(bob), self.board()), (("Bobby", "", "", ""), []))
        self.refused(self.rename({**bob, "token": "0" * 64}, "X"), "not_found")
        for bad in ("", "  ", "\u200b", "x" * 33, "a\nb", "\u202ex", 5, None, "\ud800"):
            with self.subTest(bad):
                self.refused(self.rename(bob, bad), "bad_info")
        path, token = f"/v1/recordings/{bob['id']}/nickname", {"X-TT-Token": bob["token"]}
        self.refused(self.ask("PUT", path, b'{"nickname":"a","x":1}', token), "bad_info")
        self.refused(self.ask("PUT", path, b"{", token), "bad_request")
        self.refused(self.ask("PUT", path, b" " * 1025, token), "too_big")
        self.refused(self.ask("PUT", path[:-9], b"{}", token), "not_found")
        self.store.pause(True)
        self.refused(self.rename(bob, "Y"), "paused")
        self.assertEqual(self.nick(bob), ("Bobby", "", "", ""))
        self.assertNotIn("error", self.logs.getvalue())

    def test_same_nickname_together(self):
        self.run_server()
        clips = [self.clip(i, who) for i, who in enumerate("abcdef")]
        with concurrent.futures.ThreadPoolExecutor(6) as pool:
            got = sorted(s for s, _ in pool.map(lambda c: self.rename(c, "Zed"), clips))
        self.assertEqual(got, [204] + [409] * 5)

    def test_old_database(self):
        db = sqlite3.connect(os.path.join(self.data, "recordings.db"))
        db.execute("CREATE TABLE players(install TEXT PRIMARY KEY, nickname TEXT, approved TEXT, sent INTEGER NOT NULL)")
        db.execute("INSERT INTO players VALUES('x', 'Ann', 'Ann', 2)")
        db.commit()
        db.close()
        self.run_server()
        self.assertEqual([p["nickname"] for p in self.board()], ["Ann"])
        self.assertEqual([p["refused"] for p in self.table("players")], [None])

    def test_status(self):
        self.run_server()
        a, b, c = self.clip(0), self.clip(1), self.clip(2, "b")
        self.store.link("x", [a["id"], c["id"]])
        self.store.link("b_lesson", [a["id"]])
        self.store.link("not_mine", [c["id"]])
        pair = lambda g: [g["id"], g["token"]]
        self.assertEqual(self.status([pair(a), pair(b), [c["id"], "0" * 64], ["f" * 16, "x"], ["\ud800", "\ud800"]]),
                         (200, {"clips": {a["id"]: "used", b["id"]: "waiting", c["id"]: "gone", "f" * 16: "gone", "\ud800": "gone"}, "lessons": ["b_lesson", "x"], "uses": {a["id"]: ["b_lesson", "x"]}, "nick": {"name": "", "shown": "", "refused": "", "why": "", "left": 3}}))
        self.assertEqual(self.status([pair(a), [a["id"], "bad"]])[1]["clips"], {a["id"]: "used"})
        self.assertEqual(self.status([]), (200, {"clips": {}, "lessons": [], "uses": {}}))
        self.assertEqual(self.status([pair(a)] * 100)[0], 200)
        self.refused(self.status([pair(a)] * 101), "bad_request")
        for bad in (b"", b"[]", b"{}", b"{", b"\xff", b'{"clips":{}}', b'{"clips":[["a"]]}', b'{"clips":[["a",1]]}', b'{"clips":["ab"]}', b'{"clips":[],"x":1}', b"[" * 9000):
            with self.subTest(bad[:20]):
                self.refused(self.ask("POST", "/v1/status", bad), "bad_request")
        self.refused(self.ask("POST", "/v1/status", b" " * 16385), "too_big")
        self.assertEqual(sum(s["count"] for s in self.table("sent") if s["who"]), 3)
        self.assertNotIn("error", self.logs.getvalue())

    def test_contributors(self):
        self.run_server(per_install=50)
        first = {}
        for who, name, sent, accepted, lessons in (("a", "Many", 9, 0, 0), ("b", "Good", 3, 2, 0), ("c", "Best", 1, 1, 1), ("d", "Hidden", 3, 3, 3), ("e", None, 2, 2, 1), ("f", "Less", 4, 2, 0)):
            clips = [self.clip(1000 * ord(who) + i, who, name)["id"] for i in range(sent)]
            first[who] = clips[0]
            for id in clips[:accepted]:
                self.store.move(id, "accepted")
            for i in range(lessons):
                self.store.link(f"{who}_{i}", clips[:1])
            if name and name != "Hidden":
                self.store.approve(clips[0])
        self.assertEqual(self.board(), [{"nickname": "Best", "sent": 1, "accepted": 1, "lessons": 1}, {"nickname": "Less", "sent": 4, "accepted": 2, "lessons": 0},
                                        {"nickname": "Good", "sent": 3, "accepted": 2, "lessons": 0}, {"nickname": "Many", "sent": 9, "accepted": 0, "lessons": 0}])
        self.store.link("c_0", [first["b"]])
        self.board()
        self.assertEqual(self.ask("GET", "/v1/contributors")[1]["lessons"], {"c_0": ["Best", "Good"]})  # neither the hidden one nor the anonymous one
        self.store.unlink("c_0", first["b"])
        self.clip(1, "c", "Rude")  # a new nickname needs a new approval, the old one stays until then
        self.assertIn("Best", [p["nickname"] for p in self.board()])
        self.assertNotIn("Rude", [p["nickname"] for p in self.board()])
        self.clip(2, "c")  # no nickname on one clip: the player's does not change
        self.assertEqual([p["nickname"] for p in self.table("players") if p["approved"] == "Best"], ["Rude"])
        for i, other in enumerate(("GOOD", "g ood", "\uff27ood", "Go\u200bod")):
            self.clip(10 + i, "d", other)  # taken: the clip is kept, not the nickname
            self.assertEqual([(p["nickname"], p["refused"], p["why"]) for p in self.table("players") if p["sent"] == 4 + i and p["why"]], [("Hidden", other, "taken")])
        self.assertEqual(self.store.approve(first["b"]), "Good")  # again, for the same player
        self.store.approve(first["b"], False)
        self.assertNotIn("Good", [p["nickname"] for p in self.board()])
        self.store.approve(first["d"])
        self.assertEqual(self.board()[0]["accepted"], 3)

    def test_contributors_cache(self):
        self.run_server()
        id = self.clip(0, "a", "Bob")["id"]
        self.assertEqual(self.ask("GET", "/v1/contributors")[1], {"contributors": [], "lessons": {}})
        self.store.approve(id)
        self.now += 59
        self.assertEqual(self.ask("GET", "/v1/contributors")[1], {"contributors": [], "lessons": {}})
        self.now += 1
        self.assertEqual(self.ask("GET", "/v1/contributors")[1], {"contributors": [{"nickname": "Bob", "sent": 1, "accepted": 0, "lessons": 0}], "lessons": {}})

    def test_first_100(self):
        self.run_server()
        self.store.db.executemany("INSERT INTO players(install, nickname, approved, sent) VALUES(?, ?, ?, ?)", [(f"{i:x}", f"P{i}", f"P{i}", i) for i in range(150)])
        self.assertEqual([p["sent"] for p in self.board()], list(range(149, 49, -1)))

    def test_restart(self):
        self.run_server()
        got = self.clip(0, "a", "Bob")
        self.store.approve(got["id"])
        self.store.link("x", [got["id"]])
        before = self.board(), self.status([[got["id"], got["token"]]])
        self.run_server()
        self.assertEqual((self.board(), self.status([[got["id"], got["token"]]])), before)
        self.refused(self.drop(got), "accepted")


class Process(Case):
    def test_killed_and_restarted(self):
        """The real program: killed without warning in the middle of uploads, then started again."""
        with socket.create_server(("127.0.0.1", 0)) as s:
            self.port = s.getsockname()[1]
        env = {**os.environ, "TT_DATA": self.data, "TT_PORT": str(self.port), "TT_PER_INSTALL": "1000", "TT_PER_IP": "1000", "TT_SENDS_INSTALL": "1000", "TT_SENDS_IP": "1000", "TT_BURST": "1000", "TT_PER_MINUTE": "1000"}

        def launch():
            p = subprocess.Popen([sys.executable, os.path.join(HERE, "api.py")], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            self.addCleanup(p.stdout.close)
            self.addCleanup(p.kill)
            self.assertTrue(any("listening" in line for line in iter(p.stdout.readline, "")))  # after "cleaned 1 leftovers", sometimes
            return p
        p, accepted, files = launch(), [], [recording(i) for i in range(200)]

        def flood(k):
            for f in files[k::4]:
                try:
                    status, got = self.send(f)
                except (OSError, http.client.HTTPException):
                    return
                if status == 201:
                    accepted.append(got)
        threads = [threading.Thread(target=flood, args=(k,)) for k in range(4)]
        for t in threads:
            t.start()
        while len(accepted) < 10:
            time.sleep(.01)
        p.kill()
        p.wait()
        for t in threads:
            t.join()
        self.assertLess(len(accepted), 200)
        p = launch()
        ids = {r["id"] for r in self.rows()}
        self.assertEqual({n[:-4] for n in self.files()}, ids)
        self.assertLessEqual({a["id"] for a in accepted}, ids)  # what was answered 201 is still there
        self.assertEqual(self.ask("DELETE", "/v1/recordings/" + accepted[0]["id"], headers={"X-TT-Token": accepted[0]["token"]})[0], 204)
        p.kill()
        out = p.stdout.read()
        self.assertNotIn("Traceback", out)
        self.assertNotIn("127.0.0.1", out)


if __name__ == "__main__":
    unittest.main()
