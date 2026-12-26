"""The USB link to the Flipper: CLI, card, RPC session. Shared by scripts/ram
and scripts/flipper, which run it with the toolchain's python3 (it has pyserial).

One program at a time holds the port. CLI commands and the screen share it: an
Rpc is a session started on an open Cli, and the CLI is back after Rpc.stop().
"""

import glob
import os
import re
import termios
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DATA = "/ext/apps_data/wmbuster"
PROMPT = b">: "


class FlipperError(Exception):
    """Something is not as the caller needs it; the message says what."""


class LostError(FlipperError):
    """No link to the Flipper: unplugged, rebooting, or the port is taken."""


def manifest():
    """appid, name and fap_category from application.fam."""
    fam = open(os.path.join(ROOT, "application.fam")).read()
    return {k: re.search(rf'\b{k}="([^"]+)"', fam).group(1)
            for k in ("appid", "name", "fap_category")}


def find_port(arg=None):
    if arg:
        return arg
    ports = sorted(glob.glob("/dev/cu.usbmodemflip*") + glob.glob("/dev/ttyACM*"))
    if not ports:
        raise FlipperError("no Flipper on USB (pass --port)")
    return ports[0]


class Cli:
    def __init__(self, port):
        self.port = port
        self.open()

    def open(self):
        import serial

        # pyserial lets termios.error through, which is no OSError.
        self.lost = (serial.SerialException, OSError, termios.error)
        try:
            self.s = serial.Serial(self.port, 230400, timeout=0.1, write_timeout=10, exclusive=True)
        except self.lost as e:
            raise LostError(f"cannot open {self.port} ({e}); close qFlipper, lab.flipper.net, "
                               "the Sidefin panel or another CLI session")
        try:
            time.sleep(0.3)
            self.read()
            self.write(b"\r")
            self.until()
        except FlipperError:
            self.close()
            raise

    def close(self):
        try:
            self.s.close()
        except self.lost:
            pass

    def leave(self, line):
        """Send a last command and close the port before the Flipper acts on it:
        its CLI still takes what arrived before DTR fell. open() comes back."""
        self.write(line.encode() + b"\r")
        try:
            self.s.dtr = False  # at once; close() alone may take longer
        except self.lost:
            pass  # a pseudo-terminal has no DTR
        time.sleep(0.05)
        self.close()

    # ---- bytes ----

    def read(self):
        try:
            return self.s.read(self.s.in_waiting or 1)
        except self.lost as e:
            raise LostError(f"the Flipper is gone ({e})")

    def write(self, data):
        try:
            self.s.write(data)
        except self.lost as e:
            raise LostError(f"the Flipper is gone ({e})")

    def until(self, end=PROMPT, timeout=15):
        """Everything up to and with `end`, which must come last."""
        got, stop = b"", time.time() + timeout
        while not got.endswith(end):
            more = self.read()
            got += more
            if more:
                stop = max(stop, time.time() + 2)
            elif time.time() > stop:
                raise LostError(f"no answer from the Flipper (last: {got[-80:]!r})")
        return got

    def exactly(self, n, timeout=15):
        got, stop = b"", time.time() + timeout
        while len(got) < n:
            try:
                got += self.s.read(n - len(got))
            except self.lost as e:
                raise LostError(f"the Flipper is gone ({e})")
            if time.time() > stop:
                raise LostError("the Flipper stopped sending a file")
        return got

    def line(self, timeout=15):
        """One line, read byte by byte so nothing after it is taken."""
        got = b""
        while not got.endswith(b"\n"):
            got += self.exactly(1, timeout)
        return got

    # ---- commands ----

    def cmd(self, line, timeout=15):
        """The output of one CLI command, without its echo and the prompt."""
        try:
            self.s.reset_input_buffer()
        except self.lost as e:
            raise LostError(f"the Flipper is gone ({e})")
        self.write(line.encode() + b"\r")
        out = self.until(timeout=timeout).decode(errors="replace")
        return out.partition("\n")[2].removesuffix(PROMPT.decode()).strip("\r\n")

    def running(self):
        """Name of the open app, or None."""
        out = self.cmd("loader info")
        if "No application is running" in out:
            return None
        m = re.search(r'Application "(.*)" is running', out)
        if not m:
            raise FlipperError(f"unexpected `loader info` output: {out!r}")
        return m.group(1)

    def close_app(self, timeout=10):
        """Close the open app the way the firmware does; it saves its data."""
        stop = time.time() + timeout
        self.cmd("loader close")
        while self.running():
            if time.time() > stop:
                raise FlipperError("the open app did not close")
            time.sleep(0.3)

    def heap(self):
        out, vals = self.cmd("free"), {}
        for key, pat in (("free", r"Free heap size: (\d+)"),
                         ("min", r"Minimum heap size: (\d+)"),
                         ("block", r"Maximum heap block: (\d+)")):
            m = re.search(pat, out)
            if not m:
                raise FlipperError(f"unexpected `free` output: {out!r}")
            vals[key] = int(m.group(1))
        return vals

    def uptime(self):
        """Seconds since the last boot."""
        out = self.cmd("uptime")
        m = re.search(r"Uptime: (\d+)h(\d+)m(\d+)s", out)
        if not m:
            raise FlipperError(f"unexpected `uptime` output: {out!r}")
        h, mins, s = map(int, m.groups())
        return h * 3600 + mins * 60 + s

    # ---- the SD card ----

    def _storage(self, what, path, timeout=60):
        if '"' in path or "\r" in path:
            raise FlipperError(f"cannot name this path on the CLI: {path!r}")
        out = self.cmd(f'storage {what} "{path}"', timeout)
        m = re.search(r"Storage error: (.*)", out)
        return out, m.group(1).strip() if m else None

    def exists(self, path):
        _, error = self._storage("stat", path)
        if error and "not exist" not in error:
            raise FlipperError(f"{path}: {error}")
        return not error

    def ls(self, path):
        """[(name, size)]; the size of a folder is None. [] if path is missing."""
        out, error = self._storage("list", path)
        if error:
            if "not exist" in error:
                return []
            raise FlipperError(f"{path}: {error}")
        found = []
        for line in out.splitlines():
            m = re.match(r"\s*\[D\] (.+?)\s*$", line)
            if m:
                found.append((m.group(1), None))
            m = re.match(r"\s*\[F\] (.+) (\d+)b\s*$", line)
            if m:
                found.append((m.group(1), int(m.group(2))))
        return found

    def walk(self, path):
        """({file: size}, [folder]) of everything below path."""
        files, dirs = {}, []
        for name, size in self.ls(path):
            if size is None:
                dirs.append(f"{path}/{name}")
                more, below = self.walk(f"{path}/{name}")
                files.update(more)
                dirs += below
            else:
                files[f"{path}/{name}"] = size
        return files, dirs

    def md5(self, path):
        out, error = self._storage("md5", path)
        m = re.search(r"\b[0-9a-f]{32}\b", out)
        if error or not m:
            raise FlipperError(f"{path}: {error or out!r}")
        return m.group(0)

    def get(self, path, chunk=4096):
        self.cmd("")  # nothing unread before the transfer
        self.write(f'storage read_chunks "{path}" {chunk}\r'.encode())
        self.line()
        head = self.line().decode(errors="replace").strip()
        m = re.match(r"Size: (\d+)$", head)
        if not m:
            self.until()
            raise FlipperError(f"{path}: {head}")
        left, data = int(m.group(1)), b""
        while left:
            while not self.line().endswith(b"Ready?\r\n"):
                pass
            self.write(b"y")
            data += self.exactly(min(left, chunk))
            left -= min(left, chunk)
        self.until()
        return data

    def put(self, path, data, chunk=4096):
        """Write the file, replacing an old one, and check what arrived."""
        import hashlib

        if self.exists(path):
            self.remove(path)
        for at in range(0, len(data) or 1, chunk):
            part = data[at:at + chunk]
            self.cmd("")
            self.write(f'storage write_chunk "{path}" {len(part)}\r'.encode())
            self.line()
            answer = self.line(60).decode(errors="replace").strip()
            if answer != "Ready":
                self.until()
                raise FlipperError(f"{path}: {answer}")
            self.write(part)
            self.until(timeout=60)
        if self.md5(path) != hashlib.md5(data).hexdigest():
            raise FlipperError(f"{path}: damaged while it was written")

    def remove(self, path):
        _, error = self._storage("remove", path)
        if error:
            raise FlipperError(f"{path}: {error}")

    def mkdir(self, path):
        _, error = self._storage("mkdir", path)
        if error and "already exist" not in error:
            raise FlipperError(f"{path}: {error}")

    def find_apps(self):
        """Every copy of this app's .fap in its category folder, one folder deep."""
        app = manifest()
        base, fap = f"/ext/apps/{app['fap_category']}", app["appid"] + ".fap"
        found = []
        for name, size in self.ls(base):
            if size is not None and name == fap:
                found.append(f"{base}/{name}")
            elif size is None:
                found += [f"{base}/{name}/{fap}" for n, s in self.ls(f"{base}/{name}")
                          if n == fap and s is not None]
        return found


