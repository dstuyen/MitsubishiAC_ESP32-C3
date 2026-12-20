# Troubleshooting

Problems met while building and testing this project, with their fixes.

## Serial Monitor is empty (ESP32-C3)

- Arduino IDE → **Tools → USB CDC On Boot → Enabled**, then upload again.
- Baud rate 115200.
- If the COM port does not appear: hold **BOOT**, plug USB in, release **BOOT**.

## CN105_Test: typing a command does nothing

The loopback command is the **letter `l`** (L). In the Serial Monitor font it looks like the digit `1`.
The current test sketch accepts both `l` and `1`, and reports unknown commands.

## Loopback FAIL

- Pins 4 and 5 of the JST plug must be shorted, and the plug must **not** be in the AC.
- Measure HV ≈ 5 V and LV ≈ 3.3 V on the level shifter.
- Common GND between both sides.
- Check the channel pairs: HV1/LV1 = ESP TX path, HV2/LV2 = ESP RX path.

## "No response" to CONNECT

- Remove the loopback short.
- Wait ~1 minute after switching the breaker on.
- Swap-check TX/RX: AC TX (pin 4) must reach ESP **GPIO6**; ESP **GPIO7** must reach AC RX (pin 5).
- HV side of the level shifter must have 5 V.

## Many "stray bytes" or bad checksums

Noise or bad contacts: shorten the cable, re-crimp the JST contacts, check solder joints.
UART must be 2400 baud **8E1** (even parity).

## ESP does not join WiFi

- WiFi must be **2.4 GHz**.
- Check `CFG_WIFI_SSID` / `CFG_WIFI_PASS` in `config.h`.
- Some ESP32-C3 SuperMini boards have a weak antenna: uncomment
  `WiFi.setTxPower(WIFI_POWER_8_5dBm);` in `setup()`.

## Web page not reachable

- Use the IP address (`http://192.168.1.251` by default) — `.local` names (mDNS) do not work on every
  device (e.g. some Android phones).
- IP conflict: make sure the static IP is outside the router's DHCP range, or reserve it for the
  ESP's MAC address (shown in Serial Monitor and in the Diagnostics section).
- The phone/laptop must be on the same network.

## Clock shows `--/-- --:--:--`, schedule does not run

The ESP needs Internet access to get the time (NTP). Check gateway/DNS in `config.h`
(`CFG_GATEWAY`, `CFG_DNS1`, `CFG_DNS2`). Without NTP time the schedule and timers never run
(by design — no action at a wrong time).

## OTA upload: `[ERROR]: No response from device`

Authentication succeeds, then the ESP cannot connect back to the PC: the **Windows Firewall** blocks it.

1. Windows **Settings → Network & Internet → Wi-Fi → (your network) → Network profile type: Private**.
2. If still failing: Windows Defender Firewall → *Allow an app* → add
   `%LOCALAPPDATA%\Arduino15\packages\esp32\hardware\esp32\<version>\tools\espota.exe` (Private + Public).
3. Disable VPNs / third-party firewalls / virtual network adapters (VirtualBox, Hyper-V…) if needed.

The ESP keeps running the old firmware after a failed OTA.

## OTA upload: `[WARNING]: Unexpected response from device: '48'`

Shown after `100% Done`. Usually harmless: the upload completed. Confirm by opening the web page →
**Chẩn đoán (Diagnostics)** → firmware version, and the log line `Khởi động <version>`.

## Compile error: `'StatusView' does not name a type`

Arduino IDE auto-generates function prototypes at the top of the sketch. Any struct used as a
function return/parameter type must be declared near the top of the file (already done in this repo).

## Compile error: `config.h` / WiFi does not connect after a fresh clone

Copy `firmware/MitsubishiAC/config.example.h` to `config.h` and edit it. Without `config.h` the sketch
compiles with the example values (warning shown) and cannot join your WiFi.

## ESP keeps rebooting (Uptime resets) when powered from the AC

CN105 pin 3 (5 V) may not deliver enough current for WiFi bursts on some units. Power the ESP from
pin 1 (12 V) through a 12 V → 5 V buck converter (set to 5 V **before** connecting the ESP).

## The remote shows the wrong state

The IR remote is one-way: it does not know about changes made from the web or the schedule.
The next button press on the remote sends everything shown on its display. This cannot be fixed.

## Chart is empty

The chart starts after the first 5-minute sample once NTP time is available. Data is kept in RAM and
saved to flash every hour (and before OTA), so a power cut loses at most the last hour.
