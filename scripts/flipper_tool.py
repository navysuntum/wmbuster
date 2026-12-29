"""Drives wM-Buster on a connected Flipper. Run it through scripts/flipper.

Look (changes nothing on the Flipper):
  status              open app, uptime, free heap, installed .fap, snapshot
  screen [--png F]    name of the screen on show; --text adds the text on it
  cli COMMAND...      one CLI command that only reads: loader info, free, top 0,
                      uptime, date, device_info, storage list PATH, storage stat
                      PATH, storage md5 PATH and a few more (an error lists all)
  log SECONDS         the firmware's log
  get REMOTE LOCAL    copy a file off the card
  crash [--png F]     after a reboot: uptime and the crash popup, which stays
                      until --dismiss or a key closes it

The owner's data. Every command further down needs a snapshot:
  snapshot            close wM-Buster, copy its data folder, its .fap and
                      /ext/subghz to .cache/flipper-snapshot/
  compare             list what differs from the snapshot
  restore             put the data and the .fap back, compare, delete the
                      snapshot (--keep leaves it). /ext/subghz is only compared.

Drive:
  reboot              close wM-Buster, reboot, wait for the CLI
  install FAP         put a build in place of the installed .fap
  synthetic [N]       replace meters.csv by N made-up meters, mode S1
  launch [--reboot]   open the app from the Apps menu, as a user does
  key STEP...         press keys in the app, see below
  quit                Back on the main menu, which closes the app
  close               close the app from outside (loader close)
  clear-meters        Clear meters, confirmed; only with synthetic meters
  worst-case          the worst memory case, start to end, with its own
                      snapshot and restore. A run that reboots the Flipper is
                      reported with its step and the last heap reading;
                      `worst-case -h` lists the options

A STEP is [SCREEN:]KEY. KEY is up, down, left, right, ok, back, or KEY@long.
SCREEN is a name that `screen` prints (`menu` stands for every menu:...), or
=TEXT for text on the screen. A key goes out only while wM-Buster is open and
that screen is shown; else the command stops with exit code 1. `SCREEN:wait`
sends nothing and waits for the screen. Example:
  scripts/flipper key menu:scan:ok scan:left config:back scan:back
"""

import argparse
import hashlib
import json
import os
import re
import shutil
import signal
import sys
import time

from flipper_link import (DATA, KEYS, ROOT, Cli, FlipperError, LostError, Rpc, find_port, manifest,
                          reboot, reconnect)
from flipper_screen import CRASH, Frame, app_screen, is_desktop, is_firmware_menu, save_png

APP = manifest()
SUBGHZ = "/ext/subghz"
SNAPSHOT = os.path.join(ROOT, ".cache", "flipper-snapshot")
METERS, SETTINGS = DATA + "/meters.csv", DATA + "/settings.txt"
WORKER = "WmbusWorker"  # the receiver's thread, wmbus_worker.c
# `cli` passes these on: the first ones only as they stand (`date` with an
# argument sets the clock), the others with arguments.
READ_ONLY = ("loader info", "loader list", "free", "free_blocks", "top 0", "uptime", "date", "help",
             "device_info")
READ_ONLY_ARGS = ("info", "storage info", "storage list", "storage stat", "storage tree", "storage md5")


class RefusedError(FlipperError):
    """The firmware did not load the app for want of memory."""


def say(text):
    try:
        print(text, flush=True)
    except BrokenPipeError:
        # `| head` has gone: a restore must still go on to its end.
        sys.stdout = open(os.devnull, "w")


# ---------- the owner's data ----------

def md5(data):
    return hashlib.md5(data).hexdigest()


