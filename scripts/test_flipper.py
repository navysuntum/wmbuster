"""Tests of scripts/flipper against a fake Flipper on a pseudo-terminal.

No device is touched. Needs the toolchain and the firmware of .ufbt/ (pyserial,
the fonts), like the tool itself. Run it with `make -C tests check-flipper`; it
takes about 25 s, so it is not part of `check`.
"""

import collections
import contextlib
import faulthandler
import hashlib
import io
import os
import pty
import re
import select
import shutil
import signal
import subprocess
import sys
import tempfile
import termios
import threading
import time
import traceback
import tty

import flipper_link as link
import flipper_screen as screen
import flipper_tool as tool

FAP = "/ext/apps/Sub-GHz/Sensors/wmbuster.fap"
KEYS_FILE = link.DATA + "/keys.csv"
MENU = list(screen.MENU)
FW_MENU = ["Apps", "Sub-GHz", "NFC"]
LIMIT = 60  # seconds for one test


# ---------- the fake ----------

class Canvas:
    """Draws the fake's screens with the firmware's fonts."""

    def __init__(self):
        self.rows = [0] * screen.H

    def text(self, x, base, text, name="secondary", inverted=False):
        cursor = x
        for ch in text:
            advance, dots = screen.font(name).glyphs[ch]
            for gx, gy in dots:
                bit = 1 << (screen.W - 1 - cursor - gx)
                self.rows[base + gy] = self.rows[base + gy] & ~bit if inverted else self.rows[base + gy] | bit
            cursor += advance

    def glyphs(self, x, base, text, font):
        for ch in text:
            advance, dots = font.glyphs[ch]
            for gx, gy in dots:
                self.rows[base + gy] |= 1 << (screen.W - 1 - x - gx)
            x += advance

    def bar(self, x, y, w, h):
        for row in range(y, y + h):
            self.rows[row] |= ((1 << w) - 1) << (screen.W - x - w)

    def clear(self, x, y, w, h):
        for row in range(y, y + h):
            self.rows[row] &= ~(((1 << w) - 1) << (screen.W - x - w))

    def frame(self):
        return screen.Frame(self.data())

    def data(self):
        out = bytearray(screen.W * screen.H // 8)
        for y, row in enumerate(self.rows):
            for x in range(screen.W):
                if row >> (screen.W - 1 - x) & 1:
                    out[y // 8 * screen.W + x] |= 1 << y % 8
        return bytes(out)


# ---------- the detail pages, as src/ui/detail_canvas.c draws them ----------

def big_font():
    """FontBigNumbers, which the tool itself never reads."""
    name = "u8g2_font_profont22_tn"
    return screen.Font(screen.elf_symbols(screen.FIRMWARE, [name])[name])


def str_width(text, font):
    """canvas_string_width: the last glyph counts as far as its ink goes."""
    advance, dots = font.glyphs[text[-1]]
    last = max(gx for gx, _ in dots) + 1 if dots else advance
    return sum(font.glyphs[c][0] for c in text[:-1]) + last


def title_bar(c, ident, pinned, right="", name="secondary"):
    """draw_title."""
    c.bar(0, 0, 128, 11)
    if right:
        c.text(126 - str_width(right, screen.font("secondary")), 9, right, inverted=True)
    if pinned:
        c.clear(2, 2, 3, 3)
        c.clear(3, 5, 1, 3)
    c.text(7 if pinned else 2, 9, ident, name, inverted=True)


def finder(ident="ABC 90000001", pinned=False, hist=(-71, -68), since=10, interval=90, packets=12):
    """draw_finder; the last of `hist` is the latest dBm. since < interval."""
    c, small = Canvas(), screen.font("secondary")
    title_bar(c, ident, pinned, f"{packets} pkt")
    x = 2
    if hist[-1] < 0:
        c.bar(x, 30 - 8, 8, 3)
        x += 10
    digits, big = str(abs(hist[-1])), big_font()
    c.glyphs(x, 30, digits, big)
    c.text(x + str_width(digits, big) + 2, 30, "dBm")
    if len(hist) >= 2:
        d = hist[-1] - hist[-2]
        delta = f"{d:+d}" if d else "="
        c.text(126 - str_width(delta, screen.font("primary")), 21, delta, "primary")
    if interval:
        left = interval - since
        text = f"next {left // 60}:{left % 60:02d}"
        c.text(126 - str_width(text, small), 30, text)
    n = min(len(hist), 31)
    if n < 2:
        for x in range(2, 126, 2):
            c.bar(x, 62, 1, 1)
    else:
        v = hist[-n:]
        lo, span = min(v), max(v) - min(v)
        if span < 12:
            lo, span = lo - (12 - span) // 2, 12
        for i, value in enumerate(v):
            y = min(((value - lo) * 29 * 2 + span) // (2 * span), 29)
            c.bar(126 - n * 4 + 1 + i * 4, 62 - y, 3, y + 1)
    return c


def footer(c, left=None, center=None, right=None):
    """The buttons, roughly: white on black at the bottom."""
    for x, label in ((0, left), (44, center), (88, right)):
        if label:
            c.bar(x, 52, 40, 12)
            c.text(x + 8, 62, label, inverted=True)


class Fake:
    """The CLI, the card, RPC, the desktop, the Apps menu and wM-Buster's main
    screens, as far as scripts/flipper uses them. `keys` is every key it got,
    with the place it arrived at."""

    def __init__(self, folder):
        self.files = {KEYS_FILE: b"ABC,90000001,secret\n", link.DATA + "/meters.csv": b"# wM-Buster meters v3\n",
                      link.DATA + "/log/old.log": b"x" * 9000, FAP: b"\x7fELF owner's build",
                      "/ext/subghz/gate.sub": b"Filetype: Flipper SubGhz\n"}
        self.dirs = {"/ext", "/ext/apps", "/ext/apps/Games", "/ext/apps/Sub-GHz", "/ext/apps/Sub-GHz/Analyzers",
                     "/ext/apps/Sub-GHz/Sensors", "/ext/apps_data", link.DATA, link.DATA + "/log", "/ext/subghz"}
        self.keys, self.exports, self.exit_after = [], 0, None
        self.held = set()  # keys pressed over the CLI and not released
        self.app, self.place, self.cursor, self.path = None, "desktop", 0, "/ext/apps"
        self.crash, self.popup_until, self.worker, self.popup = None, 0, False, "Exported"
        self.booted, self.stops_reception = time.time(), False
        self.reading = "123.456 m3"  # on the Data page
        self.pinned = False  # the meter of the Finder
        self.rpc_ending = False  # the session is closed, its CLI command still waits for a byte
        # {(event, n): call}: takes the place of the nth event, see happens().
        self.at, self.seen = {}, collections.Counter()
        self.lock, self.alive, self.rpc, self.stream, self.sent = threading.RLock(), True, False, False, None
        # The tool waits for the port to go and come back: a link can do that.
        self.port = os.path.join(folder, "flipper")
        self.plug_in()
        threading.Thread(target=self.serve, daemon=True).start()

    def plug_in(self):
        self.master, self.slave = pty.openpty()
        tty.setraw(self.slave)
        self.buffer = b""
        name = None
        while not name:
            try:
                name = os.ttyname(self.slave)
            except OSError:  # macOS: ERANGE now and then, while other processes open terminals
                time.sleep(0.01)
        os.symlink(name, self.port)

    # ---- what it shows ----

    def rows_here(self):
        """The rows of the file browser."""
        names = {p[len(self.path) + 1:].split("/")[0] for p in [*self.dirs, *self.files]
                 if p.startswith(self.path + "/")}
        folders = sorted(n for n in names if f"{self.path}/{n}" in self.dirs)
        apps = sorted(n for n in names if f"{self.path}/{n}" in self.files)
        return [".."] + folders + ["wM-Buster" if n == "wmbuster.fap" else n for n in apps]

    def draw(self):
        c = Canvas()
        if self.place == "popup" and time.time() > self.popup_until:
            self.place, self.cursor = "menu", 0
        if self.place in ("desktop", "crash"):
            c.bar(98, 0, 30, 10)
            if self.place == "crash":
                c.text(20, 24, "Flipper crashed", "primary")
                c.text(20, 48, self.crash)
        elif self.place == "fwmenu":
            c.text(40, 12, FW_MENU[self.cursor], "primary")
        elif self.place in ("browser", "menu", "config"):
            rows = {"browser": self.rows_here, "menu": lambda: MENU,
                    "config": lambda: list(screen.CONFIG)}[self.place]()
            top = max(0, min(self.cursor - 1, len(rows) - 4))
            for i, name in enumerate(rows[top:top + 4]):
                here = top + i == self.cursor
                if here:
                    c.bar(0, 16 * i, 123, 15)
                c.text(8, 16 * i + 11, name, inverted=here)
        elif self.place == "scan":
            c.bar(0, 52, 40, 12)
            c.text(8, 62, "Config", inverted=True)
        elif self.place == "info":
            for x, name in ((8, "Scan"), (90, "Data")):
                c.bar(x - 8, 52, 40, 12)
                c.text(x, 62, name, inverted=True)
        elif self.place == "data":
            for x, name in ((8, "Info"), (90, "RSSI")):
                c.bar(x - 8, 52, 40, 12)
                c.text(x, 62, name, inverted=True)
            c.text(2, 20, self.reading)
        elif self.place == "finder":
            c = finder(pinned=self.pinned)
        elif self.place == "signal":
            title_bar(c, "ABC 90000001", self.pinned, "-68 dBm")
            footer(c, "Data", "Find")
        elif self.place == "keys":
            c.text(2, 12, "ABC 90000001")
        elif self.place == "popup":
            c.text(10, 14, self.popup, "primary")
        elif self.place == "dialog":
            c.text(30, 14, "Clear meters?", "primary")
        elif self.place == "nowhere":
            c.bar(10, 10, 5, 5)
        return c.data()

    # ---- what the keys do ----

    def happens(self, event):
        """Whether the test has something else in place of this event: OK on a
        row (its name), "scan back", "start rpc" or "stop rpc" in the app."""
        self.seen[event] += 1
        instead = self.at.get((event, self.seen[event]))
        if instead:
            instead()
        return bool(instead)

    def out_of_memory(self):
        self.do_crash("out of memory")

    def press(self, key):
        self.keys.append((self.place, key))
        self.draw()
        was, self.sent = self.place, None
        if self.place == "crash":
            self.place, self.crash = "desktop", None
        elif self.place == "desktop" and key == "ok":
            self.place, self.cursor = "fwmenu", 0
        elif self.place == "fwmenu":
            if key == "ok":
                self.place, self.cursor, self.path = "browser", 0, "/ext/apps"
            else:
                self.cursor = (self.cursor + (1 if key == "down" else -1)) % len(FW_MENU)
        elif self.place == "browser":
            rows = self.rows_here()
            if key == "ok" and rows[self.cursor] == "wM-Buster":
                if self.happens("wM-Buster"):
                    return
                self.app, self.place, self.cursor = "wM-Buster", "menu", 0
            elif key == "ok":
                self.path, self.cursor = f"{self.path}/{rows[self.cursor]}", 0
            else:
                self.cursor = (self.cursor + (1 if key == "down" else -1)) % len(rows)
        elif self.place == "menu":
            if key in ("up", "down"):
                self.cursor = (self.cursor + (1 if key == "down" else -1)) % len(MENU)
            elif key == "back":
                self.close_app()
            elif key == "ok":
                row = MENU[self.cursor]
                if self.happens(row):
                    return
                if row == self.exit_after:
                    return self.close_app()
                if row in ("Export CSV", "Keys") and self.stops_reception:
                    self.worker = False
                if row == "Export CSV":
                    self.exports += 1
                    self.dirs.add(link.DATA + "/export")
                    rows = self.files[link.DATA + "/meters.csv"].count(b",900000")
                    self.files[f"{link.DATA}/export/meters_{self.exports}.csv"] = b"row\n" * (rows + 1)
                    self.show_popup("Exported")
                self.place = {"Scan": "scan", "Keys": "keys", "Export CSV": "popup",
                              "Clear meters": "dialog"}.get(row, "nowhere")
                self.worker = self.worker or row == "Scan"
        elif self.place == "finder":
            if key in ("ok", "back"):
                self.place = "signal"
        elif self.place == "dialog" and key == "right":
            del self.files[link.DATA + "/meters.csv"]
            self.show_popup("Cleared")
        elif self.place == "scan" and key == "left":
            self.place, self.cursor = "config", 0
        elif self.place == "scan" and key == "back" and self.happens("scan back"):
            return
        elif self.place in ("scan", "info") and key in ("ok", "right"):
            self.place = "info" if self.place == "scan" else "data"
        elif self.place in ("info", "data") and key == "back":
            self.place = "scan"
        elif self.place == "scan" and key in ("up", "down"):
            pass
        elif self.place == "config" and key == "back":
            self.place = "scan"
        elif key in ("back", "left"):
            self.place, self.cursor = "menu", 0

    def show_popup(self, title):
        self.place, self.popup, self.popup_until = "popup", title, time.time() + 1

    def close_app(self):
        if self.app:
            meters = link.DATA + "/meters.csv"
            self.files[meters] = self.files.get(meters, b"") + b"# saved on exit\n"
        self.app, self.place, self.worker = None, "desktop", False

    def do_crash(self, why):
        self.crash = why
        self.reboot()

    def reboot(self):
        self.rpc = self.stream = self.rpc_ending = False
        self.app, self.worker, self.booted = None, False, time.time()
        self.held.clear()
        self.place = "crash" if self.crash else "desktop"
        os.unlink(self.port)  # gone from USB; back a little later
        os.close(self.slave)
        os.close(self.master)
        time.sleep(0.3)
        self.plug_in()

    # ---- the wire ----

    def write(self, data):
        while data:
            data = data[os.write(self.master, data[:512]):]

    def take(self, n):
        while len(self.buffer) < n:
            self.buffer += os.read(self.master, 4096)
        out, self.buffer = self.buffer[:n], self.buffer[n:]
        return out

    def serve(self):
        while self.alive:
            if select.select([self.master], [], [], 0.01)[0]:
                self.buffer += os.read(self.master, 65536)
            with self.lock:
                if self.rpc:
                    self.serve_rpc()
                if self.rpc_ending and self.buffer:
                    self.take(1)
                    self.rpc_ending = False
                    self.write(b"\r\n>: ")
                # Lines sent at once are the last ones before the port closes:
                # the real CLI drops what is left when it sees that.
                if not self.rpc and self.buffer.count(b"\r") > 3:
                    self.buffer = b"\r".join(self.buffer.split(b"\r")[:3]) + b"\r"
                while not self.rpc and b"\r" in self.buffer:
                    line, self.buffer = self.buffer.split(b"\r", 1)
                    self.command(line.replace(b"\x03", b"").decode(errors="replace"))

    def serve_rpc(self):
        while self.rpc and self.buffer and len(self.buffer) > self.buffer[0]:
            got = link.message(self.take(self.take(1)[0]))
            kind = next(k for k in got if k > 3)
            if kind == link.START_STREAM:
                self.stream, self.sent = True, None
            elif kind == link.STOP_SESSION and self.app and self.happens("stop rpc"):
                return
            elif kind == link.STOP_SESSION:
                self.end_rpc()
            elif kind == link.APP_LOCK_REQUEST:
                self.message(link.APP_LOCK_RESPONSE, b"\x08\x01" if self.app else b"")
            elif kind == link.SEND_INPUT:
                press = link.message(got[kind])
                if press.get(2, 0) in (link.SHORT, link.LONG):
                    self.press(next(k for k, v in link.KEYS.items() if v == press.get(1, 0)))
        if self.stream:
            now = self.draw()
            if now != self.sent:
                self.sent = now
                self.message(link.SCREEN_FRAME, b"\x0a" + link.varint(len(now)) + now)

    def end_rpc(self):
        """As rpc_cli.c: no prompt yet, the command first takes one more byte."""
        self.rpc = self.stream = False
        self.rpc_ending = True

    def message(self, field, body):
        body = link.varint(field << 3 | 2) + link.varint(len(body)) + body
        self.write(link.varint(len(body)) + body)

    def command(self, line):
        self.write(line.encode() + b"\r\n")
        if line == "start_rpc_session":
            if self.app and self.happens("start rpc"):
                return
            self.rpc = True
            return
        if line == "power reboot":
            self.reboot()
            return
        out = self.answer(line)
        self.write((out + "\r\n" if out else "").encode() + b"\r\n>: ")

    def answer(self, line):
        m = re.match(r'storage (\w+) "([^"]+)" ?(\d*)$', line)
        if m:
            return self.storage(*m.groups())
        if line == "loader info":
            return f'Application "{self.app}" is running' if self.app else "No application is running"
        if line == "loader close":
            if not self.held:  # as the real one: the app waits for the release
                self.close_app()
        elif line.startswith("loader open"):
            self.app, self.place = "wM-Buster", "menu"
        elif line == "free":
            free = {"desktop": 90000, "scan": 14000}.get(self.place, 20000)
            return f"Free heap size: {free}\r\nMinimum heap size: 1200\r\nMaximum heap block: 12000"
        elif line == "uptime":
            return f"Uptime: 0h0m{int(time.time() - self.booted)}s"
        elif line == "top 0":
            return "WmbusWorker" if self.worker else "GuiSrv"
        elif line.startswith("input send"):
            _, _, key, kind = line.split()
            if kind == "press":
                self.held.add(key)
            elif kind == "release":
                self.held.discard(key)
            if kind == "short":
                self.press(key)
        return ""

    def storage(self, what, path, size):
        missing = "Storage error: file/dir not exist"
        if what == "stat":
            return "ok" if path in self.files or path in self.dirs else missing
        if what == "mkdir":
            if path in self.dirs:
                return "Storage error: file/dir already exist"
            self.dirs.add(path)
        elif what == "list":
            if path not in self.dirs:
                return missing
            deep = len(path) + 1
            rows = [f"\t[D] {d[deep:]}" for d in sorted(self.dirs) if d.startswith(path + "/") and "/" not in d[deep:]]
            rows += [f"\t[F] {f[deep:]} {len(b)}b" for f, b in sorted(self.files.items())
                     if f.startswith(path + "/") and "/" not in f[deep:]]
            return "\r\n".join(rows) or "\tEmpty"
        elif what == "md5":
            return hashlib.md5(self.files[path]).hexdigest() if path in self.files else missing
        elif what == "remove":
            if path in self.files:
                del self.files[path]
            elif path in self.dirs:
                if any(p.startswith(path + "/") for p in [*self.files, *self.dirs]):
                    return "Storage error: access denied"
                self.dirs.remove(path)
            else:
                return missing
        elif what == "write_chunk":
            self.write(b"Ready\r\n")
            self.files[path] = self.files.get(path, b"") + self.take(int(size))
        elif what == "read_chunks":
            if path not in self.files:
                return missing
            data = self.files[path]
            self.write(f"Size: {len(data)}\r\n".encode())
            for at in range(0, len(data), int(size)):
                self.write(b"\r\nReady?\r\n")
                assert self.take(1) == b"y"
                self.write(data[at:at + int(size)])
        return ""


# ---------- the tests ----------

def run(fake, *args):
    """(exit code, output) of one scripts/flipper command."""
    out = io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
        code = tool.main(["--port", fake.port, *args])
    return code, out.getvalue()


def ok(fake, *args):
    code, out = run(fake, *args)
    assert code == 0, f"{args}: {out}"
    return out


def no(fake, why, *args):
    """The command must fail for this reason and send no key."""
    before = len(fake.keys)
    code, out = run(fake, *args)
    assert code == 1 and why in out, f"{args}: {code} {out}"
    assert len(fake.keys) == before, f"{args} sent {fake.keys[before:]}"
    return out


def owner(fake):
    return dict(fake.files), set(fake.dirs)


def test_no_key_without_the_app(fake):
    no(fake, "no snapshot", "key", "ok")
    ok(fake, "snapshot")
    for step in ("ok", "back", "menu:scan:ok", "=Scan:ok"):
        no(fake, "is not open", "key", step)
    no(fake, "is not open", "quit")
    no(fake, "is not open", "clear-meters")
    fake.app, fake.place = "Archive", "nowhere"
    no(fake, "is not open", "key", "ok")
    no(fake, "another app is open", "close")


def test_no_key_on_another_screen(fake):
    ok(fake, "snapshot")
    ok(fake, "launch")
    no(fake, "expected menu:keys, but the screen is menu:scan", "key", "menu:keys:ok")
    no(fake, "expected scan", "key", "scan:left")
    no(fake, "expected =Nope", "key", "=Nope:ok")
    no(fake, "closes the app", "key", "back")
    no(fake, "closes the app", "key", "menu:back")
    no(fake, "closes the app", "key", "=Scan:back")
    fake.place = "nowhere"
    no(fake, "not one that scripts/flipper knows", "key", "ok")
    assert fake.app == "wM-Buster"


def test_the_app_closes_between_two_keys(fake):
    ok(fake, "snapshot")
    ok(fake, "launch")
    fake.exit_after = "Keys"
    before = len(fake.keys)
    code, out = run(fake, "key", "down", "ok", "ok", "ok")
    assert code == 1 and "not open any more" in out, out
    assert [k for _, k in fake.keys[before:]] == ["down", "ok"], fake.keys[before:]


def test_keys(fake):
    ok(fake, "snapshot")
    ok(fake, "launch")
    out = ok(fake, "key", "menu:scan:ok", "scan:left", "config:down", "back", "scan:back", "menu:down",
             "menu:down", "menu:export:ok", "popup:wait", "menu:wait")
    assert "menu:export: ok -> popup:exported" in out, out
    ok(fake, "quit")
    assert fake.app is None and fake.keys[-1] == ("menu", "back")


def test_clear_meters(fake):
    ok(fake, "snapshot")
    ok(fake, "launch")
    no(fake, "not a list of synthetic meters", "clear-meters")
    ok(fake, "synthetic", "3")
    ok(fake, "launch")
    code, out = run(fake, "key", "down", "down", "down", "ok", "right")
    assert code == 1 and "clear-meters" in out and fake.place == "dialog", out
    ok(fake, "key", "clear-dialog:left")
    assert "Cleared" in ok(fake, "clear-meters")
    ok(fake, "restore")


def test_launch_looks_before_ok(fake):
    ok(fake, "snapshot")
    fake.place, fake.path = "browser", "/ext/apps/Sub-GHz"
    no(fake, "desktop is not on show", "launch")
    fake.place, fake.crash = "crash", "furi_check failed"
    no(fake, "an earlier crash", "launch")
    assert "furi_check failed" in ok(fake, "crash", "--dismiss")
    ok(fake, "launch", "--reboot")
    # A missing app must not end in an OK on another row.
    ok(fake, "close")
    fake.files["/ext/apps/Sub-GHz/Sensors/other.fap"] = fake.files.pop(FAP)
    code, out = run(fake, "launch")
    assert code == 1 and "not in the Apps list" in out and fake.app is None, out


def test_restore(fake):
    before = owner(fake)
    ok(fake, "snapshot")
    no(fake, "already there", "snapshot")
    fake.files[link.DATA + "/log/new.log"] = b"new"
    fake.dirs.add(link.DATA + "/export")
    fake.files[link.DATA + "/export/a.csv"] = b"new"
    del fake.files[KEYS_FILE]
    fake.files[link.DATA + "/log/old.log"] = b"changed"
    fake.files[FAP] = b"\x7fELF test build"
    code, out = run(fake, "compare")
    assert code == 1 and all(w in out for w in ("missing", "changed", "new")), out
    assert "secret" not in out
    ok(fake, "restore")
    assert owner(fake) == before
    assert not tool.Snapshot.exists()


def test_restore_never_writes_to_subghz(fake):
    ok(fake, "snapshot")
    fake.files["/ext/subghz/gate.sub"] = b"damaged"
    fake.files["/ext/subghz/new.sub"] = b"new"
    code, out = run(fake, "restore")
    assert code == 1 and "gate.sub" in out and "snapshot stays" in out, out
    assert fake.files["/ext/subghz/gate.sub"] == b"damaged" and "/ext/subghz/new.sub" in fake.files
    assert tool.Snapshot.exists()


def test_worst_case(fake):
    before = owner(fake)
    out = ok(fake, "worst-case", "--meters", "5", "--runs", "2", "--do", "export", "--times", "2", "--hold", "0")
    assert out.count("export: ok, ok; rows in the files: 5, 5") == 2, out
    assert owner(fake) == before and not tool.Snapshot.exists()


def test_worst_case_detail(fake):
    out = ok(fake, "worst-case", "--meters", "3", "--do", "detail", "--times", "2", "--hold", "0")
    assert "detail: ok, ok" in out, out
    fake.reading = "Driver: no memory"
    code, out = run(fake, "worst-case", "--meters", "3", "--do", "detail", "--times", "1", "--hold", "0")
    assert code == 1 and "detail: Driver: no memory" in out, out


def test_synthetic_for_an_old_build(fake):
    """The list is in the format of the build that will read it."""
    meters = link.DATA + "/meters.csv"
    ok(fake, "snapshot")
    ok(fake, "synthetic", "3")
    assert fake.files[meters].startswith(b"# wM-Buster meters v3\nABC,90000000,01,07,-60,38,0,"), fake.files[meters]
    assert tool.is_synthetic(fake.files[meters])
    fake.files[FAP] += b"# wM-Buster meters v2\n"
    ok(fake, "synthetic", "3")
    assert fake.files[meters].startswith(b"# wM-Buster meters v2\n") and tool.is_synthetic(fake.files[meters])
    assert not tool.is_synthetic(b"# wM-Buster meters v3\nABC,12345678,01\n")
    ok(fake, "restore")


def test_worst_case_port_closed(fake):
    before = owner(fake)
    closed = []
    leave = tool.Cli.leave
    def spy(cli, line):
        leave(cli, line)
        closed.append((line, cli.s.is_open))
    tool.Cli.leave = spy
    try:
        out = ok(fake, "worst-case", "--meters", "3", "--hold", "0", "--port-closed", "--do", "keys", "--times", "1")
        assert "on Scan with the port open again" in out and "back in the menu" in out and "keys: ok" in out, out
        assert closed[0][0].startswith("input send ok short") and not closed[0][1] and not fake.held, closed
        out = ok(fake, "worst-case", "--meters", "3", "--hold", "0", "--port-closed", "--on-scan")
        assert "back in the menu" not in out, out
        # The release got lost with the port: the app must close all the same.
        tool.Cli.leave = lambda cli, line: leave(cli, line.split("\r")[0])
        ok(fake, "worst-case", "--meters", "3", "--hold", "0", "--port-closed")
    finally:
        tool.Cli.leave = leave
    assert not fake.held and not tool.Snapshot.exists()
    assert owner(fake) == before


def test_worst_case_on_scan(fake):
    before = owner(fake)
    out = ok(fake, "worst-case", "--meters", "3", "--hold", "0", "--on-scan", "--keep")
    assert "on Scan (largest" in out and fake.place == "menu", out
    ok(fake, "restore")
    # A wrong turn: the screen is not Scan.
    fake.at["Scan", 2] = lambda: (setattr(fake, "worker", True), setattr(fake, "place", "nowhere"))
    code, out = run(fake, "worst-case", "--meters", "3", "--hold", "0", "--on-scan")
    assert code == 1 and "expected scan" in out, out
    for more in (("--do", "keys"), ("--reopen-scan",)):
        code, out = run(fake, "worst-case", "--on-scan", *more)
        assert code == 1 and "--on-scan stays on Scan" in out, out
    assert owner(fake) == before


def test_worst_case_after_a_crash(fake):
    before = owner(fake)
    fake.at["Export CSV", 1] = fake.out_of_memory
    code, out = run(fake, "worst-case", "--do", "export", "--hold", "0")
    assert code == 1 and "REBOOTED" in out and "out of memory" in out, out
    assert owner(fake) == before and fake.place == "desktop", out


def reboot_at(event, n, step, reading):
    """A test of the line about a reboot in place of the nth event."""
    def test(fake):
        before = owner(fake)
        fake.at[event, n] = fake.out_of_memory
        code, out = run(fake, "worst-case", "--meters", "3", "--do", "export", "--times", "2", "--hold", "0",
                        "--reopen-scan")
        assert code == 1 and f'REBOOTED or lost at step "{step}"; last heap reading: {reading}' in out, out
        assert "(Flipper crashed / out of memory; up" in out, out
        assert owner(fake) == before and fake.place == "desktop", out
    return test


test_reboot_at_launch = reboot_at("wM-Buster", 1, "launching the app", "87.9 KB free on the desktop")
test_reboot_opening_scan = reboot_at("Scan", 1, "opening Scan", "19.5 KB free in the menu, largest block 11.7 KB, "
                                     "lowest since boot 1.2 KB")
test_reboot_leaving_scan = reboot_at("scan back", 1, "leaving Scan", "13.7 KB free on Scan")
test_reboot_opening_rpc = reboot_at("start rpc", 1, "opening RPC", "19.5 KB free back in the menu")
test_reboot_at_the_second_export = reboot_at("Export CSV", 2, "export 2 of 2", "19.5 KB free back in the menu")
test_reboot_closing_rpc = reboot_at("stop rpc", 1, "closing RPC", "19.5 KB free back in the menu")
test_reboot_reopening_scan = reboot_at("Scan", 2, "opening Scan after RPC", "19.5 KB free in the menu after RPC")
test_reboot_looking_at_scan = reboot_at("start rpc", 2, "looking at Scan over RPC", "13.7 KB free after OK on Scan")


def test_a_flipper_that_stays_away(fake):
    before = owner(fake)
    fake.at["Scan", 1] = fake.out_of_memory
    reconnect, first = tool.reconnect, [True]

    def away(cli):
        if first and first.pop():
            raise link.LostError("the Flipper did not come back on USB")
        reconnect(cli)
    tool.reconnect = away
    code, out = run(fake, "worst-case", "--meters", "3")
    assert code == 1 and 'run 1: lost at step "opening Scan"' in out and "did not come back" in out, out
    assert owner(fake) == before, out


def test_reception_after_an_action(fake):
    for action, stops, state in (("keys", False, "running"), ("export", True, "stopped")):
        fake.stops_reception = stops
        out = ok(fake, "worst-case", "--meters", "3", "--do", action, "--times", "1", "--hold", "0")
        assert f"{action}: ok" in out and f"; reception after that: {state}\n" in out, out
        assert "Scan after RPC" not in out, out


def test_reopen_scan(fake):
    fake.stops_reception = True
    before = owner(fake)
    out = ok(fake, "worst-case", "--meters", "3", "--do", "keys", "--times", "1", "--hold", "0", "--reopen-scan",
             "--keep")
    assert "stopped; Scan after RPC: opened (19.5 KB free before it, 13.7 KB on it; lowest 1.2 KB with the look over RPC)" in out, out
    assert fake.app == "wM-Buster" and fake.place == "menu" and fake.worker, "--keep ends in the menu"
    ok(fake, "restore")
    assert owner(fake) == before


def test_reopen_scan_refused(fake):
    before = owner(fake)
    # With the reception still on, so the thread is there though Scan is not.
    fake.at["Scan", 2] = lambda: fake.show_popup("Not enough memory")
    fake.at["Scan", 4] = lambda: None  # the popup is over, or the key was lost
    code, out = run(fake, "worst-case", "--meters", "3", "--runs", "3", "--hold", "0", "--reopen-scan")
    assert code == 1 and "NOT OPENED, the screen is popup:not-enough-memory (19.5 KB free before it)" in out, out
    assert "NOT OPENED, the screen is menu:scan" in out and "1 of 3 runs ok" in out, out
    assert ("menu", "back") not in fake.keys and owner(fake) == before, out


def test_reopen_scan_after_the_app_closed(fake):
    """The OK for Scan must not go to the desktop."""
    def close():
        fake.close_app()
        fake.end_rpc()
    fake.at["stop rpc", 1] = close
    before = owner(fake)
    code, out = run(fake, "worst-case", "--meters", "3", "--hold", "0", "--reopen-scan")
    assert code == 1 and 'STOPPED at step "closing RPC"' in out and "is not open" in out, out
    assert fake.keys.count(("desktop", "ok")) == 1, "the one of the launch"
    assert owner(fake) == before, out


def test_one_prompt_after_rpc(fake):
    """None without the CR; a second one would end the next command's answer."""
    cli = link.Cli(fake.port)
    for _ in range(3):
        with link.Rpc(cli):
            pass
        left = cli.read()  # waits 0.1 s
        assert not left, repr(left)
    cli.close()


def test_worst_case_after_an_error(fake):
    before = owner(fake)
    fake.exit_after = "Keys"
    code, out = run(fake, "worst-case", "--do", "keys", "--hold", "0")
    assert code == 1 and "STOPPED" in out, out
    assert owner(fake) == before, out


def test_worst_case_interrupted(fake):
    before = owner(fake)
    ok(fake, "snapshot")

    def stop():
        while not fake.worker:
            time.sleep(0.02)
        os.kill(os.getpid(), signal.SIGTERM)
    threading.Thread(target=stop, daemon=True).start()
    code, out = run(fake, "worst-case")
    assert code == 130 and "Restored" in out, out
    assert owner(fake) == before and tool.Snapshot.exists(), "a snapshot from before is kept"


def test_worst_case_interrupted_with_a_key_down(fake):
    """The app closes only after the release."""
    before = owner(fake)
    cmd, down = tool.Cli.cmd, []

    def cut(cli, line, *more):
        out = cmd(cli, line, *more)
        if line == "input send ok press" and fake.app and not down:
            down.append(set(fake.held))
            raise KeyboardInterrupt
        return out
    tool.Cli.cmd = cut
    code, out = run(fake, "worst-case", "--meters", "3")
    assert down == [{"ok"}] and code == 130 and "Restored" in out, out
    assert not fake.held and owner(fake) == before and not tool.Snapshot.exists(), out


def test_worst_case_interrupted_during_reboot(fake):
    before = owner(fake)

    def reboot():
        fake.rpc = fake.stream = False
        fake.app, fake.place = None, "desktop"
        os.unlink(fake.port)  # gone from USB for a second, as in a real reboot
        os.close(fake.slave)
        os.close(fake.master)
        os.kill(os.getpid(), signal.SIGTERM)
        time.sleep(1)
        fake.plug_in()
    fake.reboot = reboot
    code, out = run(fake, "worst-case", "--meters", "5")
    assert code == 130 and owner(fake) == before and not tool.Snapshot.exists(), out


def lose_link_before(call, at):
    """The first call finds the port gone, as pyserial says it; args[at] is the Cli."""
    first = [True]

    def gone():
        raise termios.error(6, "Device not configured")

    def wrapped(*args):
        if first and first.pop():
            args[at].s.reset_input_buffer = gone
        return call(*args)
    return wrapped


def test_link_lost_during_restore(fake):
    before = owner(fake)
    tool.Snapshot.compare = lose_link_before(tool.Snapshot.compare, 1)
    code, out = run(fake, "worst-case", "--meters", "3", "--hold", "0")
    assert code == 0 and "trying again" in out and owner(fake) == before, out


def test_link_lost_before_the_runs(fake):
    before = owner(fake)
    tool.put_synthetic = lose_link_before(tool.put_synthetic, 0)
    code, out = run(fake, "worst-case", "--meters", "3", "--hold", "0")
    assert code == 1 and "the Flipper is gone" in out and owner(fake) == before, out


def test_a_cut_short_snapshot_is_none(fake):
    get = tool.Cli.get

    def cut(*_):
        raise KeyboardInterrupt
    tool.Cli.get = cut
    assert run(fake, "snapshot")[0] == 130
    tool.Cli.get = get
    assert not os.path.exists(tool.SNAPSHOT)
    os.makedirs(tool.SNAPSHOT)  # killed before it could clean up
    assert "snapshot    none" in ok(fake, "status")
    no(fake, "no snapshot", "restore")
    ok(fake, "worst-case", "--meters", "5", "--hold", "0")


def test_restore_reopens_an_app_that_was_open(fake):
    fake.app, fake.place = "wM-Buster", "menu"
    ok(fake, "snapshot")
    assert fake.app is None
    out = ok(fake, "restore")
    assert "Opened the app again" in out and fake.app == "wM-Buster", out


def test_cli_only_reads(fake):
    for command in ("date 2030-01-01 00:00:00 1", "help \x7f\x7f\x7f\x7f\x7fvibro 1", "top", "vibro 1",
                    "storage list /ext\rvibro 1", "storage remove " + KEYS_FILE, "input send ok short"):
        no(fake, "not a read-only command", "cli", command)
    assert "keys.csv" in ok(fake, "cli", "storage", "list", f'"{link.DATA}"')


def test_bad_steps(fake):
    ok(fake, "snapshot")
    ok(fake, "launch")
    for step in ("=:ok", "= :wait", "=\u00dcnknown:ok", "wait", "enter", "menu:ok@twice", "menu:scan:ok@"):
        no(fake, "not a", "key", step)


def test_install(fake):
    no(fake, "no snapshot", "install", __file__)
    ok(fake, "snapshot")
    no(fake, "is not a .fap", "install", __file__)


# A make ending in I reads as l in the small font; "?" is what the check allows.
TITLES = ("ABC 90000001", "XYZ 9000ABCD", "ZRI 9FEDCBA0", "??? 900000EF")


def test_finder_is_named(_):
    for ident in TITLES:
        for pinned in (False, True):
            for kind in ({}, {"hist": (-104,), "interval": 0}, {"hist": (-50, -50), "packets": 4000}):
                frame = finder(ident, pinned, **kind).frame()
                got = screen.app_screen(frame)
                assert got == "detail:finder", (ident, pinned, kind, got, frame.lines())


def test_detail_pages_keep_their_names(_):
    pages = (("info", "ENC", ("Scan", "Unpin", "Data")), ("data", "12 pkt", ("Info", "Raw", "RSSI")),
             ("data", "12 pkt", ("Info", "Key", "Encr")), ("encr", "encrypted", ("Data", "Key", "RSSI")),
             ("data", "12 pkt", ("Info", "Raw", "Hist")), ("encr", "decrypted", ("Data", None, "Hist")),
             ("hist", "30 days", ("Data", None, "RSSI")), ("hist", "30 days", ("Encr", None, "RSSI")),
             ("rssi", "-68 dBm", ("Hist", "Find", None)),
             ("rssi", "-68 dBm", ("Data", "Find", None)), ("rssi", "-68 dBm", ("Encr", "Find", None)))
    for ident in TITLES:
        for pinned in (False, True):
            for name, right, buttons in pages:
                c = Canvas()
                title_bar(c, ident, pinned, right, "primary" if name == "info" else "secondary")
                footer(c, *buttons)
                got = screen.app_screen(c.frame())
                assert got == "detail:" + name, (ident, pinned, name, got)


def test_key_screens_are_named(_):
    for ident in TITLES:
        for name, line in (("key-entry", "Key " + ident), ("keys", ident)):
            c = Canvas()
            c.text(2, 12, line)
            got = screen.app_screen(c.frame())
            assert got == name, (ident, name, got, c.frame().lines())


def test_not_the_finder(_):
    """Only the title bar of the app, with its pin mark or none, is the Finder."""
    def bar_with(x=2, y=0, mark=()):
        c = Canvas()
        c.bar(0, y, 128, 11)
        for box in mark:
            c.clear(*box)
        c.text(x, y + 9, "ABC 90000001", inverted=True)
        return c

    head, stem = (2, 2, 3, 3), (3, 5, 1, 3)
    others = {"a row lower down": bar_with(y=20),
              "an ID beside its place": bar_with(x=12),
              "no mark, the ID where the mark puts it": bar_with(x=7),
              "a head without a stem": bar_with(x=7, mark=[head]),
              "another mark": bar_with(x=7, mark=[(2, 2, 3, 6)]),
              "a mark and a speck": bar_with(x=7, mark=[head, stem, (0, 9, 1, 1)])}
    for what, c in others.items():
        got = screen.app_screen(c.frame())
        assert got is None, (what, got, c.frame().lines())


def test_keys_on_the_finder(fake):
    ok(fake, "snapshot")
    ok(fake, "launch")
    for fake.pinned in (False, True):
        fake.place = "finder"
        ok(fake, "key", "detail:finder:ok")
        assert fake.keys[-1] == ("finder", "ok") and fake.place == "signal", fake.keys[-3:]


def test_text_is_found_and_read(_):
    c = Canvas()
    c.bar(0, 0, 123, 15)
    c.text(8, 11, "Export CSV", inverted=True)
    c.text(8, 27, "Database_v2 furi_check")
    c.text(8, 45, "Not enough memory", "primary")
    frame = screen.Frame(c.data())
    assert frame.selected("Scan", "Export CSV") == "Export CSV"
    assert not frame.find("Data") and not frame.find("Database_v2", inverted=True)
    assert frame.lines() == ["Export CSV", "Database_v2 furi_check", "Not enough memory"], frame.lines()


def fake_died(args):
    """Without the fake the tool would only wait for the port, a minute each time."""
    traceback.print_exception(args.exc_type, args.exc_value, args.exc_traceback, file=sys.__stderr__)
    sys.__stderr__.flush()
    os._exit(1)


def run_one(name):
    threading.excepthook = fake_died
    link_sleep = time.sleep
    tool.time = link.time = type("Fast", (), {  # the waits for a real device, shortened
        "sleep": staticmethod(lambda s: link_sleep(min(s, 0.02))), "time": staticmethod(time.time)})
    folder = tempfile.mkdtemp()
    tool.SNAPSHOT = os.path.join(folder, "snapshot")
    fake, code = Fake(folder), 0
    try:
        globals()[name](fake)
    except BaseException:
        code = 1
        traceback.print_exc(limit=-3)
    fake.alive = False
    shutil.rmtree(folder, ignore_errors=True)
    sys.stdout.flush()
    sys.stderr.flush()
    os._exit(code)


def main():
    """Every test in a process of its own, all at once."""
    if len(sys.argv) > 1:
        # A test that hangs says where and fails.
        faulthandler.dump_traceback_later(LIMIT, exit=True)
        run_one(sys.argv[1])
    names = [n for n in globals() if n.startswith("test_")]
    running = {n: subprocess.Popen([sys.executable, "-B", __file__, n], stdout=subprocess.PIPE,
                                   stderr=subprocess.STDOUT, text=True) for n in names}
    failed = 0
    for name, process in running.items():
        out, _ = process.communicate()
        failed += process.returncode != 0
        if process.returncode:
            print(f"FAIL {name}\n{out}")
    print(f"flipper: {len(names) - failed} of {len(names)} tests passed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
