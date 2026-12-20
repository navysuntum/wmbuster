#!/usr/bin/env python3
"""Generate tests/registry_vectors.h from a wmbusmeters clone.

Usage:
    git clone --depth 1 https://github.com/wmbusmeters/wmbusmeters _refs/wmbusmeters
    python3 -I scripts/gen_registry_vectors.py _refs/wmbusmeters          # write header
    python3 -I scripts/gen_registry_vectors.py _refs/wmbusmeters --audit  # MVT report
    python3 -I scripts/gen_registry_vectors.py _refs/wmbusmeters --mvt    # rows to paste
    python3 -I scripts/gen_registry_vectors.py _refs/wmbusmeters --unmapped  # unported drivers

The telegrams are the public test telegrams of wmbusmeters
(`drivers/src/*.xmq` `telegram =` lines and the `// Test:` blocks in
`src/driver_*.cc`). Each one names its upstream driver; UPSTREAM_TO_OURS
below maps that driver to the C symbol of our driver that ports it.
tests/test_registry.c checks that the real registry sends every telegram
to that driver.

--audit runs the same first-match lookup as src/drivers/engine/driver.c
over every upstream `mvt =` row of a mapped driver and prints the rows
our registry sends elsewhere, plus our rows that look transposed (the
row with version and medium swapped is an upstream row). Report only.

--mvt prints the audit's missing rows as C, grouped by the file and
driver they go into, to paste by hand. A row our driver already has but
an earlier registry entry claims is printed as ORDER; a row for a driver
with its own decoder goes under CHECK LAYOUT, because its byte layout
must be checked for that version first.

--unmapped lists the upstream drivers missing from UPSTREAM_TO_OURS:
their rows, where our registry sends each one today, and how many
upstream test telegrams they have. The starting point for new drivers.
"""

import glob
import json
import os
import re
import subprocess
import sys

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
OUT = os.path.join(ROOT, "tests", "registry_vectors.h")
MAX_PER_DRIVER = 3  # telegrams per upstream driver, one per distinct (M, V, T)