class Snapshot:
    """A copy of the owner's files in SNAPSHOT. It holds real keys and meter
    IDs: nothing here prints their contents."""

    def __init__(self):
        path = os.path.join(SNAPSHOT, "manifest.json")
        if not os.path.exists(path):
            raise FlipperError("no snapshot of the owner's files; run `scripts/flipper snapshot`")
        with open(path) as f:
            self.m = json.load(f)

    @staticmethod
    def exists():
        """Without its manifest, written last, it is only a cut short copy."""
        return os.path.exists(os.path.join(SNAPSHOT, "manifest.json"))

    @staticmethod
    def take(cli):
        if Snapshot.exists():
            raise FlipperError(f"a snapshot is already there ({SNAPSHOT}): the owner's state "
                               "from before earlier tests. Restore it first")
        shutil.rmtree(SNAPSHOT, ignore_errors=True)
        try:
            return Snapshot._copy(cli)
        except BaseException:
            shutil.rmtree(SNAPSHOT, ignore_errors=True)
            raise

    @staticmethod
    def _copy(cli):
        name = cli.running()
        if name and name != APP["name"]:
            raise FlipperError(f"another app is open ({name}); leave it alone and try later")
        if name:
            cli.close_app()  # it saves its list, which belongs in the copy
        apps = cli.find_apps()
        files, dirs = {}, []
        for root in (DATA, SUBGHZ):
            if cli.exists(root):
                found, below = cli.walk(root)
                files.update(found)
                dirs += [root] + below
        os.makedirs(SNAPSHOT, mode=0o700)
        sums = {}
        for path in [*files, *apps]:
            data = cli.get(path)
            sums[path] = md5(data)
            if cli.md5(path) != sums[path]:
                raise FlipperError(f"{path}: damaged on the way; no snapshot taken")
            local = os.path.join(SNAPSHOT, "files" + path)
            os.makedirs(os.path.dirname(local), exist_ok=True)
            with open(local, "wb") as f:
                f.write(data)
        with open(os.path.join(SNAPSHOT, "manifest.json.tmp"), "w") as f:
            json.dump({"was_open": bool(name), "apps": apps, "files": sums, "dirs": dirs}, f, indent=1)
        os.rename(f.name, os.path.join(SNAPSHOT, "manifest.json"))
        return Snapshot()

    def app(self):
        """Path of the installed .fap."""
        apps = self.m["apps"]
        if len(apps) != 1:
            raise FlipperError(f"expected one installed {APP['appid']}.fap, found {len(apps)}: "
                               f"{', '.join(apps) or 'none'}")
        return apps[0]

    def compare(self, cli):
        """{path: 'missing' | 'changed' | 'new'} against the card."""
        files, dirs = {}, []
        for root in (DATA, SUBGHZ):
            if cli.exists(root):
                found, below = cli.walk(root)
                files.update(found)
                dirs += [root] + below
        files.update({a: None for a in cli.find_apps()})
        out = {}
        for path, want in self.m["files"].items():
            if path not in files:
                out[path] = "missing"
            elif cli.md5(path) != want:
                out[path] = "changed"
        out.update({p: "new" for p in files if p not in self.m["files"]})
        out.update({d: "missing" for d in self.m["dirs"] if d not in dirs})
        out.update({d: "new" for d in dirs if d not in self.m["dirs"]})
        return out

    def restore(self, cli):
        """Put everything but /ext/subghz back. Returns what still differs."""
        name = cli.running()
        if name and name != APP["name"]:
            raise FlipperError(f"another app is open ({name}); close it, then restore again")
        if name:
            cli.close_app()  # or it writes its list over the restored one
        diff = {p: k for p, k in self.compare(cli).items() if not p.startswith(SUBGHZ)}
        for path in sorted((p for p, k in diff.items() if k == "new"), key=len, reverse=True):
            cli.remove(path)
        for path in sorted(p for p, k in diff.items() if k == "missing" and p in self.m["dirs"]):
            cli.mkdir(path)
        for path, kind in diff.items():
            if kind != "new" and path in self.m["files"]:
                with open(os.path.join(SNAPSHOT, "files" + path), "rb") as f:
                    cli.put(path, f.read())
        return self.compare(cli)

    @staticmethod
    def delete():
        shutil.rmtree(SNAPSHOT)


def restore(cli, keep):
    """Restore, check, and drop the snapshot when all is as it was."""
    snap = Snapshot()
    diff = snap.restore(cli)
    if diff:
        show_diff(diff)
        raise FlipperError(f"not everything is as it was; the snapshot stays in {SNAPSHOT}")
    say("Restored: the data folder, the .fap and /ext/subghz match the snapshot.")
    if keep:
        say("The snapshot is kept.")
        return
    if snap.m["was_open"]:
        cli.cmd(f'loader open "{snap.app()}"')
        say("Opened the app again, as it was at the start.")
    Snapshot.delete()
    say("Snapshot deleted.")


def show_diff(diff):
    for path, kind in sorted(diff.items()):
        say(f"  {kind:<8} {path}")


# ---------- synthetic meters ----------

# One make per driver pack, the unknown ABC for the misc one.
MAKES = ("ABC", "TCH", "QDS", "DME", "APA", "KAM", "BMT")


def telegram(make, ident, i, encrypted):
    """A made-up OMS water telegram of 63 bytes, about as long as real ones; an
    encrypted one names mode 5, and no key opens it."""
    m = sum((ord(c) - 64) << shift for c, shift in zip(make, (10, 5, 0)))
    if encrypted:
        body = bytes((i * 31 + j * 7 + 1) & 255 for j in range(48))
    else:
        body = bytes.fromhex(f"0C13{i:02d}5634{i % 10:02d}" "0B3B120000" f"0A5A2{i % 10}01"
                             f"4C13{i:02d}00200{i % 10}" "426C7F2C" f"8C0113{i:02d}00100{i % 10}" "82016C5F2C"
                             f"02FD74{i:02X}0E").ljust(48, b"\x2F")
    head = bytes([0x44]) + m.to_bytes(2, "little") + ident.to_bytes(4, "little") + bytes([1, 7, 0x7A, i, 0])
    frame = head + (b"\x30\x05" if encrypted else b"\0\0") + body
    return bytes([len(frame)]) + frame


def synthetic_meters(n):
    """meters.csv with n made-up meters: of 8, one sends only encrypted and one
    both ways."""
    out = "# wM-Buster meters v3\n"
    for i in range(n):
        ident, make = 0x90000000 + i, MAKES[i % len(MAKES)]
        enc = i % 8 in (3, 5)
        both = i % 8 == 5
        clear = b"" if enc and not both else telegram(make, ident, i, False)
        out += (f"{make},{ident:08X},01,07,-{60 + i},{38 - i},{(3 if both else 38 - i) if enc else 0},00,60,"
                f"{60 if enc else 0},{1700000000 + i},{clear.hex().upper()},"
                f"{telegram(make, ident, i, True).hex().upper() if enc else ''}\n")
    return out.encode()


