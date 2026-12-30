"""What the Flipper's screen shows, for scripts/flipper.

A frame is 1024 bytes, 128x64, as the firmware streams it. Text is found by
drawing it with the firmware's own fonts, taken from firmware.elf in the SDK
(.ufbt/current/), and comparing pixels, so no reference pictures are kept and
a changed layout still matches.
"""

import copy
import os
import re
import struct
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FIRMWARE = os.path.join(ROOT, ".ufbt", "current", "firmware.elf")
FONTS = {"primary": "u8g2_font_helvB08_tr", "secondary": "u8g2_font_haxrcorp4089_tr"}
W, H = 128, 64
ALL = (1 << W) - 1
# The left 7 columns of a detail page's title bar (draw_title in
# src/ui/detail_canvas.c) under the pin mark: a 3x3 head on a 1-px stem.
PIN_MARK = (0x7F,) * 2 + (0b1100011,) * 3 + (0b1110111,) * 3 + (0x7F,) * 3


# ---------- fonts ----------

def elf_symbols(path, names):
    """{name: bytes} of the named data symbols of a 32-bit little-endian ELF."""
    out = {}
    with open(path, "rb") as f:
        def at(off, n):
            f.seek(off)
            return f.read(n)
        head = at(0, 52)
        shoff, = struct.unpack_from("<I", head, 32)
        shentsize, shnum = struct.unpack_from("<HH", head, 46)
        table = at(shoff, shentsize * shnum)
        sections = [struct.unpack_from("<10I", table, i * shentsize) for i in range(shnum)]
        _, _, _, _, off, size, link, _, _, _ = next(s for s in sections if s[1] == 2)
        symtab = at(off, size)
        strtab = at(sections[link][4], sections[link][5])
        for name in names:
            pos = strtab.find(b"\0" + name.encode() + b"\0") + 1
            for st_name, value, length, _, _, shndx in struct.iter_unpack("<IIIBBH", symtab):
                if pos and st_name == pos:
                    out[name] = at(sections[shndx][4] + value - sections[shndx][3], length)
    return out


