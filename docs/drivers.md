# Drivers

`src/drivers/` is the meter-decoding layer of wM-Buster. It is small and
data-driven: a new meter is one C file, one line in the driver list and one in
the manifest. To add a
driver, follow [CONTRIBUTING.md](../CONTRIBUTING.md).

## Layout

```
src/drivers/
├── engine/
│   ├── driver.h        public WmbusDriver descriptor + dispatch API
│   ├── driver.c        registry walker, OMS-walker fallback
│   ├── registry.c      all drivers in one registry, for the host tests
│   └── oms_split.c     helper for "OMS prefix + manufacturer trailer" frames
├── packs/
│   ├── registry_list.h the list of every supported driver and its pack
│   ├── route.c         which pack a manufacturer is in
│   └── pack_*.c        one pack each, built as a .fal
└── europe/
    ├── techem/         FHKV HCA, MK-Radio water, Compact V / Vario heat, smoke
    ├── qundis/         Qundis Q-Caloric / ista / Brunata HCA, Q-Water/Heat
    ├── diehl/          Hydrus, Sharky, Aerius, IZAR
    ├── kamstrup/       MULTICAL, MULTICAL 21 / flowIQ, OmniPower, Kampress
    ├── sensus/         iPERL, PolluCom F, Spanner-Pollux
    ├── itron/          BM+M, Cyble, heat, gas, eHCA
    ├── addgrup/        ADD Grup water (ADX)
    ├── apator/         amiplus, 162/172, 08, ELF, OP-041A, Ultrimis, Aquastream, NA-1, HCA, E-ITN 40
    ├── engelmann/      Sensostar, Waterstar, HCA-E2, Hydroclima (BMeters-branded, BMP), DWZ Waterstar M
    ├── zenner/         Minomess, IUWS, C5-ISF, CalToSe HCA, B.One
    ├── bmeters/        HYDRODIGIT, IWM-TX5, Hydrocal, Hydroclima (incl. versions 0x33 and 0x34), RFM-AMB
    ├── elster/         gas / water / heat
    ├── sontex/         868 HCA, Supercal, Supercom 587, warm water 0x48, RFM-TX1
    ├── aquametro/      Topas ESKR, CALEC heat, Integra Topas ESKR 2
    ├── maddalena/      water, Microclima, EVO868
    ├── landis_gyr/     Ultraheat, L+S water, Q-Heat 5
    ├── electricity/    ABB, EBZ, EMH, EasyMeter, Gavazzi, Schneider, IME, Develco,
    │                   Sanxing, IOmeter / XEEny readers, …
    ├── sensors/        Lansen, Weptech Munia, ELV/eQ-3, Elvaco CMa10w/12w,
    │                   pikkerton, EI and Hager smoke
    └── misc/           long-tail vendors (GWF water, BFW 240-Radio, Kaden water,
                        Kayon modules, Orno water, Pipersberg gas, Relay PadPuls M2,
                        Metrona HCA, …)
```

The engine has no geographic assumptions; drivers for other regions would go
in sibling folders such as `src/drivers/north_america/`.

## Driver packs

The drivers are not part of the app. They are compiled into seven plugins
(`wmbuster_techem.fal`, `wmbuster_misc.fal`, …) that travel inside the `.fap`
and are unpacked to `/ext/apps_assets/wmbuster/plugins/` by the firmware. The app
loads one when a meter's page opens and frees it on the way back to Scan
(`src/app/driver_packs.c`); the CSV export loads them one after another. Why: all
drivers together take about 45 KB, and with 32 meters and qFlipper connected the
app had 1.5 KB left.

- While it receives, the app only opens telegrams: it removes the ELL, decrypts,
  expands compact frames and counts (`wmbus_telegram_open`). It keeps the last
  telegram of each kind (clear, encrypted) with the meter, as received. The page
  and the export decode that one (`meter_decode`).
- A pack has all drivers of the manufacturers it is asked about, so it finds the
  same driver as the whole list would; `tests/test_packs.c` checks that for every
  row. A driver for makes of two packs is in both (`DRV2`).