def wait_for_port(port, secs=60):
    """After a reboot: until the port has gone and is back, and the CLI is up."""
    gone_by = time.time() + 10
    while os.path.exists(port) and time.time() < gone_by:
        time.sleep(0.2)
    stop = time.time() + secs
    while not os.path.exists(port):
        if time.time() > stop:
            raise LostError("the Flipper did not come back on USB")
        time.sleep(0.5)
    time.sleep(4)


def reconnect(cli):
    """After the Flipper rebooted by itself or the link broke."""
    cli.close()
    wait_for_port(cli.port)
    cli.open()


def reboot(cli):
    """Reboot and connect again. The caller has closed the app."""
    if cli.running():
        raise FlipperError("an app is open; close it before the reboot, or it loses its data")
    cli.write(b"power reboot\r")
    time.sleep(0.5)
    reconnect(cli)
    time.sleep(2)


# ---------- RPC ----------

KEYS = {"up": 0, "down": 1, "right": 2, "left": 3, "ok": 4, "back": 5}
PRESS, RELEASE, SHORT, LONG = 0, 1, 2, 3
# Fields of the firmware's PB.Main message.
APP_LOCK_REQUEST, APP_LOCK_RESPONSE, STOP_SESSION = 17, 18, 19
START_STREAM, STOP_STREAM, SCREEN_FRAME, SEND_INPUT = 20, 21, 22, 23