class Font:
    """Glyphs of a u8g2 font: {char: (advance, [(x, y), ...])}, y from the baseline, down."""

    def __init__(self, data):
        self.glyphs = {}
        rle0, rle1, bw, bh, bx, by, bd = data[2:9]
        pos = 23
        while data[pos + 1]:
            bits, i = int.from_bytes(data[pos + 2:pos + data[pos + 1]], "little"), 0

            def take(n):
                nonlocal i
                i += n
                return bits >> (i - n) & ((1 << n) - 1)

            def signed(n):
                return take(n) - (1 << (n - 1))

            w, h = take(bw), take(bh)
            x0, y0, advance = signed(bx), signed(by), signed(bd)
            dots, n = [], 0
            while w and n < w * h:
                zeros, ones = take(rle0), take(rle1)
                while True:
                    n += zeros
                    dots += [(x0 + k % w, k // w - h - y0) for k in range(n, n + ones)]
                    n += ones
                    if not take(1):
                        break
            self.glyphs[chr(data[pos])] = (advance, dots)
            pos += data[pos + 1]

    def draw(self, text):
        """(rows, width): the text as one int per row, leftmost pixel highest, and
        the width. One empty column stands on the left and two on the right, so
        "Data" is not found in "Database", but "Scan" is found in "Scan LED"."""
        dots, x = [], 1
        for ch in text:
            advance, glyph = self.glyphs[ch]
            dots += [(x + gx, gy) for gx, gy in glyph]
            x += advance
        width = max(gx for gx, _ in dots) + 3
        top, bottom = min(gy for _, gy in dots), max(gy for _, gy in dots)
        rows = [0] * (bottom - top + 1)
        for gx, gy in dots:
            rows[gy - top] |= 1 << (width - 1 - gx)
        return rows, width


_fonts = {}


def font(name):
    if not _fonts:
        if not os.path.exists(FIRMWARE):
            raise RuntimeError(f"{FIRMWARE} is missing; run scripts/ufbt first")
        for key, data in elf_symbols(FIRMWARE, FONTS.values()).items():
            _fonts[next(k for k, v in FONTS.items() if v == key)] = Font(data)
    return _fonts[name]


# ---------- frames ----------

class Frame:
    def __init__(self, data):
        if not data or len(data) != W * H // 8:
            raise ValueError("not a 128x64 frame")
        self.data = bytes(data)
        self.rows = [int("".join("1" if data[y // 8 * W + x] >> y % 8 & 1 else "0"
                                 for x in range(W)), 2) for y in range(H)]

    def __eq__(self, other):
        return isinstance(other, Frame) and self.data == other.data

    def find(self, text, name="secondary", inverted=None):
        """(x, y) of the text, or None. inverted: True for white on black (a
        selected row or a button), False for black on white, None for both."""
        want, width = font(name).draw(text)
        mask = (1 << width) - 1
        for white in (False, True) if inverted is None else (inverted,):
            # Two empty columns more on each side, for text at the edge.
            screen = [((r ^ ALL if white else r) << 2) for r in self.rows]
            for y in range(H - len(want) + 1):
                for shift in range(W + 4 - width + 1):
                    if all(screen[y + i] >> shift & mask == row for i, row in enumerate(want)):
                        return W + 2 - width - shift + 1, y
        return None

    def has_cursor(self):
        """Whether a list row is selected: a black bar across the screen."""
        return sum(bin(r).count("1") > 90 for r in self.rows) >= 8

    def title(self):
        """The text where a detail page's title bar has the meter's ID, or "".
        The pin mark, which would read as a letter, moves it to the right."""
        x, frame = 2, self
        if tuple(row >> (W - 7) for row in self.rows[:len(PIN_MARK)]) == PIN_MARK:
            x, frame = 7, copy.copy(self)
            frame.rows = [row | 0x7F << (W - 7) if y < len(PIN_MARK) else row
                          for y, row in enumerate(self.rows)]
        return next((text for start, base, text in frame._read("secondary", True)
                     if (start, base) == (x, 9)), "")

    def selected(self, *texts):
        """The first of the texts that stands white on black, or None."""
        return next((t for t in texts if self.find(t, inverted=True)), None)

    def lines(self, inverted=None):
        """The text on the screen, top to bottom, as far as it can be read. For
        people: l and I may be mixed up, so checks use find() where they can."""
        found = []
        for name in FONTS:
            for white in (True, False) if inverted is None else (inverted,):
                found += self._read(name, white)
        found.sort(key=lambda f: (f[1], f[0]))
        return [f[2] for f in found]

    def _read(self, name, white):
        f = font(name)
        up, down = 7 if name == "secondary" else 8, 1
        shapes = {}
        for ch, (advance, dots) in f.glyphs.items():
            if dots and ch not in "`|":  # lines and dots of the layout look like these
                width = max(advance, 1 + max(gx for gx, _ in dots))
                cell = [0] * (up + down)
                for gx, gy in dots:
                    if gx >= 0 and -up <= gy < down:
                        cell[gy + up] |= 1 << (width - 1 - gx)
                shapes.setdefault((width, tuple(cell)), (ch, advance))
                if width > 2 and not any(row & 1 for row in cell):
                    # f and t reach back into the last column of the letter before.
                    shapes.setdefault((width - 1, tuple(row >> 1 for row in cell)), (ch, advance))
        widths = sorted({w for w, _ in shapes}, reverse=True)
        screen = [(r ^ ALL if white else r) << 8 for r in self.rows]
        out = []
        for base in range(up, H - down + 1):
            band = screen[base - up:base + down]
            x = 0
            while x < W:
                start, text, gap = x, "", 0
                while x < W:
                    for w in widths:
                        if x + w > W + 8:
                            continue
                        cell = tuple(r >> (W + 8 - x - w) & ((1 << w) - 1) for r in band)
                        if (w, cell) in shapes:
                            ch, advance = shapes[w, cell]
                            if ch == "_" and (gap or text[-1:] in ("", "_")):
                                continue  # a line, not an underscore in a word
                            text += (" " if gap > 1 and text else "") + ch
                            x, gap = x + advance, 0
                            break
                    else:
                        if not text or gap > 5 or any(r >> (W + 7 - x) & 1 for r in band):
                            break
                        x, gap = x + 1, gap + 1
                text = text.rstrip("_")
                if re.search(r"[A-Za-z0-9]{2}|\d", text) and re.search(r"[^Il1ij ]", text):
                    # l and I look the same in the small font.
                    out.append((start, base, re.sub(r"(?<=[A-Za-z])I+(?![A-Z0-9])",
                                                    lambda m: "l" * len(m[0]), text)))
                else:
                    x = start + 1
        return out

    def png(self, path, scale=4):
        save_png([self], path, scale)


def save_png(frames, path, scale=4):
    """The frames under each other, a grey line between them."""
    rows = []
    for n, frame in enumerate(frames):
        if n:
            rows += [b"\0" + b"\x80" * (W * scale)] * scale
        for row in frame.rows:
            line = b"".join((b"\0" if row >> (W - 1 - x) & 1 else b"\xff") * scale for x in range(W))
            rows += [b"\0" + line] * scale

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))

    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n"
                + chunk(b"IHDR", struct.pack(">IIBBBBB", W * scale, len(rows), 8, 0, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(b"".join(rows))) + chunk(b"IEND", b""))


# ---------- named screens ----------

MENU = ("Scan", "Keys", "Export CSV", "Clear meters", "About")
CONFIG = ("Mode", "Filter", "Type", "Sort by", "History", "Log to SD", "Module", "Sound",
          "Vibration", "Scan LED", "Reset to default")
# Popups of the app: their title, in bold.
POPUPS = ("Exported", "Not enough memory", "No meters", "Cleared", "SD card error",
          "Key saved", "Not saved")
FIRMWARE_MENU = ("Apps", "Sub-GHz", "125 kHz RFID", "NFC", "Infrared", "GPIO", "iButton",
                 "Bad KB", "Bad USB", "U2F", "Settings")
CRASH = "Flipper crashed"


def app_screen(frame):
    """The name of the wM-Buster screen in the frame, or None:

      menu:scan menu:keys menu:export menu:clear menu:about   the selected row
      scan  config  keys  about  key-entry
      detail:info detail:data detail:encr detail:hist detail:rssi detail:finder
      clear-dialog   popup:exported popup:not-enough-memory ... (POPUPS)

    Call it only while wM-Buster runs: other apps have menus too."""
    row = frame.selected(*MENU)
    if row and frame.find("Keys") and frame.find("Export CSV"):
        return "menu:" + row.split()[0].lower()
    if frame.find("Clear meters?", "primary"):
        return "clear-dialog"
    for title in POPUPS:
        if frame.find(title, "primary"):
            return "popup:" + title.lower().replace(" ", "-")
    if frame.find("EU wM-Bus listener"):
        return "about"
    if frame.selected("Config"):
        return "scan"
    if frame.selected(*CONFIG):
        return "config"
    # The detail pages are told apart by their footer, as detail_canvas.c draws it.
    left = frame.selected("Scan", "Info", "Encr", "Hist", "Data")
    right = frame.selected("RSSI", "Encr", "Hist")
    if left == "Scan" and frame.selected("Data"):
        return "detail:info"
    if left == "Info" and right:
        return "detail:data"
    if left in ("Encr", "Data") and right == "RSSI" and frame.selected("30 days"):
        return "detail:hist"
    if frame.selected("Data") and right in ("RSSI", "Hist"):
        return "detail:encr"
    if frame.selected("Find") or (left in ("Encr", "Hist", "Data") and not right):
        return "detail:rssi"
    meter = r"[A-Z?][A-Z?l]{2} [0-9A-FIl]{8}"  # a make's last I reads as l
    # The title bar of a detail page, but no footer.
    if re.match(meter, frame.title()):
        return "detail:finder"
    text = frame.lines(inverted=False)
    if any(re.match("Key " + meter, t) for t in text):
        return "key-entry"
    if frame.find("No keys loaded.") or any(
            re.match(meter + "$", t) or re.match(r"[0-9A-FIl]{8}\.\.[0-9A-FIl]{4}$", t)
            for t in text):
        return "keys"
    return None


def is_firmware_menu(frame):
    return any(frame.find(t, "primary") for t in FIRMWARE_MENU)


def is_desktop(frame):
    """The desktop: the frame of the battery in the top right corner, and none
    of the menus. The animation shows through the frame's outer corners."""
    top = (1 << 26) - 1
    return (frame.rows[0] >> 2 & top == top
            and all(r & 3 == 3 for r in frame.rows[1:10])
            and not is_firmware_menu(frame) and not frame.find(CRASH)
            and not frame.find(CRASH, "primary"))