# Upstream driver name -> our driver symbol. "name:MFC" overrides the
# entry for telegrams of that manufacturer only. Upstream drivers we do
# not port are left out; their telegrams are skipped.
UPSTREAM_TO_OURS = {
    "abbb23": "wmbus_drv_abb_b23",
    "actislink": "wmbus_drv_actislink",
    "aerius": "wmbus_drv_diehl_aerius",
    "amiplus": "wmbus_drv_apator_amiplus",
    "apator08": "wmbus_drv_apator_08",
    "apator162": "wmbus_drv_apator_162",
    "apator172": "wmbus_drv_apator_172",
    "apatoreitn": "wmbus_drv_apator_hca",
    "apatorna1": "wmbus_drv_apator_na1",
    "aptmbusna": "wmbus_drv_apator_na1_oms",
    "aquastream": "wmbus_drv_apator_aquastream",
    "aventieshca": "wmbus_drv_aventies",
    "aventieswm": "wmbus_drv_aventies",
    "baylanheat": "wmbus_drv_baylanheat",
    "bfw240radio": "wmbus_drv_bfw_radio",
    "brunatawm": "wmbus_drv_brunatawm",
    "c5isf": "wmbus_drv_zenner_c5isf",
    "caltose": "wmbus_drv_zenner_hca",
    "cma10w": "wmbus_drv_cma10w",
    "cma12w": "wmbus_drv_cma12w",
    "compact5": "wmbus_drv_techem_compact5",
    "cyblegas": "wmbus_drv_itron_gas",
    "develco": "wmbus_drv_develco",
    "dme173": "wmbus_drv_diehl_water",
    "dme_07": "wmbus_drv_diehl_water",
    "ebeco500": "wmbus_drv_ebeco500",
    "ebzwmbe": "wmbus_drv_ebzwmbe",
    "ehzp": "wmbus_drv_emh_ehzp",
    "ei6500": "wmbus_drv_ei6500",
    "elf": "wmbus_drv_apator_elf",
    "elf2": "wmbus_drv_apator_elf",
    "elster": "wmbus_drv_elster",
    "eltako": "wmbus_drv_eltako",
    "elvsense": "wmbus_drv_elvsense",
    "em24": "wmbus_drv_em24",
    "emerlin868": "wmbus_drv_elr",
    "enercal": "wmbus_drv_gwf",
    "engelmann_faw": "wmbus_drv_engelmann_faw",
    "esyswm": "wmbus_drv_esys_wm",
    "eurisii": "wmbus_drv_eurisii",
    "ev200": "wmbus_drv_elr",
    "evo868": "wmbus_drv_maddalena_evo868",
    "fhkvdataiii": "wmbus_drv_techem_fhkv",
    "fhkvdataiv": "wmbus_drv_techem_fhkv",
    "fiowater": "wmbus_drv_fiotech",
    "gransystems": "wmbus_drv_gransystems",
    "gwfgas": "wmbus_drv_gwf",
    "gwfwater": "wmbus_drv_gwf_water",
    "hagersmoke": "wmbus_drv_hagersmoke",
    "hcae2": "wmbus_drv_engelmann_hcae2",
    "hydrocalm3": "wmbus_drv_bm_hydrocalm3",
    "hydrocalm4": "wmbus_drv_bm_hydrocalm4",
    "hydroclimav2": "wmbus_drv_engelmann_hydroclima",
    "hydrodigit": "wmbus_drv_bmeters_hydrodigit",
    "hydrus": "wmbus_drv_diehl_hydrus",
    "iem3000": "wmbus_drv_iem3000",
    "ime": "wmbus_drv_ime",
    "iometer": "wmbus_drv_iometer",
    "iperl": "wmbus_drv_sensus_iperl",
    "istaheat": "wmbus_drv_ista_hca",
    "itron": "wmbus_drv_itron_water",
    "itronhca": "wmbus_drv_itron_hca",
    "itronheat": "wmbus_drv_itron_heat",
    "iwmtx5": "wmbus_drv_bm_iwmtx5",
    "izar": "wmbus_drv_diehl_izar",
    "izarv2": "wmbus_drv_diehl_izar",
    "janzeregister": "wmbus_drv_janzeregister",
    "joyh100": "wmbus_drv_joyh100",
    "kaden": "wmbus_drv_vipa_kaden",
    "kadenwater": "wmbus_drv_kadenwater",
    "kamheat": "wmbus_drv_kamstrup_multical",
    "kampress": "wmbus_drv_kamstrup_kampress",
    "kamwater": "wmbus_drv_kamstrup_multical21",
    "lansendw": "wmbus_drv_lansendw",
    "lansenpu": "wmbus_drv_lansenpu",
    "lansenrp": "wmbus_drv_lansenrp",
    "lansensm": "wmbus_drv_lansensm",
    "lansenth": "wmbus_drv_lansenth",
    "lse_07_17": "wmbus_drv_lse_water",
    "lse_08": "wmbus_drv_qheat5",
    "maddalena": "wmbus_drv_maddalena_water",
    "metronahca": "wmbus_drv_metrona_hca",
    "microclima": "wmbus_drv_maddalena_microclima",
    "minomess": "wmbus_drv_zenner_minomess",
    "mkradio3": "wmbus_drv_techem_mkradio3",
    "mkradio3a": "wmbus_drv_techem_mkradio3a",
    "mkradio4": "wmbus_drv_techem_mkradio4",
    "mkradio4a": "wmbus_drv_techem_mkradio4",
    "munia": "wmbus_drv_munia",
    "nemo": "wmbus_drv_ime",
    "nzr": "wmbus_drv_emh_ehzp",
    "nzr_dhz_5_63": "wmbus_drv_emh_ehzp",
    "omnipower": "wmbus_drv_kamstrup_omnipower",
    "op041a": "wmbus_drv_apator_op041a",
    "padpulsm2": "wmbus_drv_padpulsm2",
    "picoflux": "wmbus_drv_picoflux",
    "piigth": "wmbus_drv_piigth",
    "piktemp": "wmbus_drv_piktemp",
    "pikvolt": "wmbus_drv_pikvolt",
    "pollucomf": "wmbus_drv_sensus_pollucom",
    "q400": "wmbus_drv_axis",
    "qcaloric": "wmbus_drv_qundis_hca",
    "qheat_55_us": "wmbus_drv_lg_ultraheat",
    "qheatv2": "wmbus_drv_qundis_heat",
    "qheatv2:LSE": "wmbus_drv_qheat5",
    "qsmoke": "wmbus_drv_qundis_smoke",
    "qualcosonic": "wmbus_drv_axis",
    "qwaterv2": "wmbus_drv_qundis_water",
    "relhca": "wmbus_drv_relay",
    "rfmamb": "wmbus_drv_bm_rfmamb",
    "rfmtx1": "wmbus_drv_sontex_rfmtx1",
    "sanxing": "wmbus_drv_sanxing",
    "sensostar": "wmbus_drv_engelmann_sensostar",
    "sharky": "wmbus_drv_diehl_sharky",
    "sharky774": "wmbus_drv_diehl_sharky",
    "sontex868": "wmbus_drv_sontex_868",
    "supercal": "wmbus_drv_sontex_supercal",
    "supercom587": "wmbus_drv_sontex_supercom",
    "telmetricsmart": "wmbus_drv_metrona_hca",
    "topaseskr": "wmbus_drv_aquametro_topas",
    "topaseskr2": "wmbus_drv_topaseskr2",
    "trinnityheat": "wmbus_drv_trinnityheat",
    "tsd2": "wmbus_drv_techem_smoke",
    "uiws": "wmbus_drv_zenner_uiws",
    "ultraheat": "wmbus_drv_lg_ultraheat",
    "ultrimisv2": "wmbus_drv_apator_ultrimis",
    "unismart": "wmbus_drv_unismart",
    "vario411": "wmbus_drv_techem_vario",
    "vario451": "wmbus_drv_techem_vario",
    "vario451mid": "wmbus_drv_techem_vario",
    "waterstarm": "wmbus_drv_waterstarm",
    "watertech": "wmbus_drv_watertech",
    "weh_07": "wmbus_drv_weh",
    "werhlemodwm": "wmbus_drv_werhle",
    "xeeny": "wmbus_drv_xeeny",
    "zenner0b": "wmbus_drv_zenner0b",
}

