"""RAM use of wM-Buster: from the build (static) or on a Flipper (device).

Run it through scripts/ram, which picks the toolchain's python3 from .ufbt/
(it has pyserial). Subcommands:

  static              sections, struct sizes and the biggest static buffers
                      of the last build (.ufbt/build/wmbuster_d.elf)
  device              free heap on a connected Flipper with the app closed
                      and open, launched the same way every time

device options: --reboot (clean heap minimum first), --app PATH (the .fap
on the SD card), --port DEV, --wait SEC, --keep-open, --min-free KB (exit 1
when less stays free while the app runs).
"""

import argparse
import glob
import os
import re
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ELF = os.path.join(ROOT, ".ufbt", "build", "wmbuster_d.elf")
STRUCTS = ("WmbusApp", "WmbusMeter", "DetailModel")


def tool(name):
    hits = glob.glob(os.path.join(ROOT, ".ufbt", "toolchain", "*", "bin", name))
    if not hits:
        sys.exit(f"scripts/ram: {name} not found; bootstrap with scripts/ufbt first")
    return hits[0]


def run(cmd):
    return subprocess.run(cmd, check=True, capture_output=True, text=True).stdout


# ---------- static ----------

def cmd_static(args):
    if not os.path.exists(ELF):
        sys.exit("scripts/ram: no build yet; run scripts/ufbt first")
    sections = {}
    for line in run([tool("arm-none-eabi-size"), "-A", ELF]).splitlines():
        m = re.match(r"^\.(text|rodata|data|bss)\s+(\d+)", line)
        if m:
            sections[m.group(1)] = int(m.group(2))
    loaded = sum(sections.values())
    print("Sections loaded into RAM (bytes):")
    for k in ("text", "rodata", "data", "bss"):
        print(f"  .{k:<7} {sections.get(k, 0):>7}")
    print(f"  {'total':<8} {loaded:>7}")

    gdb = [tool("arm-none-eabi-gdb"), "-batch"]
    for s in STRUCTS:
        gdb += ["-ex", f"print sizeof({s})"]
    out = run(gdb + [ELF])
    sizes = re.findall(r"^\$\d+ = (\d+)", out, re.M)
    print("Structs (bytes):")
    for name, size in zip(STRUCTS, sizes):
        print(f"  {name:<12} {int(size):>7}")

    syms = []
    for line in run([tool("arm-none-eabi-nm"), "-S", "--size-sort", "-t", "d", ELF]).splitlines():
        parts = line.split()
        if len(parts) == 4 and parts[2] in "bBdD":
            syms.append((int(parts[1]), parts[3]))
    print(f"Biggest static buffers (top {args.top}):")
    for size, name in sorted(syms, reverse=True)[: args.top]:
        print(f"  {size:>7}  {name}")


# ---------- device ----------

class Cli:
    def __init__(self, port):
        import serial  # the toolchain python has pyserial

        try:
            self.s = serial.Serial(port, 230400, timeout=1)
        except serial.SerialException as e:
            sys.exit(f"scripts/ram: cannot open {port} ({e}); close qFlipper, "
                     "lab.flipper.net or another CLI session")
        time.sleep(0.5)
        self.s.read(20000)

    def cmd(self, line, wait=1.0):
        self.s.write((line + "\r\n").encode())
        time.sleep(wait)
        return self.s.read(50000).decode(errors="replace")

    def close(self):
        self.s.close()


def find_port(arg):
    if arg:
        return arg
    ports = sorted(glob.glob("/dev/cu.usbmodemflip*") + glob.glob("/dev/ttyACM*"))
    if not ports:
        sys.exit("scripts/ram: no Flipper on USB (pass --port)")
    return ports[0]


def heap(cli):
    out = cli.cmd("free")
    vals = {}
    for key, pat in (("free", r"Free heap size: (\d+)"),
                     ("min", r"Minimum heap size: (\d+)"),
                     ("block", r"Maximum heap block: (\d+)")):
        m = re.search(pat, out)
        if not m:
            sys.exit(f"scripts/ram: unexpected `free` output:\n{out}")
        vals[key] = int(m.group(1))
    return vals


def default_app(cli):
    fam = open(os.path.join(ROOT, "application.fam")).read()
    cat = re.search(r'fap_category="([^"]+)"', fam).group(1)
    appid = re.search(r'appid="([^"]+)"', fam).group(1)
    base = f"/ext/apps/{cat}"
    candidates = [f"{base}/{appid}.fap"]
    for m in re.finditer(r"\[D\] (\S+)", cli.cmd(f"storage list {base}")):
        candidates.append(f"{base}/{m.group(1)}/{appid}.fap")
    for path in candidates:
        if "File, size" in cli.cmd(f"storage stat {path}", 0.5):
            return path
    sys.exit(f"scripts/ram: {appid}.fap not found under {base}; pass --app")


def wait_for_port(port, secs=60):
    gone_by = time.time() + 10
    while os.path.exists(port) and time.time() < gone_by:
        time.sleep(0.5)
    deadline = time.time() + secs
    while time.time() < deadline:
        if os.path.exists(port):
            time.sleep(4)  # let the CLI come up
            return
        time.sleep(1)
    sys.exit("scripts/ram: the Flipper did not come back after the reboot")


def kb(n):
    return f"{n / 1024:.1f} KB"


def cmd_device(args):
    port = find_port(args.port)
    cli = Cli(port)
    if args.reboot:
        cli.cmd("loader close", 1.5)
        cli.s.write(b"power reboot\r\n")
        time.sleep(0.5)
        cli.close()
        wait_for_port(port)
        cli = Cli(port)
    app = args.app or default_app(cli)

    cli.cmd("loader close", 1.5)
    before = heap(cli)
    cli.cmd(f"loader open {app}", args.wait)
    info = cli.cmd("loader info")
    if "is running" not in info:
        cli.close()
        sys.exit(f"scripts/ram: the app did not start:\n{info}")
    running = heap(cli)
    if not args.keep_open:
        cli.cmd("loader close", 1.5)
    cli.close()

    print(f"App: {app}")
    print(f"  free, app closed     {kb(before['free']):>10}  (largest block {kb(before['block'])})")
    print(f"  free, app open       {kb(running['free']):>10}  (largest block {kb(running['block'])})")
    print(f"  app uses             {kb(before['free'] - running['free']):>10}")
    print(f"  lowest since boot    {kb(running['min']):>10}"
          + ("" if args.reboot else "  (not reset: pass --reboot)"))
    if args.min_free and running["free"] < args.min_free * 1024:
        print(f"FAIL: less than {args.min_free} KB free while the app runs")
        sys.exit(1)


def main():
    p = argparse.ArgumentParser(prog="scripts/ram", description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("static", help="RAM use from the last build")
    s.add_argument("--top", type=int, default=10)
    d = sub.add_parser("device", help="free heap on a connected Flipper")
    d.add_argument("--port")
    d.add_argument("--app", help="the .fap path on the Flipper")
    d.add_argument("--reboot", action="store_true")
    d.add_argument("--wait", type=float, default=5.0, help="seconds to let the app start")
    d.add_argument("--keep-open", action="store_true")
    d.add_argument("--min-free", type=float, metavar="KB")
    args = p.parse_args()
    cmd_static(args) if args.cmd == "static" else cmd_device(args)


if __name__ == "__main__":
    main()