def varint(n):
    out = b""
    while True:
        out += bytes([n & 127 | (128 if n > 127 else 0)])
        n >>= 7
        if not n:
            return out


def _number(data, i):
    value = shift = 0
    while True:
        byte = data[i]
        i += 1
        value |= (byte & 127) << shift
        shift += 7
        if byte < 128:
            return value, i


def message(data):
    """{field: value} of a protobuf message with varints and byte strings only."""
    out, i = {}, 0
    while i < len(data):
        tag, i = _number(data, i)
        if tag & 7 == 0:
            out[tag >> 3], i = _number(data, i)
        elif tag & 7 == 2:
            n, i = _number(data, i)
            out[tag >> 3], i = data[i:i + n], i + n
        else:
            raise FlipperError("unexpected RPC message")
    return out


class Rpc:
    """An RPC session with the screen shown, on an open Cli: use it with `with`,
    and the CLI is back afterwards, also after an error. It costs the Flipper
    about 17 KB of heap while it is open."""

    def __enter__(self):
        return self

    def __exit__(self, kind, *_):
        if not (kind and issubclass(kind, LostError)):
            self.stop()

    def __init__(self, cli):
        self.cli, self.id, self.buffer = cli, 0, b""
        self.frame, self.locked_answer = None, None
        cli.cmd("")
        cli.write(b"start_rpc_session\r")
        got = b""
        while not (b"start_rpc_session" in got and got.endswith(b"\n")):
            got += cli.exactly(1, 4)
        self.send(START_STREAM)
        stop = time.time() + 4
        while self.frame is None:
            self.pump(0.05)
            if time.time() > stop:
                raise LostError("the Flipper sent no screen")
        self.pump(0.2)

    def send(self, field, payload=b""):
        self.id += 1
        body = b"\x08" + varint(self.id) + varint(field << 3 | 2) + varint(len(payload)) + payload
        self.cli.write(varint(len(body)) + body)

    def pump(self, secs):
        """Take what arrives during `secs`; self.frame is the newest screen."""
        stop = time.time() + secs
        while True:
            self.buffer += self.cli.read()
            while self.buffer:
                try:
                    size, i = _number(self.buffer, 0)
                except IndexError:
                    break
                if len(self.buffer) < i + size:
                    break
                got = message(self.buffer[i:i + size])
                self.buffer = self.buffer[i + size:]
                if SCREEN_FRAME in got:
                    self.frame = message(got[SCREEN_FRAME]).get(1, self.frame)
                if APP_LOCK_RESPONSE in got:
                    self.locked_answer = bool(message(got[APP_LOCK_RESPONSE]).get(1, 0))
            if time.time() >= stop:
                return

    def app_open(self):
        """Whether any app is open, by the loader's lock."""
        self.locked_answer = None
        self.send(APP_LOCK_REQUEST)
        stop = time.time() + 4
        while self.locked_answer is None:
            self.pump(0.02)
            if time.time() > stop:
                raise LostError("the Flipper did not answer over RPC")
        return self.locked_answer

    def key(self, key, long=False):
        """Send a key press. No checks: callers go through flipper_tool."""
        for kind in (PRESS, LONG if long else SHORT, RELEASE):
            payload = b"\x08" + varint(KEYS[key]) if KEYS[key] else b""
            self.send(SEND_INPUT, payload + (b"\x10" + varint(kind) if kind else b""))

    def stop(self):
        """End the session; the CLI is back. The firmware's command ends only
        with a byte that comes after the session was closed (rpc_cli.c): it
        takes the CR, and one prompt follows."""
        self.send(STOP_STREAM)
        self.send(STOP_SESSION)
        time.sleep(0.3)  # a CR too early would still go to the session
        self.cli.write(b"\r")
        self.cli.until(timeout=8)
