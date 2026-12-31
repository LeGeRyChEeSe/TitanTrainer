"""Receives the recordings shared by players: python api.py. See README.md."""
import io
import json
import os
import re
import signal
import socket
import threading
import time
import traceback
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

from store import DAY, TOKEN, Refused, Settings, Store, log, parse_clips, parse_info, parse_nickname, scrub

MAX_STATUS = 16384


class Deadline(io.RawIOBase):
    """Reads a socket until a fixed time. A plain timeout starts again at each byte: a slow sender could stay for hours."""

    def __init__(self, sock, seconds):
        self.sock, self.end = sock, time.monotonic() + seconds

    def readable(self):
        return True

    def readinto(self, buffer):
        self.sock.settimeout(max(self.end - time.monotonic(), .001))
        return self.sock.recv_into(buffer)


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version, sys_version = "titantrainer", ""

    def setup(self):
        super().setup()
        self.rfile.close()
        self.raw = Deadline(self.connection, self.server.store.s.timeout)
        self.rfile, self.start, self.left = io.BufferedReader(self.raw), time.monotonic(), 0

    def do_GET(self):
        store = self.server.store
        if self.path == "/health":
            with store.lock:
                store.db.execute("SELECT 1 FROM recordings LIMIT 1").fetchall()
            self.answer("/health", 200, {"ok": True})
        elif self.path == "/v1/config":
            s = store.s
            self.answer("/v1/config", 200, {"accepting": not store.paused, "terms": s.terms, "max_seconds": s.max_seconds, "max_bytes": s.max_bytes, "per_day": s.per_install, "per_day_sends": s.sends_install})
        elif self.path == "/v1/contributors":
            self.answer("/v1/contributors", 200, {"contributors": store.contributors(), "lessons": store.helped()}, {"Cache-Control": "public, max-age=60"})
        else:
            self.fail("other", Refused("not_found"))

    def do_POST(self):
        if self.path == "/v1/recordings":
            self.guarded("/v1/recordings", self.upload)
        elif self.path == "/v1/status":
            self.guarded("/v1/status", lambda _ip: (200, self.server.store.status(parse_clips(self.body(self.announced(MAX_STATUS))))))
        else:
            self.fail("other", Refused("not_found"))

    def do_PUT(self):
        store, token = self.server.store, self.headers.get("X-TT-Token", "")
        if m := re.fullmatch("/v1/recordings/([^/]+)/nickname", self.path):
            self.guarded("/v1/recordings/{id}/nickname", lambda _ip: (204, self.rename(m[1], token)))
        else:
            self.fail("other", Refused("not_found"))

    def do_DELETE(self):
        store, token = self.server.store, self.headers.get("X-TT-Token", "")
        if m := re.fullmatch("/v1/recordings/([^/]+)(/nickname)?", self.path):
            if m[2]:
                self.guarded("/v1/recordings/{id}/nickname", lambda _ip: (204, store.forget_nickname(m[1], token)))
            else:
                self.guarded("/v1/recordings/{id}", lambda ip: (204, store.withdraw(m[1], token, ip)))
        else:
            self.fail("other", Refused("not_found"))

    def guarded(self, route, work):
        """Runs work(ip). Refusals count against the IP, successes and our own failures do not."""
        store, ip = self.server.store, self.client_address[0]
        if store.s.trust_cf:
            ip = self.headers.get("CF-Connecting-IP", ip).strip()
        lengths = self.headers.get_all("Content-Length", [])
        if len(lengths) == 1 and re.fullmatch("[0-9]{1,12}", lengths[0]):
            self.left = int(lengths[0])
        elif lengths or "Transfer-Encoding" in self.headers:
            self.left = store.s.max_bytes  # unknown: only used to empty the pipe before closing
        try:
            store.visitors.hurry(ip, store.clock())
            store.visitors.attempt(ip, store.clock())
        except Refused as e:
            return self.fail(route, e)
        forgive = True
        try:
            status, body = work(ip)
        except Refused as e:
            forgive = e.status >= 500 or e.code == "too_fast"
            self.fail(route, e)
        except TimeoutError:
            forgive = False
            self.fail(route, Refused("timeout"))
        except ConnectionError:
            forgive = False
            self.note(route, 499)
        except Exception as e:
            where = traceback.extract_tb(e.__traceback__)[-1]  # never the message: it could quote what the player sent
            log(f"error {type(e).__name__} at {os.path.basename(where.filename)}:{where.lineno}")
            self.fail(route, Refused("server_error"))
        else:
            self.answer(route, status, body)
        finally:
            if forgive:
                store.visitors.forgive(ip, store.clock())

    def announced(self, most):
        """The size of the body, checked before anything is read."""
        length = self.headers.get_all("Content-Length", [])
        if "Transfer-Encoding" in self.headers or not length:
            raise Refused("length_required")
        if len(length) != 1 or not re.fullmatch("[0-9]{1,12}", length[0]):
            raise Refused("bad_request")
        if self.left > most:
            raise Refused("too_big")
        return self.left

    def body(self, size):
        self.left = 0
        data = self.rfile.read(size)
        if len(data) < size:
            raise Refused("incomplete")
        return data

    def rename(self, id, token):
        if self.server.store.paused:
            raise Refused("paused")
        self.server.store.change_nickname(id, token, parse_nickname(self.body(self.announced(1024))))

    def upload(self, ip):
        store, h = self.server.store, self.headers
        if store.paused:
            raise Refused("paused")
        size = self.announced(store.s.max_bytes)
        if len(h.get_all("X-TT-Info", [])) != 1:
            raise Refused("bad_info")
        info, token = parse_info(h["X-TT-Info"]), h.get("X-TT-Token", "")
        if not TOKEN.fullmatch(token):
            raise Refused("bad_info")
        if info["consent"] != store.s.terms:
            raise Refused("old_terms")
        if id := store.known(token):
            return 201, {"id": id}
        store.check_limits(info["install"], ip, size)
        store.visitors.crowd(store.clock())
        data = self.body(size)
        with self.server.checking:
            file, header, sha = scrub(data, store.s.max_seconds)
        return 201, {"id": store.add(info, ip, file, header, sha, token)}

    def fail(self, route, refused):
        self.answer(route, refused.status, {"error": refused.code}, {"Retry-After": str(refused.wait)} if refused.wait else {})

    def answer(self, route, status, body, headers={}):
        data = b"" if body is None else json.dumps(body).encode()
        self.close_connection = True
        try:
            self.connection.settimeout(5)
            self.send_response(status)
            if body is not None:
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(data)))
            for k, v in {"Cache-Control": "no-store", **headers}.items():
                self.send_header(k, v)
            self.send_header("Connection", "close")
            self.end_headers()
            if self.command != "HEAD":
                self.wfile.write(data)
            self.empty()
        except OSError:
            pass  # the client left
        self.note(route, status)

    def empty(self):
        """Closing with unread bytes resets the connection, and the client would lose the answer: read a little more first."""
        self.left = min(self.left, self.server.store.s.max_bytes)
        if self.left:
            self.connection.shutdown(socket.SHUT_WR)
            self.raw.end = time.monotonic() + 2
        while self.left > 0 and (got := self.rfile.read1(min(self.left, 65536))):
            self.left -= len(got)

    def send_error(self, code, message=None, explain=None):
        """Called by http.server for unknown methods (501) and malformed requests."""
        self.request_version = "HTTP/1.1"  # or a line without a version gets an answer without headers
        self.fail("other", Refused("not_found" if code == 501 else "bad_request"))

    def note(self, route, status):
        method = self.command if self.command in ("GET", "POST", "PUT", "DELETE", "HEAD") else "other"
        log(f"{method} {route} {status} {(time.monotonic() - self.start) * 1000:.0f}ms")

    def log_message(self, *_):
        pass  # the default lines hold the IP and the full path