def synthetic_meters_v2(n):
    """The same for builds up to 1.15.2: 125 characters of text and 48 bytes of APDU
    each, about what real ones have."""
    out = "# wM-Buster meters v2\n"
    for i in range(n):
        text = "\\n".join([f"Synthetic water meter {i:02d}", f"Total volume   {100 + i}.{i:03d} m3",
                           f"Flow temperature 2{i % 10} C", f"Target volume  {90 + i}.000 m3",
                           f"Battery life 1{i % 10} years", "Status OK"]) + "\\n"
        apdu = "".join(f"{(i * 7 + j) & 255:02X}" for j in range(48))
        out += (f"ABC,{0x90000000 + i:08X},01,07,-{60 + i},5,7A,00,60,{1700000000 + i},{apdu},"
                f"{100 + i} m3,{text}\n")
    return out.encode()


def is_synthetic(data):
    """Whether a meters.csv holds made-up meters and nothing else."""
    rows = [r for r in data.decode(errors="replace").splitlines() if r and not r.startswith("#")]
    return bool(rows) and all(re.match(rf"({'|'.join(MAKES)}),900000[0-9A-F]{{2}},", r) for r in rows)


def put_synthetic(cli, n, module="Auto", build=b""):
    """Mode S1: in T1 and C1 the neighbours' meters get into the list. `build`
    is the .fap that will read them."""
    if not 1 <= n <= 32:
        raise FlipperError("the app holds 1 to 32 meters")
    cli.mkdir(DATA)
    old = b"# wM-Buster meters v2\n" in build
    cli.put(METERS, synthetic_meters_v2(n) if old else synthetic_meters(n))
    cli.put(SETTINGS, (f"# wM-Buster settings\nmode=S1\nfilter=All\nsort=Signal\nmodule={module}\n"
                       "column=Type\nsound=Off\nvibration=Off\nled=On\n").encode())
    # What an interrupted save left would take the place of the new list.
    for rest in (METERS + ".tmp", METERS + ".ok"):
        if cli.exists(rest):
            cli.remove(rest)


# ---------- keys ----------

def shows(frame, want):
    """Whether the frame is the wanted screen: a name, the part of a name
    before a colon, or =TEXT."""
    if want.startswith("="):
        return any(frame.find(want[1:], f) for f in ("secondary", "primary"))
    name = app_screen(frame)
    return name is not None and (name == want or name.startswith(want + ":"))


def refused(screen, key):
    """Why this key must not go to this screen, or None."""
    if screen is None:
        return "the screen is not one that scripts/flipper knows (name it with =TEXT)"
    if key == "back" and screen.startswith("menu:"):
        return "Back on the main menu closes the app; use `scripts/flipper quit`"
    if key == "back" and screen.startswith("popup:"):
        return ("the popup closes by itself, and Back after that would close the app; "
                "wait with menu:wait")
    if screen == "clear-dialog" and key not in ("left", "back"):
        return "this deletes the meter list; use `scripts/flipper clear-meters`"
    if screen == "key-entry" and key != "back":
        return "keys.csv must not change; only Back is sent here"
    return None


class Session:
    """wM-Buster open, its screen on show over RPC. Every key is checked."""

    def __init__(self, cli):
        need_app(cli)
        self.rpc = Rpc(cli)

    def __enter__(self):
        return self

    def __exit__(self, *error):
        self.rpc.__exit__(*error)

    def frame(self):
        return Frame(self.rpc.frame)

    def screen(self):
        return app_screen(self.frame())

    def wait(self, want, secs=8):
        """Until the screen is shown; FlipperError if it is not."""
        stop = time.time() + secs
        while not shows(self.frame(), want):
            if time.time() > stop:
                raise FlipperError(f"expected {want}, but the screen is {self.screen() or 'unknown'}")
            self.rpc.pump(0.1)

    def settle(self, secs):
        """Until the screen is one of the known ones; its name, or None."""
        stop = time.time() + secs
        while self.screen() is None and time.time() < stop:
            self.rpc.pump(0.1)
        return self.screen()

    def press(self, key, want=None, long=False, allow=False):
        """allow: for the commands of their own that `refused` points to."""
        if want:
            self.wait(want, 3)
        else:
            self.settle(3)
        # The lock is asked last but one: its answer brings the newest screen too.
        if not self.rpc.app_open():
            raise FlipperError(f"{APP['name']} is not open any more; the key was not sent")
        frame = self.frame()
        if want and not shows(frame, want):
            raise FlipperError(f"{want} is gone; the key was not sent")
        screen = app_screen(frame)
        named = bool(want) and want.startswith("=")
        why = None if allow or (screen is None and named and key != "back") else refused(screen, key)
        if why:
            raise FlipperError(f"`{key}` not sent: {why}")
        self.rpc.key(key, long)
        self.rpc.pump(0.4)
        return screen


def need_app(cli):
    name = cli.running()
    if name != APP["name"]:
        raise FlipperError(f"{APP['name']} is not open ({name or 'no app'} is); no key was sent")


def parse_step(step):
    want, _, key = step.rpartition(":")
    key, at, how = key.partition("@")
    if want.startswith("=") and not re.fullmatch(r"=[ -~]*[!-~][ -~]*", want):
        raise FlipperError(f"not a text on the screen: {want!r}; =TEXT takes ASCII characters")
    if (key not in KEYS and key != "wait") or at + how not in ("", "@long") or (key == "wait" and not want):
        raise FlipperError(f"not a step: {step!r}; it is [SCREEN:]KEY or SCREEN:wait")
    return want or None, key, how == "long"


