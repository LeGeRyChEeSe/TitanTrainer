"""Files, database, limits and checks of the recordings server. No HTTP here."""
import base64
import collections
import contextlib
import dataclasses
import errno
import hashlib
import hmac
import ipaddress
import json
import math
import os
import re
import secrets
import sqlite3
import struct
import sys
import threading
import time
import unicodedata

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(1, os.path.join(os.path.dirname(HERE), "recordings"))
import ttr  # noqa: E402  (same relative place in the repo and in the image)

DAY = 86400
MAX_INFO = 4096
CODES = {  # stable: the plugin translates them
    "bad_request": 400, "bad_info": 400, "bad_file": 400, "too_long": 400, "incomplete": 400, "old_terms": 403, "not_found": 404,
    "timeout": 408, "duplicate": 409, "accepted": 409, "nick_taken": 409, "length_required": 411, "too_big": 413,
    "quota_install": 429, "quota_ip": 429, "quota_sends": 429, "quota_total": 429, "nick_limit": 429, "too_fast": 429, "too_many_attempts": 429,
    "server_error": 500, "paused": 503, "busy": 503, "full": 507,
}
ID, TOKEN, LESSON = re.compile("[0-9a-f]{16}"), re.compile("[0-9a-f]{64}"), re.compile("[a-z0-9_-]{1,64}")
STATES = ("waiting", "review", "accepted", "used", "refused")
TAKEN = "('accepted', 'used')"  # these stay for ever, and only the admin can delete them
MOVES = {"review": ("waiting", "refused"), "accepted": ("waiting", "review", "refused"), "refused": ("waiting", "review", "accepted")}  # to: from
SCHEMA = """
CREATE TABLE IF NOT EXISTS recordings(
    id TEXT PRIMARY KEY, received TEXT NOT NULL, name TEXT NOT NULL, situation TEXT, difficulty INTEGER NOT NULL, nickname TEXT,
    platform TEXT NOT NULL, language TEXT NOT NULL, terms INTEGER NOT NULL, size INTEGER NOT NULL, seconds REAL NOT NULL, map TEXT NOT NULL,
    sha256 TEXT NOT NULL, first INTEGER NOT NULL, last INTEGER NOT NULL, token TEXT NOT NULL, install TEXT NOT NULL,
    state TEXT NOT NULL DEFAULT 'waiting', UNIQUE(sha256, first, last));
CREATE INDEX IF NOT EXISTS by_day ON recordings(received, state);
CREATE INDEX IF NOT EXISTS by_install ON recordings(install, state);
CREATE TABLE IF NOT EXISTS players(install TEXT PRIMARY KEY, nickname TEXT, approved TEXT, sent INTEGER NOT NULL, refused TEXT, why TEXT); -- approved: the one shown; nickname: the one asked for; refused: the last one that could not be, why: taken, limit or checked
CREATE TABLE IF NOT EXISTS lessons(key TEXT PRIMARY KEY, added TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS lesson_clips(lesson TEXT NOT NULL, clip TEXT NOT NULL, PRIMARY KEY(clip, lesson));
CREATE TABLE IF NOT EXISTS sent(day TEXT NOT NULL, who TEXT NOT NULL, count INTEGER NOT NULL, PRIMARY KEY(day, who));
"""