- Each pack has its own copy of the engine and the OMS walker, so it needs
  nothing from the app. A loaded pack takes 14 to 18 KB; loading the largest one
  takes 22 KB for a moment (`PACK_HEAP`). `scripts/ram static` prints the sizes.
- `misc` is the pack for every manufacturer that `route.c` does not name.
- What crosses the border is `WmbusDriverApi` in `engine/driver.h`. Raise
  `WMBUS_DRIVER_API_VERSION` when it changes.

## Engine API

`engine/driver.h` exposes these calls:

- `wmbus_engine_find(M, V, T)` — returns the first driver whose MVT list
  matches the link-header triple, or a sentinel "unknown OMS" driver.
- `wmbus_engine_decode_ctx(ctx, out, cap)` — calls the driver's
  `decode_ex()` or `decode()` if it has one, otherwise prints the driver's
  `title` followed by the standard OMS DIF/VIF walk. `wmbus_engine_ctx_init`
  builds the context from a parsed link frame and the data after a CI byte;
  it splits the TPL header off into `tpl`, so `apdu` starts at the records.
  `wmbus_engine_decode(M, V, T, apdu, len, out, cap)` is the same without a
  frame (no CI, no header split).
- `wmbus_engine_notes(M, V, T, records, len, out, cap)` — the rows a driver's
  optional `notes` callback adds after the walker's. `decode_ctx` calls it
  itself; `app/telegram.c` calls it for decrypted telegrams.
- `wmbus_engine_model_name(M, V, T)` — the name shown in the
  detail header. It reads the same table as the dispatcher, so the name and
  the decoder always agree.

`packs/registry_list.h` is the only list of drivers.
The first matching MVT row wins, so specific drivers must come before
brand-wide fallbacks.

`tests/test_registry.c` links the real registry and every driver and routes
the public wmbusmeters test telegrams through `wmbus_link_parse` and
`wmbus_engine_find`; each must reach the driver that ports its upstream
driver. The telegrams live in `tests/registry_vectors.h`, generated by
`scripts/gen_registry_vectors.py` from a wmbusmeters clone. The script's
`UPSTREAM_TO_OURS` maps upstream drivers to ours, and `KNOWN_GAPS` lists the
telegrams not routed yet, with the reason. `--audit` compares every upstream
`mvt =` row with the registry and prints rows routed elsewhere and rows that
look transposed. `--mvt` prints those missing rows as C to paste into the
driver they belong to, flags rows that an earlier registry entry claims
(`ORDER`) and lists rows for drivers with their own decoder apart
(`CHECK LAYOUT`): those need the byte layout checked first. `--unmapped`
lists the upstream drivers we don't port yet. Frames whose CI 0x72 header
names another (M,V,T) than the link header are left out of the vectors: that
test matches on the link header only.

## Meters behind a radio module (CI 0x72)

A long TPL header can name another meter than the link header does, when a
radio module or adapter sends for it. `src/app/telegram.c` handles it:

- The link header stays the meter's identity: rows, pins, `meters.csv` and
  keys are stored under its manufacturer and ID, and changing that would
  orphan what is saved. wmbusmeters goes by the inner address.
- A `Meter` row gives the inner manufacturer and ID when they differ.
- The driver is the one of the link header's (M,V,T); if there is none, the
  one of the inner (M,V,T), which then also fills `WmbusDecodeCtx`. So a
  driver needs no row for the radio modules that may carry it. The choice is
  made once per telegram, locked ones included (`WmbusTelegram.drv`), and the
  `Status` rows and the model on the Info page go by it too; `V=` `T=` there
  stay the sender's. The two may be in different packs: the page loads the
  sender's first, then the other one (`MeterDecodeInnerPack`).
- A key is looked up under the link header first, then under the inner one.
- The type shown for a radio module (0x37) is that of the inner meter. It is not
  in `meters.csv`: on loading it is read from the saved telegram
  (`wmbus_telegram_restore_inner`).