# Telegrams our registry is known not to route to the wanted driver yet,
# keyed by (upstream driver, "M,V,T") -> reason. test_registry prints them
# without failing, and fails once one of them starts to pass, so the list
# is kept short. Custom decoders get a new version only after their byte
# layout has been checked for it (correctness over coverage).
KNOWN_GAPS = {
    ("fhkvdataiv", "TCH,6A,08"): "fhkv decoder not checked for version 0x6A",
    ("istaheat", "IST,A9,0C"): "ista-hca decoder not checked for medium 0x0C",
    ("hydrodigit", "BMT,17,06"): "hydrodigit decoder not checked for version 0x17",
    ("hydrodigit", "BMT,15,07"): "hydrodigit decoder not checked for version 0x15",
}


def manuf_code(lo, hi):
    v = lo | (hi << 8)
    return "".join(chr(((v >> s) & 0x1F) + 64) for s in (10, 5, 0))


def dll_mvt(b):
    """(M, V, T) of the link header, and the CI-0x72 inner header if any."""
    if len(b) < 11:
        return None, None
    outer = (manuf_code(b[2], b[3]), b[8], b[9])
    i, ci = 10, b[10]
    if ci == 0x8C and len(b) > 13:      # ELL I
        i += 3; ci = b[i]
    elif ci == 0x8D and len(b) > 19:    # ELL II
        i += 9; ci = b[i]
    if ci == 0x90 and len(b) > i + 2:   # AFL: CI, length, fields
        i += 2 + b[i + 1]
        ci = b[i] if len(b) > i else None
    inner = None
    if ci == 0x72 and len(b) >= i + 9:
        inner = (manuf_code(b[i + 5], b[i + 6]), b[i + 7], b[i + 8])
    return outer, inner


