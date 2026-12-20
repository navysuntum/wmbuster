# Drivers

`src/drivers/` is the meter-decoding layer of wM-Buster. It is small and
data-driven: a new meter is one C file plus one registry entry. To add a
driver, follow [CONTRIBUTING.md](../CONTRIBUTING.md).

## Layout

```
src/drivers/
├── engine/
│   ├── driver.h        public WmbusDriver descriptor + dispatch API
│   ├── driver.c        registry walker, OMS-walker fallback
│   ├── registry.c      the list of every supported driver
│   └── oms_split.h     helper for "OMS prefix + manufacturer trailer" frames
└── europe/
    ├── techem/         FHKV HCA, MK-Radio water, Compact V / Vario heat, smoke
    ├── qundis/         Qundis Q-Caloric / ista / Brunata HCA, Q-Water/Heat
    ├── diehl/          Hydrus, Sharky, Aerius, IZAR
    ├── kamstrup/       MULTICAL, MULTICAL 21 / flowIQ, OmniPower, Kampress
    ├── sensus/         iPERL, PolluCom F, Spanner-Pollux
    ├── itron/          BM+M, Cyble, heat, gas
    ├── apator/         amiplus, 162/172, 08, ELF, OP-041A, Ultrimis, Aquastream, NA-1, HCA
    ├── engelmann/      Sensostar, Waterstar, HCA-E2, Hydroclima, DWZ Waterstar M
    ├── zenner/         Minomess, C5-ISF, CalToSe HCA, B.One
    ├── bmeters/        HYDRODIGIT, IWM-TX5, Hydrocal, Hydroclima, RFM-AMB
    ├── elster/         gas / water / heat
    ├── sontex/         868 HCA, Supercal, Supercom 587, RFM-TX1
    ├── aquametro/      Topas ESKR, CALEC heat
    ├── maddalena/      water, Microclima, EVO868
    ├── landis_gyr/     Ultraheat, L+S water, Q-Heat 5
    ├── electricity/    ABB, EBZ, EMH, EasyMeter, Gavazzi, Schneider, IME, …
    ├── sensors/        Lansen, Weptech Munia, ELV/eQ-3, EI smoke
    └── misc/           long-tail vendors (GWF water, BFW 240-Radio, …)
```

The engine has no geographic assumptions; drivers for other regions would go
in sibling folders such as `src/drivers/north_america/`.

## Engine API

`engine/driver.h` exposes three calls:

- `wmbus_engine_find(M, V, T)` — returns the first driver whose MVT list
  matches the link-header triple, or a sentinel "unknown OMS" driver.
- `wmbus_engine_decode(M, V, T, apdu, len, out, cap)` — calls the driver's
  `decode()` if it has one, otherwise prints the driver's `title` followed by
  the standard OMS DIF/VIF walk.
- `wmbus_engine_model_name(M, V, T)` — the name shown in the meter list and
  detail header. It reads the same table as the dispatcher, so the list and
  the decoder always agree.

`wmbus_engine_registry[]` in `engine/registry.c` is the only list of drivers.
The first matching MVT row wins, so specific drivers must come before
brand-wide fallbacks.

## Manufacturer notes

### Techem

Techem compact frames are **not** OMS-conformant: the body uses fixed offsets
and a Techem-private date packing. The shared decoders live in
`techem/_compact.{h,c}`; each driver file wires an `(M,V,T)` list to one of
them.

| Driver             | wmbusmeters reference |
|--------------------|-----------------------|
| `fhkv_hca.c`       | `drivers/src/fhkvdataiii.xmq`, `drivers/src/fhkvdataiv.xmq` |
| `mkradio_water.c`  | `drivers/src/mkradio3.xmq`, `drivers/src/mkradio4.xmq`, `drivers/src/mkradio4a.xmq` |
| `mkradio3a.c`      | `drivers/src/mkradio3a.xmq` |
| `compact5_heat.c`  | `drivers/src/compact5.xmq` |
| `vario_heat.c`     | `drivers/src/vario451.xmq`, `drivers/src/vario451mid.xmq` |
| `smoke.c`          | `drivers/src/tsd2.xmq` for detection; private protocol, status bytes only |