# ---------- outside the app ----------

def move(rpc, key):
    """Up or down in a menu on the way from the desktop to the app."""
    if rpc.app_open():
        raise FlipperError("an app opened by itself; no key was sent")
    rpc.key(key)
    rpc.pump(0.4)


def until_shown(rpc, check, secs):
    stop = time.time() + secs
    while not check(Frame(rpc.frame)):
        if time.time() > stop:
            return False
        rpc.pump(0.1)
    return True


def select(cli, folder, name, label):
    """Move the file browser's cursor to a row."""
    with Rpc(cli) as rpc:
        select_row(rpc, folder, name, label)


def select_row(rpc, folder, name, label):
    row = lambda frame: frame.find(label, inverted=True)
    if not until_shown(rpc, lambda f: not is_firmware_menu(f) and f.has_cursor(), 5):
        raise FlipperError(f"the Apps list did not open; the screen says {Frame(rpc.frame).lines()}")
    # The browser lists folders first, by name; go the shorter way round.
    folders = sorted((n for n in folder if folder[n] is None), key=str.lower)
    near = folders.index(name) + 1 <= (len(folder) + 1) / 2 if name in folders else True
    for _ in range(len(folder) + 2):
        if until_shown(rpc, row, 0.2):
            return
        move(rpc, "down" if near else "up")
    if not until_shown(rpc, row, 1):
        raise FlipperError(f"{label!r} is not in the Apps list")


def launch(cli, path):
    """Open the .fap from the desktop through the Apps menu. The menu stays in
    the heap, so the app has 11.5 KB less than after `loader open`.

    Each OK goes out over the CLI after the RPC session that checked the screen
    has ended. What a menu allocates while a session is open lies behind the
    session's memory; the hole left there is not there for a user, and the
    firmware then often refuses to load the app."""
    if cli.running():
        raise FlipperError("an app is open; close it before launching")
    folders = path.split("/")[3:-1]
    listing, at = [], "/ext/apps"
    for name in folders:
        listing.append(dict(cli.ls(at)))
        at += "/" + name
    listing.append(dict(cli.ls(at)))

    frame = shot(cli)
    if crash_text(frame):
        raise FlipperError(f"an earlier crash is on show ({crash_text(frame)}); read it, then "
                           "`scripts/flipper crash --dismiss`")
    if not is_desktop(frame):
        raise FlipperError(f"the desktop is not on show; use --reboot. The screen says {frame.lines()}")
    for _ in range(4):
        cli_key(cli, "ok", None)
        time.sleep(1)
        # A desktop animation can take an OK for itself.
        if not is_desktop(shot(cli)):
            break
    with Rpc(cli) as rpc:
        for _ in range(12):
            if until_shown(rpc, lambda f: f.find("Apps", "primary"), 0.5):
                break
            if not is_firmware_menu(Frame(rpc.frame)):
                raise FlipperError("the main menu did not open; the screen says "
                                   f"{Frame(rpc.frame).lines()}")
            move(rpc, "down")
        else:
            raise FlipperError("no Apps in the main menu")
    cli_key(cli, "ok", None)
    time.sleep(0.8)
    for name, folder in zip(folders, listing):
        select(cli, folder, name, name)
        cli_key(cli, "ok", None)
        time.sleep(0.8)
    select(cli, listing[-1], None, APP["name"])
    cli_key(cli, "ok", None)
    stop = time.time() + 10
    while cli.running() != APP["name"]:
        if time.time() > stop:
            frame = shot(cli)
            if any("Out of Memory" in line for line in frame.lines()):
                raise RefusedError("the firmware refused to load the app (Out of Memory)")
            raise FlipperError(f"the app did not start; the screen says {frame.lines()}")
        time.sleep(0.3)
    time.sleep(2.5)  # the meter list loads


def reboot_and_launch(cli, path, run=None, tries=4):
    """Returns how often the firmware refused to load the app first. run: the
    Progress to keep."""
    for refusals in range(tries):
        if run:
            run.step = "rebooting"
        reboot(cli)
        if run:
            run.heap("on the desktop")
            run.step = "launching the app"
        try:
            launch(cli, path)
            return refusals
        except RefusedError:
            if refusals == tries - 1:
                raise


def cli_key(cli, key, app, kinds=("press", "short", "release")):
    """A key press without a look at the screen, for where an RPC session would
    change what is measured. The caller knows the screen by other means. Never
    make this a command: such keys once reached the owner's files."""
    if cli.running() != app:
        raise FlipperError(f"`{key}` not sent: {app or 'the Apps list'} is not in front")
    for kind in kinds:
        cli.cmd(f"input send {key} {kind}")


def shot(cli):
    with Rpc(cli) as rpc:
        return Frame(rpc.frame)


# ---------- the worst memory case ----------

def kb(n):
    return f"{n / 1024:.1f} KB" if n >= 1024 else f"{n} B"


class Progress:
    """How far a run got, for the line about a reboot: over RPC there is no CLI
    to ask, and afterwards the numbers are gone."""

    def __init__(self, cli):
        self.cli, self.step, self.last = cli, "rebooting", "none in this run"

    def heap(self, where):
        heap = self.cli.heap()
        self.last = (f"{kb(heap['free'])} free {where}, largest block {kb(heap['block'])}, "
                     f"lowest since boot {kb(heap['min'])}")
        return heap

    def __str__(self):
        return f"at step \"{self.step}\"; last heap reading: {self.last}"