def clean_hex(s):
    s = re.sub(r"[|_\s]", "", s)
    return s.upper() if re.fullmatch(r"(?:[0-9A-Fa-f]{2})+", s) else None


def upstream_tests(refs):
    """Yield (upstream_driver, test_name, hex)."""
    for f in sorted(glob.glob(os.path.join(refs, "drivers", "src", "*.xmq"))):
        t = open(f, encoding="utf-8").read()
        for blk in re.findall(r"\btest\s*\{(.*?)\n\s*\}", t, re.S):
            tel = re.search(r"^\s*telegram\s*=\s*\|?([0-9A-Fa-f_|]+)", blk, re.M)
            if not tel:
                continue
            args = re.search(r"^\s*args\s*=\s*'([^']*)'", blk, re.M)
            js = re.search(r"^\s*json\s*=\s*'(.*)'\s*$", blk, re.M)
            drv = None
            if js:
                try:
                    drv = json.loads(js.group(1)).get("driver")
                except ValueError:
                    pass
            parts = args.group(1).split() if args else []
            if not drv and len(parts) > 1:
                drv = parts[1]
            name = parts[0] if parts else "?"
            hx = clean_hex(tel.group(1))
            if drv and hx:
                yield drv, name, hx
    for f in sorted(glob.glob(os.path.join(refs, "src", "driver_*.cc"))):
        lines = open(f, encoding="utf-8").read().splitlines()
        for n, line in enumerate(lines):
            m = re.match(r"//\s*Test:\s*(\S+)\s+(\S+)", line)
            if not m:
                continue
            for nxt in lines[n + 1:n + 4]:
                tm = re.match(r"//\s*telegram=\|?([0-9A-Fa-f_|]+)", nxt)
                if tm:
                    hx = clean_hex(tm.group(1))
                    if hx:
                        yield m.group(2), m.group(1), hx
                    break


def upstream_mvts(refs):
    out = {}
    for f in sorted(glob.glob(os.path.join(refs, "drivers", "src", "*.xmq"))):
        t = open(f, encoding="utf-8").read()
        nm = re.search(r"^\s*name\s*=\s*(\S+)", t, re.M)
        rows = []
        for r in re.findall(r"^\s*mvt\s*=\s*(\S+)", t, re.M):
            m, v, ty = r.split(",")
            rows.append((m.upper(), None if v == "*" else int(v, 16),
                         None if ty == "*" else int(ty, 16)))
        if nm:
            out[nm.group(1)] = rows
    return out


def our_drivers(info=None):
    """symbol -> list of (M, V or None, T or None); registry order list.

    If `info` is a dict, it is filled with symbol -> (source file,
    True when the driver has its own decode/decode_ex)."""
    drivers = {}
    for f in glob.glob(os.path.join(ROOT, "src", "drivers", "europe", "**", "*.c"), recursive=True):
        t = open(f, encoding="utf-8").read()
        arrs = {}
        for name, body in re.findall(r"static const WmbusMVT (\w+)\[\]\s*=\s*\{(.*?)\n\};", t, re.S):
            arrs[name] = [(m, None if int(v, 16) == 0xFF else int(v, 16),
                           None if int(ty, 16) == 0xFF else int(ty, 16))
                          for m, v, ty in re.findall(
                              r'\{\s*"(\w{3})"\s*,\s*(0x[0-9A-Fa-f]+)\s*,\s*(0x[0-9A-Fa-f]+)\s*\}', body)]
        for sym, body in re.findall(r"const WmbusDriver (wmbus_drv_\w+)\s*=\s*\{(.*?)\};", t, re.S):
            mm = re.search(r"\.mvt\s*=\s*(\w+)", body)
            drivers[sym] = arrs.get(mm.group(1), []) if mm else []
            if info is not None:
                dec = re.findall(r"\.decode(?:_ex)?\s*=\s*(\w+)", body)
                info[sym] = (os.path.relpath(f, ROOT), any(d != "NULL" for d in dec))
    reg = open(os.path.join(ROOT, "src", "drivers", "engine", "registry.c"), encoding="utf-8").read()
    body = reg.split("wmbus_engine_registry[] = {", 1)[1].split("};", 1)[0]
    order = re.findall(r"&(wmbus_drv_\w+)", body)
    return drivers, order