Techem's private medium codes: 0x62 is warm water and 0x72 cold water (the
upstream `media` of mkradio3/4 and mkradio3a); 0x43 and 0xC3 are heat
(compact5, vario451). `tests/test_techem.c` routes
the upstream reference telegrams through `wmbus_link_parse` and the registry,
so a transposed `(M,V,T)` row fails there.

A Techem frame with a proprietary CI (0xA0..0xA2) that no driver claims is
shown as a labelled hex dump, never through the OMS walker: the engine
(`wmbus_engine_decode_ctx`) does this for every manufacturer.

The Info page of every meter's detail screen shows `V=xx T=yy CI=zz`
(version, medium and CI byte in hex): for a meter no driver claims, that
triple is what a new driver's MVT row needs.

Vario heat (`vario_heat.c`) decodes only CI=A2 frames. `TCH,17,43` is not in
wmbusmeters; it is mapped to Vario because its payload has the vario451
layout. `TCH,17,04` (vario451mid) sends ELL + AFL + DIF/VIF frames, which are
not decoded yet and come out as a hex dump.

Known limitations:

- The Vario heat decoder converts the raw GJ × 1000 value to kWh with
  integer math (raw × 5 / 18) and truncates to whole kWh.
- The meaning of the smoke-alarm status bits is not public. The status byte
  is shown as is; a non-zero value means an event.

### Qundis / ista / Brunata

These three vendors share the same 12-byte HCA preamble: control byte,
status, current and previous reading (u16), two M-Bus type-G dates, and
optional room and radiator temperatures. `qundis/hca_compact.c` implements
the shared decoder and registers one driver per brand, so the meter list
shows the right name.

`qundis/qundis_water_heat.c` covers Q-Water v2, Q-Heat v2 and Q-Smoke, which
are OMS-conformant and use the generic walker.

### Diehl

Hydrus, Sharky and Aerius send OMS-conformant payloads and are plain
descriptors in `diehl/diehl.c`. **IZAR** scrambles its payload with a 32-bit
LFSR keystream (PRIOS); `diehl/izar.c` is a port of wmbusmeters'
`src/driver_izar.cc` and decodes meters that use the two public default keys.
Diehl-group frames (DME, EWT, HYD, SAP, SPL) may code the address field
differently. `wmbus_link_parse` re-reads it as wmbusmeters
`transformDiehlAddress` does: PRIOS frames (CI 0xA0..0xA7, 0xB1..0xB3),
alarms (CI 0x71) and CI 0x7A frames with bit 12 of the configuration word
send version and medium before the 4-byte ID; SAP PRIOS frames are read as
version 0x00, medium 0x07. `id`, `version` and `medium` are the re-read
values; `a_raw` keeps the bytes as sent, which the PRIOS seed needs.
`tests/test_izar.c` routes the upstream `izarv2.xmq` telegrams through the
parser and the registry.

### Kamstrup

MULTICAL (heat), the remaining flowIQ versions and OmniPower telegrams are
OMS-conformant once the link header is removed, so the generic walker handles
them.

MULTICAL 21, flowIQ 2200 and KWM 2230/3230 (`multical21.c`) send an ELL frame
(CI 0x8D) encrypted with AES-128-CTR; `wmbus_app.c` decrypts it with the key
from `keys.csv` and checks the ELL payload CRC. The inner frame is either a
full frame (CI 0x78) or a compact frame (CI 0x79) that carries only data:
its first two bytes are the CRC-16/EN-13757 of the DIF/VIF template, which
the driver looks up among the nine templates from wmbusmeters'
`drivers/src/kamwater.xmq`. An unknown signature shows `Compact  format
XXXX` instead of values; adding the template from a full frame of that meter
fixes it. Regression vectors are in `tests/test_kamstrup.c`.