@dataclasses.dataclass
class Settings:
    """Each field is read from the environment as TT_<FIELD>."""
    data: str = "/data"
    port: int = 8080
    terms: int = 1
    max_bytes: int = ttr.MAX_FILE
    max_seconds: int = ttr.MAX_TICKS // ttr.RATE
    per_install: int = 5  # clips received today and still there: deleting one gives its place back
    per_ip: int = 10
    per_day: int = 300
    sends_install: int = 50  # uploads of the day, deleted or not
    sends_ip: int = 100
    sends_day: int = 1000
    names: int = 3  # changes of nickname of the day for one install: given, changed or erased
    burst: int = 10  # POST and DELETE per IP: this many at once, then one every `refill` seconds
    refill: int = 6
    per_minute: int = 60  # uploads from everybody
    attempts: int = 60  # refused requests per IP and per hour
    max_ips: int = 20000  # IPs remembered at the same time
    max_data: int = 10 << 30
    keep_days: int = 365  # 0: forever
    trust_cf: int = 1  # 1: the client IP is in CF-Connecting-IP
    workers: int = 16
    timeout: int = 20  # seconds to receive a whole request

    def __post_init__(self):
        self.max_bytes = min(self.max_bytes, ttr.MAX_FILE)
        self.max_seconds = min(self.max_seconds, ttr.MAX_TICKS // ttr.RATE)

    @classmethod
    def from_env(cls):
        env = {f.name: os.environ.get("TT_" + f.name.upper()) for f in dataclasses.fields(cls)}
        return cls(**{k: v if k == "data" else int(v) for k, v in env.items() if v})


class Refused(Exception):
    def __init__(self, code, wait=None):
        super().__init__(code)
        self.code, self.status, self.wait = code, CODES[code], wait  # wait: seconds before trying again


class Wrong(ValueError):
    """An admin command that makes no sense, with the reason."""


def log(line):
    sys.stdout.write(time.strftime("%Y-%m-%dT%H:%M:%SZ ", time.gmtime()) + line + "\n")
    sys.stdout.flush()


# --- what players send

def _clean(text):
    # Lone surrogates cannot be stored; line separators and direction overrides only serve to fool a reader.
    return not any(unicodedata.category(c) in ("Cc", "Cs", "Zl", "Zp") or c in "\u202a\u202b\u202c\u202d\u202e\u2066\u2067\u2068\u2069" for c in text)


def _once(pairs):
    out = dict(pairs)
    if len(out) != len(pairs):
        raise ValueError("repeated key")
    return out


def parse_info(header):
    """The X-TT-Info header as a checked dict; optional texts that are missing or empty are None."""
    if len(header) > MAX_INFO * 4 // 3 + 4 or not re.fullmatch(r"[A-Za-z0-9_-]+={0,2}", header):
        raise Refused("bad_info")
    try:
        raw = header.rstrip("=")
        raw = base64.urlsafe_b64decode(raw + "=" * (-len(raw) % 4))
        info = json.loads(raw.decode("utf-8"), object_pairs_hook=_once)
    except (ValueError, RecursionError):
        raise Refused("bad_info") from None
    if len(raw) > MAX_INFO or not isinstance(info, dict) or info.keys() - {"install", "name", "situation", "difficulty", "nickname", "platform", "language", "consent"}:
        raise Refused("bad_info")

    def text(key, longest, optional=False):
        v = info.get(key, "" if optional else None)
        if not isinstance(v, str) or len(v) > longest or not _clean(v) or not (v.strip() or optional):
            raise Refused("bad_info")
        return v.strip() or None

    out = {"name": text("name", 60), "situation": text("situation", 300, True), "nickname": text("nickname", 32, True)}
    for key, pattern in (("install", "[0-9a-f]{32}"), ("platform", "epic|steam"), ("language", "[a-z]{2}")):
        out[key] = text(key, 32)
        if not re.fullmatch(pattern, info[key]):
            raise Refused("bad_info")
    for key in ("difficulty", "consent"):
        if type(info.get(key)) is not int:
            raise Refused("bad_info")
        out[key] = info[key]
    if not 1 <= out["difficulty"] <= 5:
        raise Refused("bad_info")
    return out


def id_of(token):
    """The player makes the token and knows the id before sending: the clip can be deleted even if our answer never arrives."""
    return hashlib.sha256(b"id" + token.encode()).hexdigest()[:16]


def parse_clips(body):
    """[(id, token)] of a status request."""
    try:
        got = json.loads(body.decode("utf-8"), object_pairs_hook=_once)
    except (ValueError, RecursionError):
        raise Refused("bad_request") from None
    clips = got.get("clips") if isinstance(got, dict) and len(got) == 1 else None
    if not isinstance(clips, list) or len(clips) > 100 or not all(isinstance(c, list) and len(c) == 2 and all(isinstance(t, str) for t in c) for c in clips):
        raise Refused("bad_request")
    return clips


def parse_nickname(body):
    """The nickname of a request to change it."""
    try:
        got = json.loads(body.decode("utf-8"), object_pairs_hook=_once)
    except (ValueError, RecursionError):
        raise Refused("bad_request") from None
    name = got.get("nickname") if isinstance(got, dict) and len(got) == 1 else None
    if not isinstance(name, str) or len(name) > 32 or not _clean(name) or not same_name(name):
        raise Refused("bad_info")
    return name.strip()


def same_name(nickname):
    """Equal for names that a reader would take for the same: case, spaces, full-width letters, invisible characters."""
    return "".join(c for c in unicodedata.normalize("NFKC", nickname).casefold() if unicodedata.category(c) != "Cf" and not c.isspace())


def scrub(data, max_seconds):
    """(file to store, its header, SHA-256 of the columns). Checks everything; the columns stay byte for byte the same."""
    try:
        header, _ = ttr.read(data)
        if not all(_clean(header.get(k, "")) for k in ttr.TEXTS if k not in ("name", "created")):
            raise ttr.BadFile("text")
        # Only known keys: anything else could carry what the player never agreed to send.
        header = {k: header[k] for k in ("format", "rate", "count", "from", "to", *ttr.TEXTS, *ttr.NUMBERS, "columns") if k in header}
        header["name"] = header["created"] = ""
        text = json.dumps(header, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
        columns = data[8 + struct.unpack("<I", data[4:8])[0]:]
        out = b"TTR1" + struct.pack("<I", len(text)) + text + columns
        ttr.read_header(out)
    except (ValueError, ArithmeticError):  # Arithmetic: a huge whole number in the header overflows in ttr.py
        raise Refused("bad_file") from None
    if header["count"] > max_seconds * ttr.RATE:
        raise Refused("too_long")
    return out, header, hashlib.sha256(columns).hexdigest()


# --- what is kept

class Visitors:
    """What is counted by IP. Memory only, under a salt that changes every UTC day: nothing about an IP outlives the day or a restart."""

    def __init__(self, settings):
        self.s, self.lock, self.day, self.uploads = settings, threading.Lock(), None, collections.deque(maxlen=max(settings.per_minute, 1))

    def turn(self, now):
        with self.lock:
            self._turn(now)

    def _turn(self, now):
        if self.day != now // DAY:
            # sends and online are bounded by the uploads accepted in a day; tries and buckets by _room().
            self.day, self.salt, self.hour = now // DAY, secrets.token_bytes(32), None
            self.sends, self.online, self.buckets = {}, {}, {}
        if self.hour != now // 3600:
            self.hour, self.tries = now // 3600, {}

    def _key(self, ip, now):
        self._turn(now)
        try:
            a = ipaddress.ip_address(ip)
            if a.version == 6:  # one home owns a whole /64
                a = a.ipv4_mapped or ipaddress.ip_network((int(a) >> 64 << 64, 64))
            ip = str(a)
        except ValueError:
            pass
        return hmac.digest(self.salt, ip.encode(), "sha256")

    def _room(self, table):
        while len(table) > self.s.max_ips:
            del table[next(iter(table))]  # the one not seen for the longest time

    def hurry(self, ip, now):
        """One token of this IP's bucket, or too_fast."""
        with self.lock:
            key = self._key(ip, now)
            tokens, last = self.buckets.pop(key, (self.s.burst, now))
            tokens = min(self.s.burst, tokens + max(0, now - last) / self.s.refill)
            self.buckets[key] = (tokens - 1 if tokens >= 1 else tokens, now)  # put back last: the order is the age
            self._room(self.buckets)
            if tokens < 1:
                raise Refused("too_fast", max(1, math.ceil((1 - tokens) * self.s.refill)))

    def crowd(self, now):
        """At most per_minute uploads from everybody in any 60 seconds."""
        with self.lock:
            if self.uploads and now < self.uploads[-1]:  # the clock was set back
                self.uploads.clear()
            if len(self.uploads) == self.uploads.maxlen and now - self.uploads[0] < 60:
                raise Refused("too_fast", math.ceil(60 - (now - self.uploads[0])))
            self.uploads.append(now)

    def attempt(self, ip, now):
        """Counted before the work, so that simultaneous requests cannot pass together; given back by forgive()."""
        with self.lock:
            key = self._key(ip, now)
            tries = self.tries.pop(key, 0)
            self.tries[key] = min(tries + 1, self.s.attempts)
            self._room(self.tries)
            if tries >= self.s.attempts:
                raise Refused("too_many_attempts")

    def forgive(self, ip, now):
        with self.lock:
            key = self._key(ip, now)
            left = self.tries.pop(key, 0) - 1
            if left > 0:
                self.tries[key] = left

    def check(self, ip, now):
        with self.lock:
            key = self._key(ip, now)
            if self.sends.get(key, 0) >= self.s.sends_ip:
                raise Refused("quota_sends")
            if len(self.online.get(key, ())) >= self.s.per_ip:
                raise Refused("quota_ip")

    def sent(self, ip, now, id):
        with self.lock:
            key = self._key(ip, now)
            self.sends[key] = self.sends.get(key, 0) + 1
            self.online.setdefault(key, set()).add(id)

    def deleted(self, ip, now, id):
        """Only the IP that sent a clip gets its place back: ids are remembered, not just counted."""
        with self.lock:
            self.online.get(self._key(ip, now), set()).discard(id)


class Store:
    def __init__(self, settings, clock=time.time):
        self.s, self.clock, self.lock, self.visitors = settings, clock, threading.RLock(), Visitors(settings)
        self.board = (None, [])
        self.folder, self.base = os.path.join(settings.data, "recordings"), os.path.join(settings.data, "recordings.db")
        os.makedirs(self.folder, mode=0o700, exist_ok=True)
        self.key = self._server_key()
        self.db = sqlite3.connect(self.base, timeout=10, isolation_level=None, check_same_thread=False)
        self.db.row_factory = sqlite3.Row
        # FULL: a row that was answered 201 survives a power cut. secure_delete: deleted text is really erased.
        for pragma in ("journal_mode=WAL", "synchronous=FULL", "secure_delete=ON"):
            self.db.execute("PRAGMA " + pragma)
        self.db.executescript(SCHEMA)
        with self.change() as db:  # a database made before these columns
            have = {r["name"] for r in db.execute("PRAGMA table_info(players)")}
            for column in ("refused", "why"):
                if column not in have:
                    db.execute(f"ALTER TABLE players ADD COLUMN {column} TEXT")

    def close(self):
        with self.lock:
            self.db.close()

    @contextlib.contextmanager
    def change(self):
        """All or nothing, and alone: IMMEDIATE also keeps out the admin commands, which run in another process."""
        with self.lock:
            self.db.execute("BEGIN IMMEDIATE")
            try:
                yield self.db
                self.db.execute("COMMIT")
            except BaseException:
                if self.db.in_transaction:
                    self.db.execute("ROLLBACK")
                raise

    def _server_key(self):
        path = os.path.join(self.s.data, "server.key")
        if not os.path.exists(path):
            self._write(path, secrets.token_bytes(32))
        with open(path, "rb") as f:
            key = f.read()
        if len(key) != 32:
            raise SystemExit("server.key is damaged: delete it to get a new one")
        return key

    @staticmethod
    def _write(path, data):
        """All or nothing, even if the power goes."""
        part = path + ".tmp"
        try:
            with open(os.open(part, os.O_WRONLY | os.O_CREAT | os.O_TRUNC | getattr(os, "O_BINARY", 0), 0o600), "wb") as f:
                f.write(data)
                f.flush()
                os.fsync(f.fileno())
            os.replace(part, path)
        except OSError as e:
            with contextlib.suppress(OSError):
                os.remove(part)
            if e.errno in (errno.ENOSPC, errno.EDQUOT):
                raise Refused("full") from None
            raise
        if os.name == "posix":
            folder = os.open(os.path.dirname(path), os.O_RDONLY)
            try:
                os.fsync(folder)
            finally:
                os.close(folder)

    def path(self, id):
        return os.path.join(self.folder, id + ".ttr")

    def today(self, back=0):
        return time.strftime("%Y-%m-%d", time.gmtime(self.clock() - back * DAY))

    @property
    def paused(self):
        return os.path.exists(os.path.join(self.s.data, "paused"))

    def pause(self, on):
        path = os.path.join(self.s.data, "paused")
        if on:
            open(path, "w").close()
        elif self.paused:
            os.remove(path)

    def size(self):
        with self.lock:
            files = self.db.execute("SELECT COALESCE(SUM(size), 0) FROM recordings").fetchone()[0]
        return files + sum(os.path.getsize(self.base + end) for end in ("", "-wal", "-shm") if os.path.exists(self.base + end))

    def _install(self, install):
        return hmac.new(self.key, install.encode(), "sha256").hexdigest()

    def check_limits(self, install, ip, size):
        """Also called before the body is read, to refuse early; only the call made by add() decides."""
        install, today = self._install(install), self.today()
        with self.lock:
            sends = dict(self.db.execute("SELECT who, count FROM sent WHERE day = ? AND who IN (?, '')", (today, install)).fetchall())
            mine, all = self.db.execute("SELECT COALESCE(SUM(install = ?), 0), COUNT(*) FROM recordings WHERE received = ?", (install, today)).fetchone()
            # quota_sends first: deleting a clip helps against quota_install and quota_ip, not against this one.
            if sends.get(install, 0) >= self.s.sends_install:
                raise Refused("quota_sends")
            if mine >= self.s.per_install:
                raise Refused("quota_install")
            self.visitors.check(ip, self.clock())
            if all >= self.s.per_day or sends.get("", 0) >= self.s.sends_day:
                raise Refused("quota_total")
            if self.size() + size > self.s.max_data:
                raise Refused("full")

    def add(self, info, ip, data, header, sha, token):
        """One at a time, from the checks to the commit: quotas cannot be passed by sending together."""
        id, install, day = id_of(token), self._install(info["install"]), self.today()
        row = {"id": id, "received": day, **{k: info[k] for k in ("name", "situation", "difficulty", "nickname", "platform", "language")}, "terms": info["consent"],
               "size": len(data), "seconds": round((header["to"] - header["from"]) / ttr.RATE, 2), "map": header.get("map", ""), "sha256": sha, "first": header["from"], "last": header["to"],
               "token": hashlib.sha256(token.encode()).hexdigest(), "install": install}
        with self.lock:
            try:
                with self.change() as db:
                    if self._own(id, token):
                        return id
                    if db.execute("SELECT 1 FROM recordings WHERE id = ? OR (sha256 = ? AND first = ? AND last = ?)", (id, sha, row["first"], row["last"])).fetchone():
                        raise Refused("duplicate")
                    self.check_limits(info["install"], ip, len(data))
                    db.execute(f"INSERT INTO recordings({', '.join(row)}) VALUES({', '.join('?' * len(row))})", tuple(row.values()))
                    for who in (install, ""):
                        db.execute("INSERT INTO sent VALUES(?, ?, 1) ON CONFLICT DO UPDATE SET count = count + 1", (day, who))
                    db.execute("INSERT INTO players(install, sent) VALUES(?, 1) ON CONFLICT DO UPDATE SET sent = sent + 1", (install,))
                    # Without a nickname, the player's stays as it is. With one that is taken, the clip is welcome all the same.
                    if (name := info["nickname"]) and (why := self._rename(install, name)):
                        db.execute("UPDATE players SET refused = ?, why = ? WHERE install = ?", (name, why, install))
                        db.execute("UPDATE recordings SET nickname = NULL WHERE id = ?", (id,))
                    self._write(self.path(id), data)  # a crash before the commit leaves a file without a row: removed by clean()
            except BaseException:
                with contextlib.suppress(OSError):
                    os.remove(self.path(id))
                raise
            self.visitors.sent(ip, self.clock(), id)
        return id

    def known(self, token):
        """The id of a clip already received: the player did not get our answer and sends it again."""
        with self.lock:
            return id_of(token) if self._own(id_of(token), token) else None

    def _own(self, id, token):
        """The row, if the token is the right one. Unknown ids and wrong tokens take the same path."""
        row = self.db.execute("SELECT * FROM recordings WHERE id = ?", (id,)).fetchone() if ID.fullmatch(id) else None
        shown = hashlib.sha256(token.encode("utf-8", "replace")).hexdigest()
        return row if hmac.compare_digest(shown, row["token"] if row else "0" * 64) and row else None

    def _forget(self, id):
        """Inside change(): the row and what only existed through it. A player without any clip could no longer ask for anything: nothing is kept."""
        install = self._row(id)["install"]
        self.db.execute("DELETE FROM lesson_clips WHERE clip = ?", (id,))
        self.db.execute("DELETE FROM lessons WHERE key NOT IN (SELECT lesson FROM lesson_clips)")
        self.db.execute("DELETE FROM recordings WHERE id = ?", (id,))
        self.db.execute("DELETE FROM players WHERE install = ? AND NOT EXISTS (SELECT 1 FROM recordings r WHERE r.install = players.install)", (install,))

    def _unlink(self, id):
        with contextlib.suppress(FileNotFoundError):
            os.remove(self.path(id))

    def withdraw(self, id, token, ip):
        """Deletion by the player."""
        with self.lock:
            with self.change() as db:
                row = self._own(id, token)
                if not row:
                    raise Refused("not_found")
                if row["state"] in ("accepted", "used"):
                    raise Refused("accepted")
                db.execute("UPDATE players SET sent = sent - 1 WHERE install = ?", (row["install"],))
                self._forget(id)
            self.visitors.deleted(ip, self.clock(), id)
            self._unlink(id)

    def _rename(self, install, name):
        """Inside change(): asks for this nickname, shown once approved; until then the approved one stays.
        Returns why not: limit, or taken by a player who has it or asked for it first."""
        if name != self.db.execute("SELECT nickname FROM players WHERE install = ?", (install,)).fetchone()["nickname"]:
            if not self._names_left(install):
                return "limit"
            for r in self.db.execute("SELECT nickname, approved FROM players WHERE install != ?", (install,)):
                if any(other and same_name(other) == same_name(name) for other in r):
                    return "taken"
            self._count_name(install)
        self.db.execute("UPDATE players SET nickname = ?, refused = NULL, why = NULL WHERE install = ?", (name, install))
        self.db.execute("UPDATE recordings SET nickname = ? WHERE install = ? AND nickname IS NOT NULL", (name, install))

    def _names_left(self, install):
        """Counted beside the uploads: deleting every clip does not start again."""
        row = self.db.execute("SELECT count FROM sent WHERE day = ? AND who = ?", (self.today(), "name " + install)).fetchone()
        return max(0, self.s.names - (row["count"] if row else 0))

    def _count_name(self, install):
        self.db.execute("INSERT INTO sent VALUES(?, ?, 1) ON CONFLICT DO UPDATE SET count = count + 1", (self.today(), "name " + install))

    def change_nickname(self, id, token, name):
        with self.change():
            row = self._own(id, token)
            if not row:
                raise Refused("not_found")
            if why := self._rename(row["install"], name):
                raise Refused("nick_" + why)

    def forget_nickname(self, id, token):
        with self.change() as db:
            row = self._own(id, token)
            if not row:
                raise Refused("not_found")
            # Counted, but never refused: a player can leave the list at any time. There must be a nickname to erase: it stays bounded.
            if db.execute("SELECT 1 FROM players WHERE install = ? AND (nickname IS NOT NULL OR approved IS NOT NULL)", (row["install"],)).fetchone():
                self._count_name(row["install"])
            db.execute("UPDATE recordings SET nickname = NULL WHERE install = ?", (row["install"],))
            db.execute("UPDATE players SET nickname = NULL, approved = NULL, refused = NULL, why = NULL WHERE install = ?", (row["install"],))
            self.board = (None, [])

    def status(self, clips):
        states, uses, nick = {}, {}, {}
        with self.lock:
            for id, token in clips:
                row = self._own(id, token)
                if row:
                    states[id] = row["state"]
                    if not nick:
                        p = self.db.execute("SELECT * FROM players WHERE install = ?", (row["install"],)).fetchone()
                        nick = {"nick": {"name": p["nickname"] or "", "shown": p["approved"] or "", "refused": p["refused"] or "", "why": p["why"] or "", "left": self._names_left(row["install"])}}
                    if made := [r["lesson"] for r in self.db.execute("SELECT lesson FROM lesson_clips WHERE clip = ? ORDER BY 1", (id,))]:
                        uses[id] = made
                else:
                    states.setdefault(id, "gone")
        return {"clips": states, "lessons": sorted({x for made in uses.values() for x in made}), "uses": uses, **nick}

    def contributors(self):
        """The first 100, at most 60 seconds old. Lessons first and uploads last: sending a lot must not pay."""
        with self.lock:
            now = self.clock()
            if self.board[0] is None or not 0 <= now - self.board[0] < 60:
                self.board = now, [dict(r) for r in self.db.execute(f"""
                    SELECT approved AS nickname, sent, (SELECT COUNT(*) FROM recordings r WHERE r.install = p.install AND state IN {TAKEN}) AS accepted,
                        (SELECT COUNT(DISTINCT lesson) FROM recordings r JOIN lesson_clips ON clip = r.id WHERE r.install = p.install) AS lessons
                    FROM players p WHERE approved IS NOT NULL ORDER BY lessons DESC, accepted DESC, sent DESC, approved LIMIT 100""")]
                self.credits = {}
                for r in self.db.execute("""SELECT DISTINCT lesson, p.approved FROM lesson_clips JOIN recordings r ON clip = r.id JOIN players p ON r.install = p.install
                                            WHERE p.approved IS NOT NULL ORDER BY lesson, p.approved"""):
                    self.credits.setdefault(r["lesson"], []).append(r["approved"])
            return self.board[1]

    def helped(self):
        """Who helped each lesson: {lesson: [nicknames]}, as old as the contributors."""
        with self.lock:
            self.contributors()
            return self.credits

    # --- decisions of the admin

    def _row(self, id):
        row = self.db.execute("SELECT * FROM recordings WHERE id = ?", (id,)).fetchone()
        if not row:
            raise Wrong("unknown id " + id)
        return row

    def move(self, id, state):
        with self.change() as db:
            old = self._row(id)["state"]
            if old not in MOVES[state]:
                raise Wrong(f"this clip is {old}: it cannot become {state}" + (" (unlink it from its lessons first)" if old == "used" else ""))
            db.execute("UPDATE recordings SET state = ? WHERE id = ?", (state, id))

    def delete(self, id):
        with self.lock:
            with self.change():
                self._forget(id)
            self._unlink(id)

    def link(self, lesson, ids):
        if not LESSON.fullmatch(lesson):
            raise Wrong("a lesson key has 1 to 64 characters among a-z 0-9 _ -")
        with self.change() as db:
            db.execute("INSERT OR IGNORE INTO lessons VALUES(?, ?)", (lesson, self.today()))
            for id in ids:
                if self._row(id)["state"] == "refused":
                    raise Wrong(f"clip {id} is refused: accept it first")
                db.execute("INSERT OR IGNORE INTO lesson_clips VALUES(?, ?)", (lesson, id))
                db.execute("UPDATE recordings SET state = 'used' WHERE id = ?", (id,))

    def unlink(self, lesson, id):
        with self.change() as db:
            self._row(id)
            if not db.execute("DELETE FROM lesson_clips WHERE lesson = ? AND clip = ?", (lesson, id)).rowcount:
                raise Wrong("this clip is not linked to this lesson")
            db.execute("DELETE FROM lessons WHERE key NOT IN (SELECT lesson FROM lesson_clips)")
            db.execute("UPDATE recordings SET state = 'accepted' WHERE id = ? AND id NOT IN (SELECT clip FROM lesson_clips)", (id,))

    def approve(self, id, on=True):
        """The current nickname of the player who sent this clip; returns it."""
        with self.change() as db:
            install = self._row(id)["install"]
            name = db.execute("SELECT nickname FROM players WHERE install = ?", (install,)).fetchone()["nickname"]
            if on:
                if name is None:
                    raise Wrong("this player gave no nickname")
                for r in db.execute("SELECT approved FROM players WHERE approved IS NOT NULL AND install != ?", (install,)):
                    if same_name(r["approved"]) == same_name(name):
                        raise Wrong("another player already has this nickname")
            db.execute("UPDATE players SET approved = ? WHERE install = ?", (name if on else None, install))
            return name

    def refuse_nickname(self, id):
        """The one waiting, or else the one shown. The player is told, and can ask for another; returns it."""
        with self.change() as db:
            install = self._row(id)["install"]
            p = db.execute("SELECT nickname, approved FROM players WHERE install = ?", (install,)).fetchone()
            if p["nickname"] is None:
                raise Wrong("this player gave no nickname")
            left = p["approved"] if p["approved"] != p["nickname"] else None
            db.execute("UPDATE players SET nickname = ?, approved = ?, refused = ?, why = 'checked' WHERE install = ?", (left, left, p["nickname"], install))
            db.execute("UPDATE recordings SET nickname = ? WHERE install = ? AND nickname IS NOT NULL", (left, install))
            return p["nickname"]

    def clean(self):
        """At startup, by the server only: what a crash left behind."""
        names = os.listdir(self.folder)
        for n in names:
            if n.endswith(".tmp"):
                os.remove(os.path.join(self.folder, n))
        with self.lock:
            files, rows = {n[:-4] for n in names if n.endswith(".ttr")}, {r["id"] for r in self.db.execute("SELECT id FROM recordings")}
            # A crash leaves one or two. Many means a lost or restored database: deleting would finish the disaster.
            if len(files ^ rows) > 10:
                return log(f"warning: {len(files - rows)} files without a row and {len(rows - files)} rows without a file, nothing was cleaned")
            for id in files - rows:
                os.remove(self.path(id))
            for id in rows - files:
                with self.change():
                    self._forget(id)
            if files ^ rows:
                log(f"cleaned {len(files ^ rows)} leftovers")

    def expire(self):
        """Once a day: old recordings, old counters."""
        with self.lock:
            where = f"state NOT IN {TAKEN} AND received < '{self.today(self.s.keep_days)}'"
            old = [r["id"] for r in self.db.execute(f"SELECT id FROM recordings WHERE {where}")] if self.s.keep_days > 0 else []
            for id in old:
                with self.change() as db:
                    gone = db.execute(f"SELECT 1 FROM recordings WHERE id = ? AND {where}", (id,)).fetchone()  # the admin may just have accepted it
                    if gone:
                        self._forget(id)
                if gone:
                    self._unlink(id)
            self.db.execute("DELETE FROM sent WHERE day < ?", (self.today(),))
            self.db.execute("PRAGMA wal_checkpoint(TRUNCATE)").fetchall()  # deleted text also leaves the journal
        if old:
            log(f"expired {len(old)} recordings")