def receiving(cli):
    """Whether the receiver's thread lives."""
    return WORKER in cli.cmd("top 0")


def scan_and_leave(cli, run, stay):
    """Open Scan from the main menu, right after the launch, and leave it unless
    `stay`: the reception goes on. No RPC session here, as on Scan it costs the last heap
    and is not part of the case. That Scan is open shows by its receiver thread."""
    before = run.heap("in the menu")
    run.step = "opening Scan"
    cli_key(cli, "ok", APP["name"])
    stop = time.time() + 5
    while not receiving(cli):
        if time.time() > stop:
            raise FlipperError(f"Scan did not open ({kb(before['free'])} free in the menu)")
        time.sleep(0.3)
    time.sleep(1)
    scan = run.heap("on Scan")
    if stay:
        return before, scan, scan
    return before, scan, leave_scan(cli, run)


def leave_scan(cli, run):
    run.step = "leaving Scan"
    cli_key(cli, "back", APP["name"])
    time.sleep(1.2)
    need_app(cli)
    return run.heap("back in the menu")


def scan_port_closed(cli, run, stay):
    """As scan_and_leave, but with the serial port closed from the moment Scan
    opens until it has been open for 3 s, as without a computer: only then is
    the external CC1101 used. It is given back when the port opens, so on Scan."""
    before = run.heap("in the menu")
    run.step = "opening Scan with the port closed"
    cli_key(cli, "ok", APP["name"], kinds=("press",))
    # No Back behind them: the CLI drops the rest of a longer queue, often after
    # `back press`, and with a key held down the app does not close.
    cli.leave("input send ok short\rinput send ok release")
    time.sleep(3)
    run.step = "opening the port"
    cli.open()
    cli_key(cli, "ok", APP["name"], kinds=("release",))  # in case it was dropped; else ignored
    if not receiving(cli):
        raise FlipperError(f"Scan did not open ({kb(before['free'])} free in the menu)")
    scan = run.heap("on Scan with the port open again")
    if stay:
        return before, scan, scan
    return before, scan, leave_scan(cli, run)


def reopen_scan(cli, run):
    """Open Scan once more, now that the RPC session is closed. The caller has
    just seen menu:scan. Returns (what to print, whether Scan opened)."""
    before = run.heap("in the menu after RPC")
    run.step = "opening Scan after RPC"
    cli_key(cli, "ok", APP["name"])
    time.sleep(0.5)  # not longer: "Not enough memory" closes by itself after 2 s
    run.heap("after OK on Scan, after RPC")  # for a reboot in the next step
    # The thread proves nothing if the reception never stopped, so look; only
    # now, as the session takes the memory that Scan needs.
    run.step = "looking at Scan over RPC"
    with Session(cli) as session:
        stop = time.time() + 2
        while (session.screen() or "menu").startswith("menu") and time.time() < stop:
            session.rpc.pump(0.1)
        screen = session.screen()
    run.step = "leaving Scan after RPC"
    free = f"{kb(before['free'])} free before it"
    if screen != "scan":
        need_app(cli)
        return f"NOT OPENED, the screen is {screen or 'unknown'} ({free})", False
    # Read again: 0.5 s after OK 6 KB less were free than on the first Scan,
    # probably the external CC1101's plugin, not yet unloaded.
    scan = run.heap("on Scan, after the look")
    # Back to the menu, where every run ends, for the steps after --keep.
    cli_key(cli, "back", APP["name"])
    time.sleep(1.2)
    need_app(cli)
    return (f"opened ({free}, {kb(scan['free'])} on it; lowest {kb(scan['min'])} with the look over RPC)",
            True)


def do_export(session):
    session.press("down", "menu:scan")
    session.press("down", "menu:keys")
    session.press("ok", "menu:export")
    session.wait("popup", 5)
    result = session.screen().split(":")[1]
    session.wait("menu:scan")
    return result


def do_keys(session):
    session.press("down", "menu:scan")
    session.press("ok", "menu:keys")
    stop = time.time() + 5
    while (session.screen() or "menu").startswith("menu"):
        if time.time() > stop:
            raise FlipperError("Keys did not open")
        session.rpc.pump(0.1)
    result = session.screen()
    if result == "keys":
        session.press("back", "keys")
    session.wait("menu:scan")
    return result.split(":")[-1]


def do_detail(session):
    """The next meter of the list: its Data page, for which a driver pack is
    loaded, and back to the main menu."""
    session.press("ok", "menu:scan")
    session.press("down", "scan")
    session.press("ok", "scan")
    session.press("right", "detail:info")
    session.wait("detail:data")
    lines = session.frame().lines()
    session.press("back", "detail:data")
    session.press("back", "scan")
    session.wait("menu:scan")
    # view_detail.c writes this in the place of the readings.
    return next((t for t in lines if t.startswith("Driver:")), "detail")


ACTIONS = {"export": (do_export, "exported"), "keys": (do_keys, "keys"), "detail": (do_detail, "detail")}


