# CN105 protocol notes

These notes summarise what this firmware uses. The protocol is **not officially documented by
Mitsubishi**; everything here comes from community reverse-engineering
([SwiCago/HeatPump](https://github.com/SwiCago/HeatPump),
[echavet/MitsubishiCN105ESPHome](https://github.com/echavet/MitsubishiCN105ESPHome))
and was verified on the author's unit where stated. Byte meanings may differ between models.

## Physical layer

- 5-pin JST PA connector on the indoor unit board: 1 = 12 V, 2 = GND, 3 = 5 V, 4 = TX (from AC), 5 = RX (to AC)
- 5 V logic → a level shifter is used for the 3.3 V ESP32-C3
- UART **2400 baud, 8 data bits, EVEN parity, 1 stop bit (8E1)**

## Packet format

```
FC | type | 01 30 | len | data[len] | checksum
checksum = (0xFC - sum(all previous bytes)) & 0xFF
```

| Direction | Type | Meaning |
|-----------|------|---------|
| ESP → AC | `5A` | CONNECT (`FC 5A 01 30 02 CA 01 A8`) |
| AC → ESP | `7A` | CONNECT acknowledged (`FC 7A 01 30 01 00 54`) |
| ESP → AC | `42` | Info request, `data[0]` = info code, 16 data bytes |
| AC → ESP | `62` | Info reply, `data[0]` = info code |
| ESP → AC | `41` | SET, `data[0] = 0x01` |
| AC → ESP | `61` | SET acknowledged |

## Info codes (reply `62`, `d = data`)

| Code | Field | Decoding | Verified on author's unit |
|------|-------|----------|---------------------------|
| `02` | Power | `d[3]`: 0 = off, 1 = on | ✅ |
| `02` | Mode | `d[4]`: 1 HEAT, 2 DRY, 3 COOL, 7 FAN, 8 AUTO; +0x08 when **i-See is active** | ✅ (`0B` = COOL + i-See on, `03` = COOL + i-See off) |
| `02` | Set temperature | `d[11] != 0` → `(d[11]-128)/2`; else `31 - d[5]` | ✅ (`d[11] = 0`, whole degrees only) |
| `02` | Fan | `d[6]`: 0 AUTO, 1 QUIET, 2 = 1, 3 = 2, 5 = 3, 6 = 4 | ✅ |
| `02` | Vertical vane | `d[7]`: 0 AUTO, 1–5, 7 SWING | ✅ |
| `02` | Horizontal vane | `d[10]`: 1 `<<`, 2 `<`, 3 `\|`, 4 `>`, 5 `>>`, 8 `<>`, 12 SWING | reports `03`, but the author's unit has no motor (manual vane) |
| `03` | Room temperature | `d[6] != 0` → `(d[6]-128)/2`; else `d[3] + 10` | ✅ (whole degrees) |
| `03` | Outdoor temperature | `d[5] > 1` → `(d[5]-128)/2` | ❌ not reported (`00`) |
| `04` | Error / status | `d[4] = 0x80` reported as "normal" by the community | `80` observed |
| `05` | Timers stored in the AC | `d[3]` mode (0 none, 1 off, 2 on, 3 both); `d[4]` on-set, `d[5]` off-set, `d[6]` on-remaining, `d[7]` off-remaining (×10 min) | ✅ (`00` = none) |
| `06` | Compressor | `d[3]` frequency (Hz), `d[4]` operating flag | ✅ (`23 01` = 35 Hz, running) |
| `06` | Power / energy | `d[5..6]` W, `d[7..8]` kWh/10 (some models only) | ❌ zeros |
| `09` | Stage / sub-mode | `d[3]` sub-mode, `d[4]` stage, `d[5]` auto sub-mode (some models only) | not answered |

Example replies captured on the author's unit (COOL, 20 °C, fan 1, room 25 °C, compressor 35 Hz):

```
02: FC 62 01 30 10 02 00 00 01 0B 0B 02 00 00 00 03 00 00 00 00 00 3F
03: FC 62 01 30 10 03 00 00 0F 00 00 00 00 00 00 00 00 00 00 00 00 4B
04: FC 62 01 30 10 04 00 00 00 80 00 00 00 00 00 00 00 00 00 00 00 D9
05: FC 62 01 30 10 05 00 00 00 00 00 00 00 00 00 00 00 00 00 00 00 58
06: FC 62 01 30 10 06 00 00 23 01 00 00 00 00 00 00 00 00 00 00 00 33
```

## SET packet (`41`), 22 bytes

| Byte | Content |
|------|---------|
| 0–4 | `FC 41 01 30 10` |
| 5 | `01` (set settings) |
| 6 | Flags: `01` power, `02` mode, `04` temperature, `08` fan, `10` vertical vane |
| 7 | Flags 2: `01` horizontal vane |
| 8 | Power (0/1) |
| 9 | Mode |
| 10 | Temperature index `31 - T` (units without 0.5 °C support) |
| 11 | Fan |
| 12 | Vertical vane |
| 18 | Horizontal vane |
| 19 | Temperature `T*2 + 128` (units with 0.5 °C support) |
| 21 | Checksum |

Only the fields whose flag is set are changed; the others are kept by the AC.
The firmware always reads the settings back after a SET and retries up to 3 times.

## i-See behaviour (author's unit, firmware 1.1.2)

The +0x08 flag on the mode byte means **i-See is active**, not merely that the sensor exists.
Tested with an IR remote that has **no i-See button**:

| Action | i-See afterwards |
|--------|------------------|
| Any button pressed on the IR remote | **On** (the remote always sends i-See on) |
| SET without the mode flag (temperature, fan, vane, power) | unchanged |
| SET with the mode flag and a plain mode code (e.g. `03`) | **Off** |
| SET with the mode flag and mode + 0x08 (e.g. `0A` for DRY) | **Off** (sending the flag does not keep i-See) |

Consequences in the firmware:
- The mode is included in a SET **only when it actually changes**.
- After a mode change from the web, the log says i-See is off; pressing any remote button turns it back on.
- No CN105 command is known that turns i-See back on.