def find(drivers, order, m, v, t):
    for sym in order:
        for (rm, rv, rt) in drivers.get(sym, []):
            if rm == m and (rv is None or rv == v) and (rt is None or rt == t):
                return sym
    return "unknown-oms"


def target(drv, manuf):
    return UPSTREAM_TO_OURS.get(drv + ":" + manuf) or UPSTREAM_TO_OURS.get(drv)


def fmt(mvt):
    m, v, t = mvt
    return "%s,%s,%s" % (m, "*" if v is None else "%02X" % v, "*" if t is None else "%02X" % t)


def audit(refs):
    drivers, order = our_drivers()
    ups = upstream_mvts(refs)
    for sym in sorted(set(UPSTREAM_TO_OURS.values())):
        if sym not in drivers:
            print("MAP     %s is not a driver symbol" % sym)
    print("# Upstream rows of mapped drivers that our registry routes elsewhere")
    for drv in sorted(ups):
        for (m, v, t) in ups[drv]:
            want = target(drv, m)
            if not want or v is None or t is None:
                continue
            got = find(drivers, order, m, v, t)
            if got != want:
                print("ROUTE   %-12s %s -> %s (want %s)" % (drv, fmt((m, v, t)), got, want))
    print("# Our rows whose V/T swap is an upstream row (transposed?)")
    allrows = {(m, v, t) for rows in ups.values() for (m, v, t) in rows}
    for sym in order:
        for (m, v, t) in drivers.get(sym, []):
            if v is None or t is None or (m, v, t) in allrows:
                continue
            if (m, t, v) in allrows:
                print("SWAP?   %-32s %s (upstream has %s)" % (sym, fmt((m, v, t)), fmt((m, t, v))))


def missing_rows(refs, drivers, order):
    """Audit ROUTE rows: (upstream driver, (M, V, T), our symbol, current symbol)."""
    out = []
    for drv, rows in sorted(upstream_mvts(refs).items()):
        for (m, v, t) in rows:
            want = target(drv, m)
            if not want or v is None or t is None:
                continue
            got = find(drivers, order, m, v, t)
            if got != want:
                out.append((drv, (m, v, t), want, got))
    return out


def mvt_rows(refs):
    info = {}
    drivers, order = our_drivers(info)
    paste, check, reorder = {}, [], []
    for drv, mvt, want, got in missing_rows(refs, drivers, order):
        if mvt in drivers.get(want, []):
            reorder.append("ORDER   %s %s is in %s, but %s comes first in the registry"
                           % (drv, fmt(mvt), want, got))
        elif info[want][1]:
            check.append("CHECK   %s %s -> %s (%s)" % (drv, fmt(mvt), want, info[want][0]))
        else:
            paste.setdefault((info[want][0], want), []).append((drv, mvt))
    for (path, sym), rows in sorted(paste.items()):
        print("/* %s: %s */" % (path, sym))
        for drv, (m, v, t) in rows:
            print('    {"%s", 0x%02X, 0x%02X},  /* %s */' % (m, v, t, drv))
        print()
    if reorder:
        print("# Registry order")
        print("\n".join(reorder))
    if check:
        print("# CHECK LAYOUT: own decoder, check the byte layout for this version first")
        print("\n".join(check))