def worst_run(cli, app, args, run):
    """One run. Returns (the line to print, whether all went well)."""
    refusals = reboot_and_launch(cli, app, run)
    opening = scan_port_closed if args.port_closed else scan_and_leave
    menu, scan, left = opening(cli, run, args.on_scan)
    exports = {n for n, _ in cli.ls(DATA + "/export")}
    action, good = ACTIONS.get(args.do, (None, None))
    results = []
    run.step = "opening RPC"
    with Session(cli) as session:
        for n in range(args.times if action else 0):
            run.step = f"{args.do} {n + 1} of {args.times}"
            results.append(action(session))
        run.step = "holding RPC open"
        session.rpc.pump(args.hold)
        session.wait("scan" if args.on_scan else "menu:scan", 3)
        run.step = "closing RPC"
    after = run.heap("after RPC")
    need_app(cli)
    if args.on_scan:
        run.step = "leaving Scan after RPC"
        cli_key(cli, "back", APP["name"])
        time.sleep(1.2)
        need_app(cli)
    run.step = "reading the results"
    free = [f"free {kb(menu['free'])} in the menu",
            f"{kb(scan['free'])} on Scan" + (" with the port open again" if args.port_closed else "")]
    if left is not scan:
        free.append(f"{kb(left['free'])} back in the menu")
    line = (f"{', '.join(free)} (largest block {kb(left['block'])}); lowest {kb(left['min'])} before RPC, "
            f"{kb(after['min'])} with the screen on RPC")
    if refusals:
        line += f"; the firmware refused to load the app {refusals} x before that"
    ok = True
    if args.do:
        ok = all(r == good for r in results)
        line += f"; {args.do}: " + ", ".join("ok" if r == good else r for r in results)
    if args.do == "export":
        # The popup alone does not show that the rows are there.
        new = [n for n, _ in cli.ls(DATA + "/export") if n not in exports]
        rows = [len(cli.get(f"{DATA}/export/{n}").splitlines()) - 1 for n in sorted(new)]
        line += f"; rows in the files: {', '.join(map(str, rows)) or 'no file'}"
        ok = ok and len(rows) == args.times and all(r == args.meters for r in rows)
    if args.do:
        # No failure either way: the app stops it when it is short of memory.
        line += f"; reception after that: {'running' if receiving(cli) else 'stopped'}"
    if args.reopen_scan:
        text, opened = reopen_scan(cli, run)
        line += f"; Scan after RPC: {text}"
        ok = ok and opened
    return line, ok


def crash_text(frame):
    lines = frame.lines()
    crashed = frame.find(CRASH) or frame.find(CRASH, "primary")
    return " / ".join(lines) if crashed else None


def dismiss_crash(cli):
    """Close the crash popup. It stays through a reboot until a key closes it."""
    cli_key(cli, "back", None)
    time.sleep(1)
    if crash_text(shot(cli)):
        raise FlipperError("the crash popup does not close")


def cmd_worst_case(args):
    if not 1 <= args.meters <= 32 or args.runs < 1 or args.times < 1:
        raise FlipperError("--meters is 1 to 32, --runs and --times at least 1")
    if args.on_scan and (args.do or args.reopen_scan):
        raise FlipperError("--on-scan stays on Scan: not with --do or --reopen-scan")
    build = read_fap(args.fap) if args.fap else None
    failed = 0
    cli = Cli(find_port(args.port))
    had = Snapshot.exists()
    snap = Snapshot() if had else Snapshot.take(cli)
    say("Using the snapshot from before." if had else "Snapshot taken.")
    keep = False
    try:
        if cli.running():
            if cli.running() != APP["name"]:
                raise FlipperError(f"another app is open ({cli.running()})")
            cli.close_app()
        app = snap.app()
        if build:
            cli.put(app, build)
        build = cli.get(app)
        say(f"{args.runs} x {args.meters} synthetic meters, S1, Module {args.module}, build "
            f"{md5(build)[:8]}")
        for number in range(1, args.runs + 1):
            put_synthetic(cli, args.meters, args.module, build)
            run = Progress(cli)
            try:
                line, ok = worst_run(cli, app, args, run)
            except LostError as e:
                try:
                    reconnect(cli)
                except LostError as gone:
                    raise LostError(f"run {number}: lost {run}; {gone}")
                frame = shot(cli)
                why = crash_text(frame) or "no crash popup"
                if crash_text(frame):
                    dismiss_crash(cli)
                line, ok = f"REBOOTED or lost {run} ({why}; up {cli.uptime()} s): {e}", False
                if args.png:
                    save_png([frame], args.png)
            except FlipperError as e:
                line, ok = f"STOPPED {run}: {e}", False
                if args.png:
                    shot(cli).png(args.png)
            failed += not ok
            say(f"run {number}: {'ok' if ok else 'FAILED'}: {line}")
            if args.keep and number == args.runs and ok:
                break
            if cli.running():
                cli.close_app()
        keep = args.keep and ok
        say(f"{args.runs - failed} of {args.runs} runs ok")
    except BaseException as e:
        say(f"Stopped by {type(e).__name__}: {e}")
        raise
    finally:
        # From here on Ctrl-C and a timeout must not cut the restore short.
        for sig in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP):
            signal.signal(sig, signal.SIG_IGN)
        if keep:
            say("Left open with the synthetic meters. `scripts/flipper restore` when you are done.")
        else:
            restore_after(cli, had)
        cli.close()
    return 1 if failed else 0