- **Scan → Config → Type** groups meters by that type (`src/app/meter_type.c`), with
  no driver in memory. A driver row with type 0x37 for a meter that does not name
  itself needs a line in `converter_type` there, else the meter counts as Other; for
  water whose litres the history can use, in `water_history_is_water` instead.

## Walker rows

The generic walker (`protocol/wmbus_app_layer.c`) writes `Label  Value` rows.
Current readings come first, then current values per tariff, sub-unit or
phase, then dates and backward flow, texts and housekeeping (on time,
fabrication number, …), and last the stored, maximum and minimum values. The
CSV export takes the first row that is not a flag or a version string
(`wmbus_text_summary`). The walker writes at most 27 rows (`WMBUS_APP_ROWS`), what
the Data page holds beside the status, and leaves out the rest. When the driver
adds rows of its own after them (`oms_split_emit`, `notes`, Qundis walk-by), it
writes 12 (`WMBUS_APP_ROWS_BEFORE_OWN`), so that those stay on the page.

The screen words two things shorter than the walker (`ui/row_layout.c`): the
label `DateTime` is `Time`, with its marks (`Time#1`), and a date with a time has
no seconds. The CSV export keeps the walker's text.

A number that is exactly 0 is mostly a filler and gets no row, except a power,
voltage, current, frequency, phase angle or RF level, and the current total
(`Energy`, `Volume`, `Mass`, `HCA`): a new or reset meter reads 0, and a stored
value must not stand first instead. The zero total is left out when the same
quantity has another current value, and when all rows are taken and the meter
has another current total. When it is the only current total it always gets a
row, and the last row goes. Stored, tariff, sub-unit and backward-flow zeros
stay hidden.

A binary integer of 2 bytes or more that holds the most negative number
(`00 00 00 80`) means "no value" (EN 13757-3 Annex A, type B) and gets no row;
wmbusmeters knows it only in compact profiles and prints the number elsewhere. All
ones is -1, a possible reading, and a single byte 0x80 may be an unsigned 128:
both are shown, as in wmbusmeters.

A record that is not the current value carries marks after its name, in this
order:

| Mark | Meaning |
|---|---|
| `Max`, `Min` | maximum, minimum |
| `Err` | value during an error state |
| `Rev` | backward flow (energy fed back, reverse volume) |
| `L1`..`L3` | electricity phase |
| `*` | a qualifier the walker does not name (limit, future value, manufacturer specific) |
| `#n` | storage number: a stored (historical, due date) value |
| `Tn` | tariff |
| `Un` | sub-unit |

`Volume#1`, `EnergyT2`, `FlowTMax#3`. A name too long for the 11-character
label is shortened (`FlowT`, `dT`, `Flow`, `En`, `Vol`, `AngUI`); a row whose marks
still do not fit is left out. A current value the meter flags with a record
error shows as `error`; flagged stored values are left out.

## Manufacturer notes

### Techem

Techem compact frames are **not** OMS-conformant: the body uses fixed offsets
and a Techem-private date packing. The shared decoders live in
`techem/_compact.{h,c}`; each driver file wires an `(M,V,T)` list to one of
them.

| Driver             | wmbusmeters reference |
|--------------------|-----------------------|
| `fhkv_hca.c`       | `drivers/src/fhkvdataiii.xmq` (compact); `drivers/src/fhkvdataiv.xmq` (OMS, generic walker) |
| `mkradio_water.c`  | `drivers/src/mkradio3.xmq`, `drivers/src/mkradio4.xmq` (compact); `drivers/src/mkradio4a.xmq` (OMS, generic walker) |
| `mkradio3a.c`      | `drivers/src/mkradio3a.xmq` |
| `fmradio4.c`       | `drivers/src/fmradio4.xmq` |
| `compact5_heat.c`  | `drivers/src/compact5.xmq` |
| `vario_heat.c`     | `drivers/src/vario451.xmq`, `drivers/src/vario451mid.xmq` |
| `tsd2.c`           | `drivers/src/tsd2.xmq` (status byte and previous date) |
| `smoke.c`          | other Techem smoke codes; private protocol, status bytes only |

