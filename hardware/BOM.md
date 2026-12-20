# Bill of Materials

| # | Part | Qty | Notes |
|---|------|-----|-------|
| 1 | ESP32-C3 board (e.g. ESP32-C3 SuperMini or ESP32-C3-DevKitM-1) | 1 | Must expose GPIO6, GPIO7, 5V, 3.3V, GND. 2.4 GHz WiFi only. |
| 2 | 4-channel bidirectional logic level shifter 3.3 V ⇄ 5 V (BSS138 type, "IIC UART SPI") | 1 | Only 2 channels are used (HV1/LV1, HV2/LV2). |
| 3 | JST **PAP-05V-S** housing | 1 | Mates with the CN105 header on the indoor unit board. |
| 4 | JST **SPHD-002T-P0.5** crimp contacts | 4–5 | Pins 2, 3, 4, 5 are used. Pin 1 (12 V) stays EMPTY. Pre-crimped CN105 cables are also sold. |
| 5 | Hook-up wire (e.g. 24–26 AWG), heat-shrink tubing | – | Keep the cable short and tidy inside the indoor unit. |
| 6 | Small plastic enclosure or heat-shrink sleeve | 1 | The ESP and the level shifter must not touch the AC board or metal parts. |
| 7 | USB cable for the ESP32-C3 | 1 | First flash only. Later updates are done over WiFi (OTA). |
| 8 | *(optional)* Buck converter 12 V → 5 V (e.g. MP1584, Mini-360) | 1 | Only if the ESP reboots when powered from CN105 pin 3 (5 V). Then feed it from pin 1 (12 V) and **set the output to 5 V before connecting the ESP**. |

## Tools

- Multimeter (to identify CN105 pin 1 = 12 V, pin 3 = 5 V before connecting anything)
- Crimping tool for JST PH/PA contacts (or buy a pre-crimped cable)
- Soldering iron

## Wiring summary

| CN105 pin | Signal | Connects to |
|-----------|--------|-------------|
| 1 | 12 V | **Not connected** |
| 2 | GND | Level shifter GND (HV side) → ESP GND |
| 3 | 5 V | Level shifter HV + ESP 5V pin |
| 4 | TX (from AC) | HV2 → LV2 → ESP **GPIO6** (RX) |
| 5 | RX (to AC) | HV1 ← LV1 ← ESP **GPIO7** (TX) |
| – | 3.3 V | ESP 3V3 → level shifter LV |

See `wiring.png` for the diagram.