def restore_after(cli, keep):
    """Restore whatever happened before, also when the Flipper just rebooted."""
    try:
        for attempt in range(3):
            try:
                if attempt:
                    reconnect(cli)
                else:
                    # A new link: an error may have left the old one inside an RPC session.
                    cli.close()
                    cli.open()
                # Stopped in the middle of cli_key: a key still down keeps the app from closing.
                for key in ("ok", "back"):
                    cli.cmd(f"input send {key} release")
                return restore(cli, keep)
            except (LostError, *cli.lost) as e:
                # Also when the signal came during a reboot: there is no port then.
                say(f"No link ({e}); trying again.")
                lost = e
        raise lost
    except Exception as e:
        raise FlipperError(f"THE OWNER'S FILES ARE NOT RESTORED ({e}). They are in {SNAPSHOT}. "
                           "Connect the Flipper and run `scripts/flipper restore`")


# ---------- commands ----------

def cmd_status(cli, args):
    name, heap = cli.running(), cli.heap()
    say(f"open app    {name or 'none'}")
    say(f"uptime      {cli.uptime()} s")
    say(f"free heap   {kb(heap['free'])}, largest block {kb(heap['block'])}, "
        f"lowest since boot {kb(heap['min'])}")
    for path in cli.find_apps() or ["not installed"]:
        say(f"installed   {path}")
    say(f"snapshot    {'yes, not restored yet: ' + SNAPSHOT if Snapshot.exists() else 'none'}")


def cmd_screen(cli, args):
    frame = shot(cli)
    if cli.running() == APP["name"]:
        say(app_screen(frame) or "unknown screen of the app")
    else:
        say("desktop" if is_desktop(frame) else "main menu of the firmware" if is_firmware_menu(frame)
            else "outside the app")
    if args.text:
        for line in frame.lines():
            say("  " + line)
    if args.png:
        frame.png(args.png)


def cmd_cli(cli, args):
    line = " ".join(" ".join(args.command).split(" "))
    # Printable characters only: the CLI is a line editor, a backspace rewrites the command.
    if not re.fullmatch(r"[ -~]+", line) or not (
            line in READ_ONLY + READ_ONLY_ARGS or line.startswith(tuple(c + " " for c in READ_ONLY_ARGS))):
        raise FlipperError(f"not a read-only command: {line!r}. Allowed: "
                           f"{', '.join(READ_ONLY)}; with arguments: {', '.join(READ_ONLY_ARGS)}")
    say(re.sub(r"\x1b\[[0-9;?]*[A-Za-z]", "", cli.cmd(line, 60)))


def cmd_log(cli, args):
    cli.cmd("")
    cli.write(b"log\r")
    stop = time.time() + args.seconds
    while time.time() < stop:
        sys.stdout.write(cli.read().decode(errors="replace").replace("\r", ""))
        sys.stdout.flush()
    cli.write(b"\x03")
    cli.until()


def cmd_get(cli, args):
    data = cli.get(args.remote)
    if md5(data) != cli.md5(args.remote):
        raise FlipperError("damaged on the way")
    with open(args.local, "wb") as f:
        f.write(data)
    say(f"{len(data)} bytes")


def cmd_crash(cli, args):
    frame = shot(cli)
    say(f"up {cli.uptime()} s; " + (f"crash popup: {crash_text(frame)}" if crash_text(frame)
                                    else "no crash popup on the screen"))
    if args.png:
        frame.png(args.png)
    if args.dismiss and crash_text(frame):
        dismiss_crash(cli)
        say("closed the popup")


def cmd_snapshot(cli, args):
    snap = Snapshot.take(cli)
    say(f"{len(snap.m['files'])} files in {SNAPSHOT}")


def cmd_compare(cli, args):
    diff = Snapshot().compare(cli)
    if not diff:
        say("No difference.")
        return 0
    show_diff(diff)
    return 1


def cmd_restore(cli, args):
    restore(cli, args.keep)


def cmd_reboot(cli, args):
    Snapshot()
    close(cli)
    reboot(cli)


def close(cli):
    name = cli.running()
    if name and name != APP["name"]:
        raise FlipperError(f"another app is open ({name}); leave it alone")
    if name:
        cli.close_app()


def read_fap(path):
    with open(path, "rb") as f:
        data = f.read()
    if data[:4] != b"\x7fELF":
        raise FlipperError(f"{path} is not a .fap")
    return data


def cmd_install(cli, args):
    path = Snapshot().app()
    data = read_fap(args.fap)
    close(cli)
    cli.put(path, data)
    say(f"{path}: {md5(data)[:8]}")


def cmd_synthetic(cli, args):
    Snapshot()
    close(cli)
    put_synthetic(cli, args.meters, build=cli.get(Snapshot().app()))
    say(f"{args.meters} synthetic meters, mode S1")


def cmd_launch(cli, args):
    path = Snapshot().app()
    if args.reboot:
        close(cli)
        if reboot_and_launch(cli, path):
            say("The firmware refused to load the app at first (Out of Memory).")
    else:
        launch(cli, path)
    say(f"open: {path}")


def cmd_key(cli, args):
    Snapshot()
    steps = [parse_step(s) for s in args.steps]
    frames = []
    with Session(cli) as session:
        try:
            for want, key, long in steps:
                if key == "wait":
                    session.wait(want)
                    say(f"{want} is shown")
                else:
                    before = session.press(key, want, long)
                    say(f"{before or want}: {key}{' (long)' if long else ''} -> "
                        f"{session.settle(1.5) or 'unknown screen'}")
                frames.append(session.frame())
        finally:
            if args.png:
                save_png(frames or [session.frame()], args.png)
    need_app(cli)