Techem's private medium codes: 0x62 is warm water and 0x72 cold water (the
upstream `media` of mkradio3/4, mkradio3a and fmradio4); 0x43 and 0xC3 are heat
(compact5, vario451); 0x80 is a heat cost allocator (fhkvdataiii). `tests/test_techem.c` routes
the upstream reference telegrams through `wmbus_link_parse` and the registry,
so a transposed `(M,V,T)` row fails there.

FM radio 4 (`TCH,52,62/72`) shows total = target value + value since the
target date, as mkradio3/4 and FHEM's TechemWZ do; upstream shows the second
alone and calls it an open question (its display readings are from meters with
target 0, where both agree). On real meters the target is mostly greater than
the current value, which a running total could not be. Not checked against the
display of a meter with a target above 0. The same meters also send an encrypted OMS
telegram as `TCH,52,37`.

A Techem frame with a proprietary CI (0xA0..0xA2) that no driver claims is
shown as a labelled hex dump, never through the OMS walker: the engine
(`wmbus_engine_decode_ctx`) does this for every manufacturer.

The Info page of every meter's detail screen shows `V=xx T=yy CI=zz`
(version, medium and CI byte in hex): for a meter no driver claims, that
triple is what a new driver's MVT row needs.

Vario heat (`vario_heat.c`) decodes only CI=A2 frames. The energy unit of a
vario 4 meter (kWh or GJ) is chosen when it is installed, and the payload
layout is the same for both. `TCH,27,43` counts in kWh and goes to
`compact5_heat.c` (wmbusmeters issue #1203, checked by the reporter);
`TCH,27,C3` is GJ × 1000 (vario451). `TCH,17,43` is not in wmbusmeters; it is
mapped to Vario by its layout alone, so its unit is not confirmed. `TCH,17,04` (vario451mid) sends ELL + AFL + mode 7 frames: with the
meter's key they are decrypted and read by the walker.

Known limitations:

- The Vario heat decoder converts the raw GJ × 1000 value to kWh with
  integer math (raw × 5 / 18) and truncates to whole kWh.
- The meaning of the smoke-alarm status bits is not public. The status byte
  is shown as is; a non-zero value means an event.

### Qundis / ista / Brunata

`qundis/hca_compact.c` registers one walker driver per brand (Qundis
Q-Caloric, ista doprimo HCA, ista heat meter, Brunata Futura+), so the meter
list shows the right name. Q-Caloric sends plain OMS records (wmbusmeters
`qcaloric.xmq`); its walk-by telegrams are read as described below. ista
`IST,a9,04/0c` is a heat meter (`istaheat.xmq`), `IST,31/33,07` a radio net 3
water meter in OMS mode (`istawater.xmq`: C1, mode 7, `Volume#2` is the end of
last month). `IST,29,07` is one too (issue #992), without a row upstream. Meters
that send ista's own protocol instead are not read. wmbusmeters has no ista or
Brunata HCA driver to check a layout against.

`qundis/qundis_water_heat.c` covers Q-Water v2, Q-Heat v2 and Q-Smoke, which
are OMS-conformant and use the generic walker. Q-Water and Q-Smoke also go out
with the LSE manufacturer code; Q-Heat v2 with LSE is routed to `qheat5`
(`landis_gyr/landis_gyr.c`).

Q-Water, Q-Heat and Q-Caloric also send walk-by telegrams with their readings
in one manufacturer block (`0DFF5F`). `qundis/qundis_walkby.c` turns it into
the rows of a standard telegram and adds the monthly values as `YYYY-MM` rows,
newest first; all 12 fit on the page. Many meters show fewer: the block always
has 12 places, and a new meter sends `8000` (no data) in those from before it
began to count, which are left out. Water months are in 10 l steps, and an
allocator's first month after its set date is sent minus the value at that date
(wmbusmeters PR #2212). Heat months are in the unit of the readings, shown in
kWh or kJ (100 Wh: issue #1434). Shown only for the layout, VIF and length seen
in public telegrams; the history is also dropped when it does not add up to the
two dated readings.
Header byte 3 may be `10` instead of `00` in heat blocks (issues #1033, #2222;
meaning unknown), water needs `00`. Not read: heat in MJ, and the header's other
bytes. The error flags (`ErrFlags`) stay raw: wmbusmeters names their bits, but
calls the heat meter's table uncertain, and the public telegrams with one set
do not say what was wrong.

Newer meters encrypt the block (header byte 4 = `35`) although the telegram has
no TPL header: bytes 5-52 are AES-128-CBC with the meter key and a mode 5 IV
whose access number is header byte 2. `app/telegram.c` opens it before the
driver runs and reports it as mode 5. Behind a radio converter (type 37) the IV
needs the meter's own address, from the `07 79` record; with the converter's
only the low byte of the total would be wrong, so without that record the
telegram stays locked (wmbusmeters issues #2025, #2100). A key is accepted when
the decrypted header and filler bytes are those of the plain layout. The scheme
is confirmed for water and heat. Allocators send the same encrypted header
(`qcaloric.xmq`, test HCA4), but no public key opens one; they are read the
same way.

### ADD Grup water

`addgrup/wmp.c` (`ADX,00,07`, not in wmbusmeters) follows two wM-Bus profiles of
the vendor, published as tender attachments (links in the file). The walker shows
the standard records; the driver adds the valve state, the alarms and the battery
life. The profiles don't say what a meter without the valve accessory sends: if
it is 0, the page shows `Valve  closed`.

### Apator 162, 172 and 08

`apator/apator_water.c`: water meters whose payload is not OMS.

- 162 (`APA,05,06/07`, wmbusmeters `apator162.xmq`): mode 5; inside is one
  manufacturer block (`0F`) of tagged records with a length fixed by the tag.
  Shown are the total, the meter's date and time, the days in operation and the
  month values (`Volume#1` is the end of the last month; empty ones are left
  out). All of them, up to 13, fit on the page. The other records are skipped,
  and an unknown tag ends the reading: rows behind it are left out, and
  without a total the page says `no decoder`. The last two bytes are a CRC-16/EN-13757
  of the block from `0F` on, high byte first. wmbusmeters treats them as unknown,
  but they fit all its telegrams except an altered copy (the second `NewAndOld`)
  and a doubtful simulation line; when they do not fit, no value is shown
  (`CRC mismatch`). Hour
  and minute use the bits of wmbusmeters issue #2221 / PR #2225, which checked
  them against a clock; upstream's master (3d1e083) still reads others.
  Decrypted telegrams get the rows from the driver's `notes` callback, those in
  clear from `decode_ex`.
- 172 (`APT,04,11`) and 08 (`APT,03,03`, `APT,0F,0F`): CI 0xA0 and a counter of
  thirds, of a m³ in the 172 and of a litre in the 08. The bytes after it are not
  documented. The 08 is a water meter although it sends type 03, so the Info page
  says `Gas` beside the model.

### Apator E-ITN 40

`apator/apator.c` (`apatoreitn40`, `APA`/`APT` versions 09, 0A, 0D, 0E, type
08) is a port of wmbusmeters `drivers/src/apatoreitn40.xmq`: a proprietary
CI 0xA0 payload of 27 words. Not OMS.

- 0x0A and 0x0E are the AES firmware. Upstream does not document the
  encryption and has no telegram of it, so they show no readings, whatever
  key is set.
- Only the seal values 0 (`OK`) and 0xFFFF (`BROKEN`) are named. The sensor,
  battery and tamper bits upstream lists are unverified there; any other value
  is shown raw as `Status 0x....`.
- The history is 15 months in five rows (`M1-3` to `M13-15`), which always fit
  on the page.

### Sanxing

The S34U28 (`KPL,01,02`) sends `60 9B` where OMS puts the `2F 2F` that
proves the key. For its mode 5 short-header telegrams
`protocol/wmbus_tpl_crypto.c` asks instead for `60 9B` (or `2F 2F`) first and
the `2F 2F` padding last, with every encrypted block present: a wrong key
passes with probability 2^-31. No other meter is checked differently.

### Diehl

Hydrus, Sharky and Aerius send OMS-conformant payloads and are plain
descriptors in `diehl/diehl.c`. **IZAR** scrambles its payload with a 32-bit
LFSR keystream (PRIOS); `diehl/izar.c` is a port of wmbusmeters'
`src/driver_izar.cc` and decodes meters that use the two public default keys.
HYDRUS 2.0 (`DME,61/63/75/76,07`) sends an error word, `04 FD 17`. Under its hex
`ErrFlags` row each documented bit gets a row from the mask table of Diehl's
product specification (FW 1.1.1, p. 37): `Error` for current (`E`) and
continuous (`A`, kept 3 days) ones, `PastError` for historical (`H`, 15
months). Bit 23 and bits 28–31 are not in the table. The specification is for
0x76; 0x61 rests on one telegram whose `H05` matched the display (wmbusmeters
issue #2204), 0x75 and 0x63 on one meter each whose status byte and error word
name the same event (issue #1035, PR #2192). Such rows come from the `notes` callback of `WmbusDriverFns`, which
also runs on decrypted telegrams.

The same specification (p. 25) gives the TPL status byte of these meters as
one code over the whole byte except bit 2 (low battery): 0x80 is `H05`, 0x93
`A05`, 0x88 `E12`. The `status` callback of `WmbusDriverFns` turns a listed code
that uses bits 7..5 into `Status  A05 leakage` (`Past` for `H`), next to
the rows of the standard bits (`ALARM`, `TEMP ERR`). An unlisted code shows
`MFCT xx`, as on other meters, Diehl's included: the table is not known
to hold for them. For 0x61 it rests on the issue's telegram (status 0x80,
`H05` on the display) and one in `hydrus.xmq` (status 0xC0, `H13` in the error
word). The table prints `E99` as 0x20, but its bit columns say
0x02 and 0x20 is `H04`.

HYDRUS 1.3 (`DME,70`) codes the status byte otherwise (its product
specification, p. 34): the high nibble is one code, 0x30 `E7`, 0x70 `A4`, 0xB0
`A1`, 0xD0 `A6`, 0xF0 `A7`; 0x10 stands for `E1` or `E4` and 0x90 for `A3` or
`A5`, which cannot be told apart. 0x10 has none of bits 7..5, so the `status`
callback takes bit 4 too when it is set without them. Bits 2 (`A9`, low
battery) and 3 (`C1`) keep their standard rows. The error word of these meters is
not described and stays raw.

The high-resolution volume (`0E 91 71`) needs nothing special: the VIF and
its correction factor VIFE give the scale, and the walker applies both (shown
with 6 decimals, as a second `Volume` row).

Diehl-group frames (DME, EWT, HYD, SAP, SPL) may code the address field
differently. `wmbus_link_parse` re-reads it as wmbusmeters
`transformDiehlAddress` does: PRIOS frames (CI 0xA0..0xA7, 0xB1..0xB3),
alarms (CI 0x71) and CI 0x7A frames with bit 12 of the configuration word
send version and medium before the 4-byte ID; SAP PRIOS frames are read as
version 0x00, medium 0x07. `id`, `version` and `medium` are the re-read
values; `a_raw` keeps the bytes as sent, which the PRIOS seed needs.
`tests/test_izar.c` routes the upstream `izarv2.xmq` telegrams through the
parser and the registry.

### BMeters Hydrodigit

`bmeters/hydrodigit.c` has two trailer layouts, chosen by the version byte.
0x13 and 0x15 follow wmbusmeters `hydrodigit.xmq` (battery voltage; the month of
the fraud date is binary, the other date digits are BCD). 0x17
(HYDRODIGIT-S1) follows `hydrodigits1.xmq` of the fork
jukkapirinen/wmbusmeters (commit 248777e): another contents byte, battery in
percent, dates as DD MM YY. Upstream still reads 0x17 with the first layout,
so its expected battery voltage for those telegrams is not shown. The vendor
describes the same layout for 0x17: B METERS "HYDRODIGIT COMBO User Manual"
v1.4.3, p. 11-16. The fork also reports 0x1E with the 0x17 layout; 0x1E is not in
the manual.

The manual (p. 11) names the alarm flags in the TPL status byte of 0x17: bit 7
`reverse install`, 6 `backflow`, 5 `overflow` (several of them share one row,
such as `backflow+overflow`), 4 `burst`, bits 1-0 = 3 `leak`; bit 3 means nothing
and gets no row, bit 2 (battery removed or under a year left) stays `POWER LOW`.
That table is for the telegram without an ELL. For the OMS v4 form (behind an
ELL, CI 0x8C) the manual only refers to "Alarm Flags", a table of another
interface with another bit order (p. 26), so these keep the standard names, as do
the other versions.

### BMeters Hydroclima version 0x33

Most 0x33 telegrams are obfuscated. The version 0x34 formula below reads them:
all 91 public ones (wmbusmeters issues #434 and #351, three allocators) pass its
check and give plausible temperatures, but no display reading is known for them.
`bmeters/hydroclima_v34.c` also reads the plain form of the manufacturer block,
confirmed by one public telegram with display readings (issue #434).

### BMeters Hydroclima version 0x34

`bmeters/hydroclima_v34.c` (wmbusmeters `hydroclimav34.xmq` with its open PR
#2234) reverses the obfuscation of the long frames; there is no key to enter. One
constant differs between installations, so it is derived from a word whose plain
value is known, and two more such words must come out right: otherwise the row
shows "no readings". Short frames (monthly history) carry no readings it can
decode, so the row shows "no readings" until the next long frame.

### Kamstrup

MULTICAL (heat), the remaining flowIQ versions and OmniPower telegrams are
OMS-conformant once the link header is removed, so the generic walker handles
them.

MULTICAL 21, flowIQ 2200 and KWM 2230/3230 (`multical21.c`) send an ELL frame
(CI 0x8D) encrypted with AES-128-CTR; `app/telegram.c` decrypts it with the key
from `keys.csv` and checks the ELL payload CRC. The inner frame is either a
full frame (CI 0x78) or a compact frame (CI 0x79); the app expands a compact
frame before the driver sees it (see "Compact frames" below), so the driver
only decodes full frames. Regression vectors are in `tests/test_kamstrup.c`.

### Compact frames

Compact frames (CI 0x79 no header, 0x7B short TPL header, 0x73 long TPL
header, also inside an ELL or after OMS decryption) carry only data: a
2-byte format signature (CRC-16/EN-13757 of the DIF/VIF bytes), a 2-byte CRC
of the rebuilt full frame, then the data. `protocol/wmbus_compact.c` finds
the format and rebuilds the full record stream; the driver or the walker then
gets it as the full CI (0x78 / 0x7A / 0x72), with the TPL header of the
compact frame. It looks the format up in two places:

- a built-in table of the `compact_frame_formats` in wmbusmeters'
  `drivers/src/<driver>.xmq` (kamwater, kamheat, kampress, em24, omnipower,
  engelmann_faw, sensostar), keyed by manufacturer and medium (for CI 0x73
  those of the long TPL header);
- a 250-byte ring of formats learned at runtime from full frames, keyed by
  the signature only, as in wmbusmeters. The oldest format is evicted first.

A frame whose format is unknown shows `Status  wait full frame` and its
`Format`; one that fails the CRC shows `Status  CRC mismatch`. Neither shows
values. To support a meter before its first full frame, add its upstream
difvif string to the table in `wmbus_compact.c` (the signature is computed,
never written down). Tests: `tests/test_compact.c`.
