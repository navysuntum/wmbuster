"""RAM use of wM-Buster: from the build (static) or on a Flipper (device).

Run it through scripts/ram, which picks the toolchain's python3 from .ufbt/
(it has pyserial). Subcommands:

  static              sections, struct sizes and the biggest static buffers
                      of the last build (.ufbt/build/wmbuster_d.elf), or of
                      another one with --elf, and the driver packs beside it
  device              free heap on a connected Flipper with the app closed
                      and open, started with `loader open`: about 11.5 KB
                      more than from the Apps menu. The worst case is
                      `scripts/flipper worst-case`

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

from flipper_link import ROOT, Cli, FlipperError, find_port, reboot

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

def section_sizes(elf):
    out = {}
    for line in run([tool("arm-none-eabi-size"), "-A", elf]).splitlines():
        m = re.match(r"^\.(text|rodata|data|bss)\s+(\d+)", line)
        if m:
            out[m.group(1)] = int(m.group(2))
    return out


def cmd_static(args):
    elf = args.elf or ELF
    if not os.path.exists(elf):
        sys.exit(f"scripts/ram: no {elf}; run scripts/ufbt first")
    sections = section_sizes(elf)
    loaded = sum(sections.values())
    print("Sections loaded into RAM (bytes):")
    for k in ("text", "rodata", "data", "bss"):
        print(f"  .{k:<7} {sections.get(k, 0):>7}")
    print(f"  {'total':<8} {loaded:>7}")

    packs = sorted(glob.glob(os.path.join(os.path.dirname(elf), "wmbuster_?*_d.elf")))
    if packs:
        print("Driver packs, one in RAM while a meter's page is open (bytes, code alone in brackets):")
    for pack in packs:
        part = section_sizes(pack)
        name = os.path.basename(pack)[len("wmbuster_"):-len("_d.elf")]
        print(f"  {name:<8} {sum(part.values()):>7}  ({part.get('text', 0)})")

    gdb = [tool("arm-none-eabi-gdb"), "-batch"]
    for s in STRUCTS:
        gdb += ["-ex", f"print sizeof({s})"]
    out = run(gdb + [elf])
    sizes = re.findall(r"^\$\d+ = (\d+)", out, re.M)
    print("Structs (bytes):")
    for name, size in zip(STRUCTS, sizes):
        print(f"  {name:<12} {int(size):>7}")

    syms = []
    for line in run([tool("arm-none-eabi-nm"), "-S", "--size-sort", "-t", "d", elf]).splitlines():
        parts = line.split()
        if len(parts) == 4 and parts[2] in "bBdD":
            syms.append((int(parts[1]), parts[3]))
    print(f"Biggest static buffers (top {args.top}):")
    for size, name in sorted(syms, reverse=True)[: args.top]:
        print(f"  {size:>7}  {name}")


# ---------- device ----------

def kb(n):
    return f"{n / 1024:.1f} KB"


def cmd_device(args):
    cli = Cli(find_port(args.port))
    if cli.running():
        cli.close_app()
    if args.reboot:
        reboot(cli)
    app = args.app or next(iter(cli.find_apps()), None)
    if not app:
        raise FlipperError("the app is not installed in its category folder; pass --app")
    before = cli.heap()
    cli.cmd(f'loader open "{app}"', args.wait + 15)
    time.sleep(args.wait)
    if not cli.running():
        raise FlipperError("the app did not start")
    running = cli.heap()
    if not args.keep_open:
        cli.close_app()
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
    s.add_argument("--elf", help="another build's wmbuster_d.elf")
    d = sub.add_parser("device", help="free heap on a connected Flipper")
    d.add_argument("--port")
    d.add_argument("--app", help="the .fap path on the Flipper")
    d.add_argument("--reboot", action="store_true")
    d.add_argument("--wait", type=float, default=5.0, help="seconds to let the app start")
    d.add_argument("--keep-open", action="store_true")
    d.add_argument("--min-free", type=float, metavar="KB")
    args = p.parse_args()
    try:
        cmd_static(args) if args.cmd == "static" else cmd_device(args)
    except FlipperError as e:
        sys.exit(f"scripts/ram: {e}")


if __name__ == "__main__":
    main()
