#!/usr/bin/env python3
"""End-to-end contract for Meshlyn's terminal-only access, against the built host."""

import base64
import hashlib
import json
import os
import re
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import time

BINARY = sys.argv[1]
GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"


def check(ok, what):
    if not ok:
        raise AssertionError(what)


def free_port():
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class Host:
    def __init__(self):
        base = None
        if os.geteuid() == 0:  # the unprivileged user below must be able to reach the folder
            base = next(d for d in (tempfile.gettempdir(), "/var/tmp") if os.stat(d).st_mode & 0o001)
        self.dir = tempfile.mkdtemp(prefix="meshlyn-term-", dir=base)
        self.port = free_port()
        env = {
            "HOME": self.dir, "XDG_CONFIG_HOME": self.dir + "/config",
            "XDG_RUNTIME_DIR": self.dir + "/run", "XDG_STATE_HOME": self.dir + "/state",
            "PATH": "/usr/bin:/bin", "SHELL": "/bin/sh", "LANG": "C.UTF-8",
        }
        os.makedirs(self.dir + "/run", mode=0o700)
        binary, extra = BINARY, {}
        if os.geteuid() == 0:  # Meshlyn refuses to hand out a root shell: run as nobody.
            binary = shutil.copy(BINARY, self.dir + "/meshlyn")
            os.chmod(binary, 0o755)
            for root, dirs, files in os.walk(self.dir):
                for name in [root] + [os.path.join(root, n) for n in dirs + files]:
                    os.chown(name, 65534, 65534)
            extra = {"user": 65534, "group": 65534, "extra_groups": []}
        self.log = open(self.dir + "/host.log", "wb")
        self.proc = subprocess.Popen(
            [binary, "up", "--headless", "--no-serve", "--allow-local", "--port", str(self.port)],
            cwd="/", env=env, stdout=self.log, stderr=subprocess.STDOUT, **extra)
        key_path = self.dir + "/config/meshlyn/local.key"
        deadline = time.time() + 15
        while time.time() < deadline:
            check(self.proc.poll() is None, "host exited: " + self.output())
            try:
                with open(key_path) as f:
                    self.key = f.read().strip()
                socket.create_connection(("127.0.0.1", self.port), 0.5).close()
                if self.key:
                    return
            except OSError:
                pass
            time.sleep(0.1)
        raise AssertionError("host did not start: " + self.output())

    def output(self):
        with open(self.dir + "/host.log", "rb") as f:
            return f.read().decode(errors="replace")

    @property
    def origin(self):
        return "http://127.0.0.1:%d" % self.port

    def request(self, method, path, headers=None):
        head = {"Host": "127.0.0.1:%d" % self.port, "X-TailRemote-Local": self.key,
                "Connection": "close"}
        head.update(headers or {})
        s = socket.create_connection(("127.0.0.1", self.port), 5)
        s.sendall(("%s %s HTTP/1.1\r\n" % (method, path) +
                   "".join("%s: %s\r\n" % kv for kv in head.items() if kv[1] is not None) +
                   "\r\n").encode())
        data = b""
        while True:
            chunk = s.recv(65536)
            if not chunk:
                break
            data += chunk
        s.close()
        top, _, body = data.partition(b"\r\n\r\n")
        return int(top.split()[1]), body

    def sessions(self):
        status, body = self.request("GET", "/api/terminal/sessions")
        check(status == 200, "session list status %d" % status)
        return json.loads(body)["sessions"]