class Server(ThreadingHTTPServer):
    daemon_threads = True
    request_queue_size = 64

    def __init__(self, store, address):
        self.store, self.stopping = store, threading.Event()
        self.slots = threading.Semaphore(store.s.workers)
        self.checking = threading.Semaphore(2)  # reading a file takes several MB and one core
        store.clean()
        store.expire()
        super().__init__(address, Handler)
        threading.Thread(target=self.housekeeping, daemon=True).start()

    def server_bind(self):
        if os.name == "posix":
            self.socket.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.socket.bind(self.server_address)  # not the inherited one: it looks up the host name
        self.server_address = self.socket.getsockname()
        self.server_name, self.server_port = "titantrainer", self.server_address[1]

    def housekeeping(self):
        day = self.store.clock() // DAY
        while not self.stopping.wait(30):
            try:
                now = self.store.clock()
                self.store.visitors.turn(now)
                if now // DAY != day:
                    self.store.expire()
                    day = now // DAY
            except Exception as e:
                log(f"error {type(e).__name__} in housekeeping")

    def process_request(self, request, client_address):
        if self.slots.acquire(timeout=5):
            try:
                return super().process_request(request, client_address)
            except BaseException:
                self.slots.release()
                raise
        try:
            request.settimeout(1)
            request.sendall(b'HTTP/1.1 503 Service Unavailable\r\nContent-Type: application/json\r\nContent-Length: 16\r\nConnection: close\r\n\r\n{"error":"busy"}')
        except OSError:
            pass
        log("- - 503 0ms")
        self.shutdown_request(request)

    def process_request_thread(self, request, client_address):
        try:
            super().process_request_thread(request, client_address)
        finally:
            self.slots.release()

    def handle_error(self, request, client_address):
        log("error while handling a connection")  # the default one prints the IP

    def stop(self):
        """Lets the requests in progress finish."""
        self.stopping.set()
        self.shutdown()
        self.server_close()
        end = time.monotonic() + 6
        for _ in range(self.store.s.workers):
            self.slots.acquire(timeout=max(0, end - time.monotonic()))
        self.store.close()


def main():
    os.umask(0o077)
    settings = Settings.from_env()
    server = Server(Store(settings), ("0.0.0.0", settings.port))
    done = threading.Event()
    for s in (signal.SIGTERM, signal.SIGINT):
        signal.signal(s, lambda *_: done.set())
    threading.Thread(target=server.serve_forever, daemon=True).start()
    log(f"listening on port {settings.port}")
    while not done.wait(1):
        pass
    server.stop()


if __name__ == "__main__":
    main()