def cmd_quit(cli, args):
    Snapshot()
    with Session(cli) as session:
        session.press("back", "menu", allow=True)
    stop = time.time() + 10
    while cli.running():
        if time.time() > stop:
            raise FlipperError("the app did not close")
        time.sleep(0.3)
    say("closed")


def cmd_close(cli, args):
    Snapshot()
    close(cli)
    say("closed")


def cmd_clear_meters(cli, args):
    snap = Snapshot()
    need_app(cli)
    if not cli.exists(METERS) or not is_synthetic(cli.get(METERS)):
        raise FlipperError("meters.csv on the card is not a list of synthetic meters "
                           "(`scripts/flipper synthetic`, then launch); nothing was pressed")
    if METERS in snap.m["files"] and not os.path.exists(os.path.join(SNAPSHOT, "files" + METERS)):
        raise FlipperError("the snapshot has lost the owner's meters.csv; nothing was pressed")
    with Session(cli) as session:
        session.wait("menu", 3)
        for _ in range(5):
            if session.screen() == "menu:clear":
                break
            session.press("down", "menu")
        session.press("ok", "menu:clear")
        session.wait("clear-dialog", 5)
        session.press("right", "clear-dialog", allow=True)
        session.wait("popup", 5)
        result = session.frame().lines()
        done = session.screen() == "popup:cleared"
        session.wait("menu")
    say(" / ".join(result))
    need_app(cli)
    if not done or cli.exists(METERS):
        raise FlipperError("the list was not cleared")
    say(f"lowest free heap since boot: {kb(cli.heap()['min'])}")


def main(argv=None):
    p = argparse.ArgumentParser(prog="scripts/flipper", description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--port", help="the Flipper's serial port, if there is more than one")
    sub = p.add_subparsers(dest="name", required=True, metavar="COMMAND")

    def command(name, run, *options):
        c = sub.add_parser(name)
        for flags, more in options:
            c.add_argument(*flags, **more)
        c.set_defaults(run=run)

    png = (("--png",), {"metavar": "FILE"})
    command("status", cmd_status)
    command("screen", cmd_screen, png, (("--text",), {"action": "store_true"}))
    command("cli", cmd_cli, (("command",), {"nargs": "+"}))
    command("log", cmd_log, (("seconds",), {"type": float}))
    command("get", cmd_get, (("remote",), {}), (("local",), {}))
    command("crash", cmd_crash, png, (("--dismiss",), {"action": "store_true"}))
    command("snapshot", cmd_snapshot)
    command("compare", cmd_compare)
    command("restore", cmd_restore, (("--keep",), {"action": "store_true"}))
    command("reboot", cmd_reboot)
    command("install", cmd_install, (("fap",), {}))
    command("synthetic", cmd_synthetic, (("meters",), {"type": int, "nargs": "?", "default": 32}))
    command("launch", cmd_launch, (("--reboot",), {"action": "store_true"}))
    command("key", cmd_key, (("steps",), {"nargs": "+", "metavar": "STEP"}), png)
    command("quit", cmd_quit)
    command("close", cmd_close)
    command("clear-meters", cmd_clear_meters)
    command("worst-case", cmd_worst_case,
            (("--meters",), {"type": int, "default": 32}),
            (("--runs",), {"type": int, "default": 1}),
            (("--do",), {"choices": sorted(ACTIONS), "help": "what to open while the screen is on RPC; the run then "
                                                          "says whether the reception still runs"}),
            (("--times",), {"type": int, "default": 3, "help": "how often per run (default 3)"}),
            (("--hold",), {"type": float, "default": 5, "metavar": "SECONDS",
                           "help": "how long the RPC session stays after that (default 5)"}),
            (("--reopen-scan",), {"action": "store_true",
                                  "help": "after that, with RPC closed, open Scan again; the run fails "
                                          "if it does not open, as with \"Not enough memory\""}),
            (("--port-closed",), {"action": "store_true",
                                  "help": "open Scan with the serial port closed, as without a computer: only "
                                          "then is the external CC1101 used"}),
            (("--on-scan",), {"action": "store_true",
                              "help": "open the RPC session on Scan, not from the main menu"}),
            (("--module",), {"choices": ("Auto", "Internal", "External"), "default": "Auto"}),
            (("--fap",), {"help": "test this build instead of the installed one"}),
            (("--keep",), {"action": "store_true",
                           "help": "leave the app open in the last run's state, for clear-meters; "
                                   "restore yourself"}),
            (("--png",), {"metavar": "FILE", "help": "the screen after a failed run"}))
    args = p.parse_args(argv)

    def stop(*_):
        raise KeyboardInterrupt

    signal.signal(signal.SIGTERM, stop)
    signal.signal(signal.SIGHUP, stop)
    cli = None
    try:
        if args.run is cmd_worst_case:
            return cmd_worst_case(args)
        cli = Cli(find_port(args.port))
        return args.run(cli, args) or 0
    except (FlipperError, OSError) as e:
        print(f"scripts/flipper: {e}", file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        print("scripts/flipper: stopped", file=sys.stderr)
        return 130
    finally:
        if cli:
            cli.close()


if __name__ == "__main__":
    sys.exit(main())