class Terminal:
    """A minimal WebSocket client, as the viewer's terminal screen is one."""

    def __init__(self, host, query="", headers=None):
        key = base64.b64encode(os.urandom(16)).decode()
        head = {"Host": "127.0.0.1:%d" % host.port, "X-TailRemote-Local": host.key,
                "Origin": host.origin, "Upgrade": "websocket", "Connection": "Upgrade",
                "Sec-WebSocket-Version": "13", "Sec-WebSocket-Key": key}
        head.update(headers or {})
        self.sock = socket.create_connection(("127.0.0.1", host.port), 5)
        self.sock.sendall(("GET /api/terminal%s HTTP/1.1\r\n" % query +
                           "".join("%s: %s\r\n" % kv for kv in head.items() if kv[1] is not None) +
                           "\r\n").encode())
        self.buf = b""
        while b"\r\n\r\n" not in self.buf:
            chunk = self.sock.recv(4096)
            if not chunk:
                break
            self.buf += chunk
        top, _, self.buf = self.buf.partition(b"\r\n\r\n")
        self.status = int(top.split()[1]) if top else 0
        self.output = b""
        self.texts = []
        self.closed = False
        if self.status == 101:
            accept = base64.b64encode(hashlib.sha1((key + GUID).encode()).digest())
            check(b"Sec-WebSocket-Accept: " + accept in top, "bad Sec-WebSocket-Accept")

    def send(self, payload, opcode=2, fragments=1):
        step = max(1, len(payload) // fragments)
        parts = [payload[i:i + step] for i in range(0, len(payload), step)] or [b""]
        for i, part in enumerate(parts):
            first = (0x80 if i == len(parts) - 1 else 0) | (opcode if i == 0 else 0)
            mask = os.urandom(4)
            n = len(part)
            length = (bytes([0x80 | n]) if n < 126 else
                      bytes([0x80 | 126]) + struct.pack(">H", n) if n < 65536 else
                      bytes([0x80 | 127]) + struct.pack(">Q", n))
            masked = bytes(b ^ mask[j & 3] for j, b in enumerate(part))
            self.sock.sendall(bytes([first]) + length + mask + masked)

    def type(self, text):
        self.send(text.encode())

    def resize(self, cols, rows):
        self.send(json.dumps({"type": "resize", "cols": cols, "rows": rows}).encode(), opcode=1)

    def _frame(self):
        def need(n):
            while len(self.buf) < n:
                chunk = self.sock.recv(65536)
                if not chunk:
                    raise EOFError
                self.buf += chunk
        need(2)
        op, n, head = self.buf[0] & 0x0F, self.buf[1] & 0x7F, 2
        if n == 126:
            need(4)
            n, head = struct.unpack(">H", self.buf[2:4])[0], 4
        elif n == 127:
            need(10)
            n, head = struct.unpack(">Q", self.buf[2:10])[0], 10
        need(head + n)
        payload, self.buf = self.buf[head:head + n], self.buf[head + n:]
        return op, payload

    def until(self, done, seconds=8, what=""):
        deadline = time.time() + seconds
        while not done(self):
            check(time.time() < deadline and not self.closed,
                  "timed out waiting for %s; got %r %r" % (what, self.output[-400:], self.texts))
            self.sock.settimeout(max(0.05, deadline - time.time()))
            try:
                op, payload = self._frame()
            except (socket.timeout, EOFError, ConnectionError) as e:
                self.closed = not isinstance(e, socket.timeout)
                continue
            if op == 2:
                self.output += payload
            elif op == 1:
                self.texts.append(json.loads(payload))
            elif op == 8:
                self.closed = True
            elif op == 9:
                self.send(payload, opcode=10)

    def sees(self, needle, seconds=8):
        self.until(lambda t: needle.encode() in t.output, seconds, needle)

    def message(self, kind, seconds=8):
        self.until(lambda t: any(m["type"] == kind for m in t.texts), seconds, kind)
        return next(m for m in self.texts if m["type"] == kind)


def main():
    host = Host()
    try:
        # Only Meshlyn's own page, on this computer or over Tailscale, gets a shell.
        for headers, expected in (({"Origin": "https://evil.example"}, 403), ({"Origin": None}, 403),
                                  ({"X-TailRemote-Local": None}, 403),
                                  ({"Upgrade": None}, 400)):
            status = Terminal(host, headers=headers).status
            check(status == expected, "%r gave %d, not %d" % (headers, status, expected))
        check(host.sessions() == [], "a refused request started a shell")

        # A flood of output on a slow screen must not keep Ctrl+C from the shell.
        flood = Terminal(host)
        flood_id = flood.message("hello")["id"]
        flood.type("yes flood\n")
        flood.sees("flood\r\nflood")
        time.sleep(1)  # the screen stops reading, and output piles up
        flood.type("\x03")
        flood.type("echo calm-$((6*7))\n")

        def calm(t):  # ...and it stays slow
            time.sleep(0.005)
            found = b"calm-42" in t.output
            t.output = t.output[-64:]
            return found

        flood.until(calm, 8, "the shell to answer after Ctrl+C")
        status = host.request("DELETE", "/api/terminal/sessions/" + flood_id,
                              {"Origin": host.origin})[0]
        check(status == 200, "ending the flood shell gave %d" % status)

        first = Terminal(host, "?cols=90&rows=20")
        check(first.status == 101, "upgrade gave %d" % first.status)
        hello = first.message("hello")
        check(hello["reattached"] is False, "new session marked as reattached")
        sid = hello["id"]
        first.type("echo mesh-$((6*7)); echo $TERM $MESHLYN_TERMINAL; stty size\n")
        first.sees("mesh-42")
        first.sees("xterm-256color 1")
        first.sees("20 90")
        first.resize(101, 33)
        first.send(b"stty size; echo frag-$((2+3))\n", fragments=4)
        first.sees("33 101")
        first.sees("frag-5")
        listed = host.sessions()
        check([s["id"] for s in listed] == [sid] and listed[0]["attached"], "list: %r" % listed)

        # The screen goes away; the shell keeps going and the next screen catches up.
        first.type("(sleep 1; echo later-$((40+2))) &\n")
        first.sock.close()
        time.sleep(1.5)
        second = Terminal(host, "?id=" + sid)
        check(second.message("hello")["reattached"] is True, "not reattached")
        second.message("replay-end")
        check(b"mesh-42" in second.output, "earlier output not replayed")
        second.sees("later-42")

        # Opening it somewhere else takes it over.
        third = Terminal(host, "?id=" + sid)
        third.message("replay-end")
        second.message("taken")

        status, _ = host.request("DELETE", "/api/terminal/sessions/" + sid,
                                 {"Origin": "https://evil.example"})
        check(status == 403, "cross-site close gave %d" % status)
        status, _ = host.request("DELETE", "/api/terminal/sessions/" + sid, {"Origin": host.origin})
        check(status == 200, "close gave %d" % status)
        third.message("exit")
        deadline = time.time() + 5
        while host.sessions() and time.time() < deadline:
            time.sleep(0.1)
        check(host.sessions() == [], "closed session still listed")

        gone = Terminal(host, "?id=" + sid)
        gone.message("gone")

        leaving = Terminal(host)
        leaving.message("hello")
        leaving.type("exit 3\n")
        check(leaving.message("exit")["code"] == 3, "wrong exit code")

        big = Terminal(host)
        big.message("hello")
        big.type("head -c 600000 /dev/zero | tr '\\0' x; echo; echo end-$((1+1))\n")
        big.sees("end-2", 15)
        big.sock.close()

        opened = []
        for i in range(7):
            t = Terminal(host)
            check(t.status == 101, "terminal %d of 8 gave %d" % (i + 2, t.status))
            t.message("hello")
            opened.append(t)
        check(Terminal(host).status == 429, "a ninth terminal was allowed")

        # A closed terminal's place is free the moment the close is answered,
        # whether or not a screen is still showing it.
        for victim, watched in ((opened.pop(), True), (opened.pop(), False)):
            vid = next(m["id"] for m in victim.texts if m["type"] == "hello")
            if not watched:
                victim.sock.close()
            status, _ = host.request("DELETE", "/api/terminal/sessions/" + vid,
                                     {"Origin": host.origin})
            check(status == 200, "close at the limit gave %d" % status)
            replacement = Terminal(host)
            check(replacement.status == 101, "no room after a close: %d" % replacement.status)
            replacement.message("hello")
            opened.insert(0, replacement)

        # Stopping the host ends every shell and does not hang.
        opened[0].type("echo shell-$$\n")
        number = re.compile(rb"shell-(\d+)\r?\n")  # the whole number, not the typed "$$"
        opened[0].until(lambda t: number.search(t.output), 8, "pid")
        pid = int(number.search(opened[0].output).group(1))
        host.proc.send_signal(signal.SIGTERM)
        host.proc.wait(timeout=10)
        time.sleep(0.2)
        check(not os.path.exists("/proc/%d" % pid), "shell %d outlived the host" % pid)
        log = host.output()
        check("opened session " + sid in log and "closed session " + sid in log, "log: " + log)
        print("terminal contract: ok")
    finally:
        if host.proc.poll() is None:
            host.proc.kill()
            host.proc.wait()
        if sys.exc_info()[0] is not None:
            print(host.output()[-3000:])
        shutil.rmtree(host.dir, ignore_errors=True)


if __name__ == "__main__":
    main()