def unmapped(refs):
    drivers, order = our_drivers()
    ups = upstream_mvts(refs)
    tests = {}
    for drv, _name, _hx in upstream_tests(refs):
        tests[drv] = tests.get(drv, 0) + 1
    print("# Upstream drivers with no counterpart (not in UPSTREAM_TO_OURS)")
    for drv in sorted(ups):
        if drv in UPSTREAM_TO_OURS:
            continue
        rows = ["%s -> %s" % (fmt((m, v, t)), find(drivers, order, m, v, t)
                              if v is not None and t is not None else "?")
                for (m, v, t) in ups[drv]]
        if not rows:
            continue
        print("%-16s tests=%d  %s" % (drv, tests.get(drv, 0), "; ".join(rows)))


def generate(refs):
    drivers, order = our_drivers()
    seen, per_drv, vectors, skipped = set(), {}, [], []
    for drv, name, hx in upstream_tests(refs):
        b = bytes.fromhex(hx)
        if len(b) > 3 and b[0] == 0x68 and b[3] == 0x68:
            continue  # wired M-Bus long frame: never on the radio
        outer, inner = dll_mvt(b)
        if not outer:
            continue
        want = target(drv, outer[0])
        if not want:
            continue
        if want not in drivers:
            sys.exit("UPSTREAM_TO_OURS: %s is not a driver symbol" % want)
        if inner and inner != outer:
            skipped.append("%s/%s: DLL %s, CI-72 header %s" % (drv, name, fmt(outer), fmt(inner)))
            continue
        key = (drv, outer)
        if key in seen or per_drv.get(drv, 0) >= MAX_PER_DRIVER:
            continue
        seen.add(key)
        per_drv[drv] = per_drv.get(drv, 0) + 1
        vectors.append((drv, name, hx, want, outer))

    try:
        rev = subprocess.run(["git", "-C", refs, "rev-parse", "HEAD"],
                             capture_output=True, text=True, check=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        rev = "unknown"

    syms = sorted({v[3] for v in vectors})
    out = []
    out.append("/* Generated by scripts/gen_registry_vectors.py — do not edit by hand.")
    out.append(" * Public wmbusmeters test telegrams, upstream commit %s." % rev)
    out.append(" * Each row: upstream driver/test name, telegram (no DLL CRCs),")
    out.append(" * the driver our registry must route it to. */")
    out.append("")
    out.append("#pragma once")
    out.append('#include "../src/drivers/engine/driver.h"')
    out.append("")
    for s in syms:
        out.append("extern const WmbusDriver %s;" % s)
    out.append("")
    out.append("typedef struct {")
    out.append("    const char*        name;")
    out.append("    const char*        hex;")
    out.append("    const WmbusDriver* want;")
    out.append("    const char*        gap;  /* known gap: reason, or NULL */")
    out.append("} RegistryVector;")
    out.append("")
    out.append("static const RegistryVector k_registry_vectors[] = {")
    for drv, name, hx, want, mvt in vectors:
        out.append('    /* %s */' % fmt(mvt))
        out.append('    {"%s/%s",' % (drv, name))
        for i in range(0, len(hx), 64):
            out.append('     "%s"' % hx[i:i + 64])
        gap = KNOWN_GAPS.get((drv, fmt(mvt)))
        out.append("     , &%s, %s}," % (want, '"%s"' % gap if gap else "NULL"))
    out.append("};")
    out.append("")
    with open(OUT, "w", encoding="utf-8") as f:
        f.write("\n".join(out))
    print("wrote %s: %d telegrams, %d drivers" % (os.path.relpath(OUT, ROOT), len(vectors), len(syms)))
    for s in skipped:
        print("skipped (CI 0x72 header differs from DLL, matched on DLL only): " + s)


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if len(args) != 1:
        sys.exit(__doc__)
    refs = os.path.abspath(args[0])
    if "--audit" in sys.argv:
        audit(refs)
    elif "--mvt" in sys.argv:
        mvt_rows(refs)
    elif "--unmapped" in sys.argv:
        unmapped(refs)
    else:
        generate(refs)


if __name__ == "__main__":
    main()
