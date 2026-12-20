# MitsubishiAC_ESP32-C3

Local Wi-Fi control, night schedule, timers and a 24-hour chart for **Mitsubishi air conditioners**
through the **CN105** port, using an **ESP32-C3**. No cloud, no Home Assistant required.

**[English](#english) | [Tiếng Việt](#tiếng-việt)**

<p align="center">
  <img src="docs/screenshot-01.PNG" width="250" alt="Status and control">
  <img src="docs/screenshot-02.PNG" width="250" alt="Control and one-shot timers">
  <img src="docs/screenshot-03.PNG" width="250" alt="24-hour chart">
</p>
<p align="center">
  <img src="docs/screenshot-04.PNG" width="250" alt="Night schedule">
  <img src="docs/screenshot-05.PNG" width="250" alt="Details and log">
</p>

---

## English

### Contents
1. [Features](#features)
2. [⚠️ Safety and disclaimer](#️-safety-and-disclaimer)
3. [Hardware](#hardware)
4. [Wiring](#wiring)
5. [Repository layout](#repository-layout)
6. [Installation](#installation)
7. [Using the web UI](#using-the-web-ui)
8. [Rules: schedule, timers, protection](#rules-schedule-timers-protection)
9. [Firmware updates over Wi-Fi (OTA)](#firmware-updates-over-wi-fi-ota)
10. [Troubleshooting](#troubleshooting)
11. [Known limitations](#known-limitations)
12. [Credits](#credits)
13. [License](#license)

### Features

- **Web UI served by the ESP32-C3 itself** at a static IP (default `http://192.168.1.251`) —
  works from any phone or PC on the same network, nothing to install. *(UI in English and Vietnamese, selectable.)*
- **Live status** (refreshed every 15 s): power, mode, set / room temperature, compressor frequency,
  error status. Headings turn **green when the AC is on**, black when off, grey when disconnected.
- **Control panel** (collapsed to avoid accidental taps): On / Apply / Off, mode, temperature, fan,
  vertical vane. On and Off ask for confirmation.
- **Compressor protection**: power-on is locked for 3 minutes after the AC turns off.
- **One-shot ON timer** (date, time, mode, temperature, fan) and **one-shot OFF timer** (date, time).
- **Night schedule**: up to 6 daily slots, each a temperature (16–31 °C) or "turn off".
  Example: 00:00 → 24 °C, 01:00 → 25 °C, 02:00 → 26 °C.
- **24-hour chart**: room temperature, set temperature and average compressor frequency every 5 min,
  grey areas when off, markers for schedule/timer events. Survives reboots (saved hourly to flash).
- **Diagnostics**: raw CN105 replies (HEX), firmware version, IP, MAC, Wi-Fi signal, free RAM.
- **OTA updates** from Arduino IDE over Wi-Fi — no need to open the indoor unit again.
- Separate **wiring test sketch** (`CN105_Test`) with loopback test.

### ⚠️ Safety and disclaimer

- The indoor unit board carries **mains voltage (220/230 V)**. **Switch off the breaker** before opening
  the unit and before plugging/unplugging the CN105 connector.
- **CN105 pin 1 is 12 V.** Never connect it to the ESP. Identify pin 1 and pin 3 with a multimeter first.
  A reversed connector can destroy the ESP and damage the AC board.
- **Never connect USB to the ESP while the CN105 5 V wire is connected to the ESP 5 V pin** — two 5 V
  sources would be tied together. For tests with USB, remove the 5 V wire (see [Installation](#installation)).
- Insulate the ESP and the level shifter (enclosure / heat-shrink) so they cannot touch the AC board.
- Opening or modifying the unit **may void the manufacturer's warranty**.
- The CN105 protocol is reverse-engineered and unofficial. **Use at your own risk.** The author accepts no
  liability for any damage (see [LICENSE](LICENSE)).

### Hardware

| Part | Notes |
|------|-------|
| ESP32-C3 board (SuperMini or DevKitM-1) | 2.4 GHz Wi-Fi only |
| 4-channel bidirectional level shifter 3.3 V ⇄ 5 V (BSS138) | 2 channels used |
| JST **PAP-05V-S** housing + **SPHD-002T-P0.5** contacts | Mates with CN105 |
| Wires, heat-shrink, small enclosure | |
| *(optional)* 12 V → 5 V buck converter | Only if the ESP reboots on CN105 5 V |

Full list: [hardware/BOM.md](hardware/BOM.md).

<table>
  <tr>
    <td align="center"><img src="hardware/esp32-c3-supermini.jpg" width="240" alt="ESP32-C3 SuperMini"><br><sub>ESP32-C3 SuperMini (back): 5V, G, 3.3 on the left, GPIO6 / GPIO7 on the right</sub></td>
    <td align="center"><img src="hardware/level-shifter.jpg" width="240" alt="Level shifter"><br><sub>4-channel level shifter: HV side (5 V) on top, LV side (3.3 V) at the bottom</sub></td>
  </tr>
</table>

### Wiring

![Wiring diagram](hardware/wiring.png)

| CN105 pin | Signal | Connects to |
|-----------|--------|-------------|
| 1 | 12 V | **Not connected** |
| 2 | GND | Level shifter GND → ESP GND |
| 3 | 5 V | Level shifter **HV** + ESP **5V** pin |
| 4 | TX (from AC) | **HV2 → LV2 → GPIO6** (ESP RX) |
| 5 | RX (to AC) | **HV1 ← LV1 ← GPIO7** (ESP TX) |
| – | 3.3 V | ESP **3V3** → level shifter **LV** |

UART: 2400 baud, 8E1. Protocol details: [docs/protocol-CN105.md](docs/protocol-CN105.md).

<table>
  <tr>
    <td align="center"><img src="hardware/assembled-harness.jpg" width="240" alt="Assembled harness"><br><sub>Assembled: ESP32-C3 + level shifter + JST PAP-05V-S plug</sub></td>
    <td align="center"><img src="hardware/cn105-connected.jpg" width="240" alt="CN105 connected"><br><sub>JST plug in the CN105 socket of the indoor unit board (breaker OFF while plugging)</sub></td>
  </tr>
</table>

**Power note:** the ESP is normally powered from CN105 pin 3 (5 V). On some units this rail is too weak
for Wi-Fi bursts (the ESP keeps rebooting). In that case use pin 1 (12 V) through a buck converter set
to 5 V **before** connecting the ESP.

### Repository layout

```
MitsubishiAC_ESP32-C3/
├── README.md
├── LICENSE
├── .gitignore                  ← keeps config.h (your passwords) out of Git
├── firmware/
│   ├── MitsubishiAC/           ← main firmware
│   │   ├── MitsubishiAC.ino
│   │   ├── web_ui.h            ← CSS / JavaScript of the web UI
│   │   └── config.example.h    ← copy to config.h and edit
│   └── CN105_Test/             ← wiring test (read-only, Serial Monitor)
│       └── CN105_Test.ino
├── hardware/
│   ├── wiring.png
│   ├── *.jpg                ← photos of the boards and the assembly
│   └── BOM.md
└── docs/
    ├── protocol-CN105.md
    ├── troubleshooting.md
    └── screenshot-0*.PNG    ← web UI screenshots
```

### Installation

#### 1. Arduino IDE setup

1. Install **Arduino IDE 2.x**.
2. **Boards Manager** → install **esp32 by Espressif Systems**.
3. **Tools** menu:
   - Board: **ESP32C3 Dev Module**
   - USB CDC On Boot: **Enabled**
   - Partition Scheme: **Default 4MB with spiffs** (do **not** choose a "No OTA" scheme)

No extra libraries are needed (WiFi, WebServer, ESPmDNS, ArduinoOTA, Preferences come with the core).

#### 2. Get the code

```bash
git clone https://github.com/dstuyen/MitsubishiAC_ESP32-C3.git
```
or download the ZIP from GitHub.

#### 3. Test the wiring (recommended)

Open `firmware/CN105_Test/CN105_Test.ino`, upload it over USB, open Serial Monitor (115200).

1. **Loopback** (JST plug *not* in the AC, pins 4–5 of the plug shorted with a wire): type `l` → expect `PASS`.
2. Remove the short. **Remove the 5 V wire from CN105 pin 3** (the ESP is powered by USB during this test).
   Switch the breaker **off**, plug the JST into CN105, switch the breaker **on**, wait ~1 minute.
3. Type `c` → expect `CONNECTED`. Then `s` (settings) and `r` (room temperature) should match the remote.

#### 4. Configure

In `firmware/MitsubishiAC/`, copy `config.example.h` to **`config.h`** and edit:

| Setting | Meaning |
|---------|---------|
| `CFG_WIFI_SSID`, `CFG_WIFI_PASS` | Your 2.4 GHz Wi-Fi |
| `CFG_HOSTNAME` | Device name (OTA port name, `http://<hostname>.local`) |
| `CFG_OTA_PASS` | Password for Wi-Fi firmware upload — **change it** |
| `CFG_USE_STATIC_IP` | 1 = static IP (recommended), 0 = DHCP |
| `CFG_LOCAL_IP`, `CFG_GATEWAY`, `CFG_SUBNET`, `CFG_DNS1/2` | Network settings (static IP) |
| `CFG_TZ_INFO`, `CFG_TZ_OFFSET` | Time zone (default Vietnam UTC+7) |

`config.h` is in `.gitignore`, so your passwords are never pushed to GitHub.
Choose a static IP **outside the router's DHCP range**, or reserve it for the ESP's MAC address.

#### 5. Flash the firmware (first time over USB)

1. Breaker **off**, unplug the JST from the AC, put the **5 V wire back** on pin 3.
2. Connect USB, open `firmware/MitsubishiAC/MitsubishiAC.ino`, **Upload**.
3. Serial Monitor shows `WiFi OK, IP: ...` and the MAC address.
4. **Unplug USB**, plug the JST into CN105, breaker **on**.
5. Open `http://<your static IP>` (default `http://192.168.1.251`).

From now on, update over Wi-Fi (see [OTA](#firmware-updates-over-wi-fi-ota)).

### Using the web UI

| Section | Content |
|---------|---------|
| **AC status** | Power, set temperature, mode, room temperature, compressor (Hz, running/idle), error status, pending timers. Auto-refresh every 15 s. |
| **Control ▶** (collapsed) | Mode, temperature, fan, vertical vane + **On**, **Apply**, **Off**. Below: **ON timer** and **OFF timer** (one-shot). |
| **24-hour chart** | Orange = room °C, blue = set °C, green = compressor Hz, grey = off, purple dashed = events. |
| **Night schedule ▶** (collapsed) | Heading shows the summary, e.g. `00:00→24 · 01:00→25 · 02:00→26`. |
| **Details** | All values supported by the unit (incl. i-See on/off). |
| **Log** | Last 20 events. |
| **Diagnostics ▶** (collapsed) | Raw HEX replies, firmware, IP, MAC, Wi-Fi, uptime, free RAM. |

Language: **English** (default) or **Tiếng Việt**, selected at the top right of the page and remembered per browser.

Note: time inputs follow the browser/OS locale (e.g. `12:00 AM` = 00:00 midnight).

### Rules: schedule, timers, protection

**Night schedule (daily)**
- A temperature slot runs only if the AC is **ON** and in **COOL** mode, and sets exactly that temperature.
- **Respect manual changes:** after at least one slot has run tonight, changing the temperature with the
  remote or on the web skips the remaining temperature slots. Cleared when the AC turns off or at 12:00 noon
  (or with the "Resume schedule" link).
- A setting made *before* the first slot (e.g. 23 °C at bedtime) is **not** a manual change.
- An "off" slot turns the AC off if it is on.
- The night schedule **never turns the AC on.** Missed slots (power cut, no Wi-Fi) are not re-run.

**One-shot timers**
- Only the ON timer set by the user may turn the AC on.
- Missed timer: run if late by ≤ 15 minutes, otherwise cancelled (logged).
- ON timer while the AC is already on → current settings are kept. OFF timer while off → skipped.
- The ON timer does not count as a manual change; the night schedule continues normally afterwards.
- Timers are saved in flash and cleared after running.

**Compressor protection**
- After the AC turns off (any source), the **On** button is locked for 3 minutes (countdown shown).
  An ON timer falling in this window waits until the lock expires.

### Firmware updates over Wi-Fi (OTA)

1. Laptop on the same network as the ESP.
2. Arduino IDE → **Tools → Port → Network ports → `<hostname> at <IP>`** (may take 10–30 s to appear).
3. **Upload**, enter `CFG_OTA_PASS`.
4. Check the version in **Diagnostics** after ~30 s.

⚠️ Always keep the ArduinoOTA code in future firmware, otherwise you must open the unit and use USB again.
The chart is saved to flash automatically before an OTA upload.

### Troubleshooting

| Symptom | Fix |
|---------|-----|
| Serial Monitor empty | USB CDC On Boot: **Enabled** |
| OTA `No response from device` | Windows Firewall: set the Wi-Fi network to **Private**, or allow `espota.exe` |
| OTA `Unexpected response: '48'` after 100 % | Usually harmless — check the firmware version on the page |
| ESP does not join Wi-Fi | 2.4 GHz only; check `config.h`; try `WiFi.setTxPower(WIFI_POWER_8_5dBm)` |
| `.local` address does not open | Use the IP address |
| Clock `--:--`, schedule idle | No NTP time: check gateway / DNS / Internet |
| ESP keeps rebooting | CN105 5 V too weak → 12 V + buck converter |

More: [docs/troubleshooting.md](docs/troubleshooting.md).

### Known limitations

- The **IR remote does not know** about changes made from the web/schedule; its next button press
  re-sends everything on its display.
- Values depend on the model. On the author's unit: no outdoor temperature, no power/energy reading,
  whole degrees only, horizontal vane is manual (no motor). See [docs/protocol-CN105.md](docs/protocol-CN105.md).
- The web UI has **no password** — anyone on the same Wi-Fi network can control the AC.
  Do **not** expose port 80 to the Internet.
- Chart hour labels assume a fixed UTC offset (no daylight saving).
- **i-See:** changing the **mode** through CN105 turns i-See off on the author's unit (sending the i-See flag
  does not help). Temperature, fan, vane and on/off changes keep it. Press any button on the IR remote to turn
  i-See back on. The log shows `i-See: ON/OFF` whenever it changes.
- Tested on one Mitsubishi indoor unit with i-See. Other models may behave differently.

### Credits

The CN105 protocol knowledge comes from the community reverse-engineering work of
[SwiCago/HeatPump](https://github.com/SwiCago/HeatPump) and
[echavet/MitsubishiCN105ESPHome](https://github.com/echavet/MitsubishiCN105ESPHome).
This project is an independent implementation; no code was copied from those projects.

### License

[MIT](LICENSE) © 2026 Dao Son Tuyen (dstuyen)

---

## Tiếng Việt

### Mục lục
1. [Tính năng](#tính-năng)
2. [⚠️ An toàn và miễn trừ trách nhiệm](#️-an-toàn-và-miễn-trừ-trách-nhiệm)
3. [Phần cứng](#phần-cứng)
4. [Sơ đồ đấu dây](#sơ-đồ-đấu-dây)
5. [Cấu trúc thư mục](#cấu-trúc-thư-mục)
6. [Cài đặt](#cài-đặt)
7. [Sử dụng trang web](#sử-dụng-trang-web)
8. [Quy tắc: lịch, hẹn giờ, bảo vệ](#quy-tắc-lịch-hẹn-giờ-bảo-vệ)
9. [Cập nhật firmware qua WiFi (OTA)](#cập-nhật-firmware-qua-wifi-ota)
10. [Xử lý sự cố](#xử-lý-sự-cố)
11. [Giới hạn đã biết](#giới-hạn-đã-biết)
12. [Ghi nhận](#ghi-nhận)
13. [Giấy phép](#giấy-phép)

### Tính năng

- **Trang web chạy ngay trên ESP32-C3** (giao diện tiếng Anh hoặc tiếng Việt, chọn ở góc trên), truy cập qua IP cố định (mặc định `http://192.168.1.251`)
  bằng điện thoại hoặc máy tính cùng mạng, không cần cài gì thêm.
- **Trạng thái trực tiếp** (tự cập nhật mỗi 15 giây): nguồn, chế độ, nhiệt độ đặt và nhiệt độ phòng,
  tần số máy nén, trạng thái lỗi. Tiêu đề **xanh khi máy bật**, đen khi tắt, xám khi mất kết nối.
- **Bảng điều khiển** (thu gọn để chống bấm nhầm): Bật / Áp dụng / Tắt, chế độ, nhiệt độ, quạt,
  cánh dọc. Bật và Tắt có hộp xác nhận.
- **Bảo vệ máy nén**: khóa nút Bật 3 phút sau khi máy tắt.
- **Hẹn BẬT 1 lần** (ngày, giờ, chế độ, nhiệt độ, quạt) và **Hẹn TẮT 1 lần** (ngày, giờ).
- **Lịch đêm**: tối đa 6 mốc mỗi ngày, mỗi mốc là một nhiệt độ (16–31 °C) hoặc "Tắt máy".
  Ví dụ: 00:00 → 24 °C, 01:00 → 25 °C, 02:00 → 26 °C.
- **Biểu đồ 24 giờ**: nhiệt độ phòng, nhiệt độ đặt, tần số máy nén trung bình, 5 phút một điểm.
  Vùng xám là lúc máy tắt, vạch tím là mốc lịch / hẹn giờ. Dữ liệu được ghi vào flash mỗi giờ nên không mất khi khởi động lại.
- **Chẩn đoán**: dữ liệu CN105 thô (HEX), phiên bản firmware, IP, MAC, sóng WiFi, RAM trống.
- **Nạp firmware qua WiFi (OTA)** từ Arduino IDE, không cần mở dàn lạnh.
- Có **sketch test đấu dây** riêng (`CN105_Test`), kèm test loopback.

### ⚠️ An toàn và miễn trừ trách nhiệm

- Board dàn lạnh có **điện lưới 220 V**. **Ngắt CB** trước khi mở dàn lạnh và trước khi cắm hoặc rút giắc CN105.
- **Chân 1 của CN105 là 12 V.** Tuyệt đối không nối chân này vào ESP. Dùng đồng hồ đo xác định chân 1 và chân 3 trước khi đấu.
  Cắm ngược giắc có thể làm cháy ESP và hỏng board máy lạnh.
- **Không cắm USB vào ESP khi dây 5 V từ CN105 đang nối vào chân 5V của ESP**, vì như vậy hai nguồn 5 V
  bị đấu chung vào nhau. Khi cần test bằng USB, tạm rút dây 5 V ra (xem phần [Cài đặt](#cài-đặt)).
- Bọc cách điện ESP và mạch chuyển mức (cho vào hộp hoặc bọc co nhiệt), không để chạm vào board máy lạnh.
- Mở hoặc can thiệp vào máy lạnh **có thể làm mất bảo hành**.
- Giao thức CN105 do cộng đồng phân tích ngược, không phải tài liệu chính thức. **Người dùng tự chịu rủi ro.**
  Tác giả không chịu trách nhiệm về bất kỳ hư hỏng nào (xem [LICENSE](LICENSE)).

### Phần cứng

| Linh kiện | Ghi chú |
|-----------|---------|
| Board ESP32-C3 (SuperMini hoặc DevKitM-1) | Chỉ hỗ trợ WiFi 2.4 GHz |
| Mạch chuyển mức 4 kênh hai chiều 3.3 V ⇄ 5 V (BSS138) | Dùng 2 kênh |
| Vỏ giắc JST **PAP-05V-S** + cos **SPHD-002T-P0.5** | Cắm vào cổng CN105 |
| Dây, ống co nhiệt, hộp nhựa nhỏ | |
| *(tùy chọn)* Mạch hạ áp 12 V → 5 V | Chỉ cần khi ESP hay khởi động lại lúc lấy nguồn 5 V từ CN105 |

Danh sách đầy đủ: [hardware/BOM.md](hardware/BOM.md).

<table>
  <tr>
    <td align="center"><img src="hardware/esp32-c3-supermini.jpg" width="240" alt="ESP32-C3 SuperMini"><br><sub>ESP32-C3 SuperMini (mặt sau): 5V, G, 3.3 bên trái, GPIO6 / GPIO7 bên phải</sub></td>
    <td align="center"><img src="hardware/level-shifter.jpg" width="240" alt="Mạch chuyển mức"><br><sub>Mạch chuyển mức 4 kênh: phía HV (5 V) ở trên, phía LV (3.3 V) ở dưới</sub></td>
  </tr>
</table>

### Sơ đồ đấu dây

![Sơ đồ đấu dây](hardware/wiring.png)

| Chân CN105 | Tín hiệu | Nối tới |
|------------|----------|---------|
| 1 | 12 V | **Không đấu** |
| 2 | GND | GND mạch chuyển mức → GND ESP |
| 3 | 5 V | **HV** mạch chuyển mức + chân **5V** của ESP |
| 4 | TX (máy lạnh gửi) | **HV2 → LV2 → GPIO6** (RX của ESP) |
| 5 | RX (máy lạnh nhận) | **HV1 ← LV1 ← GPIO7** (TX của ESP) |
| – | 3.3 V | Chân **3V3** của ESP → **LV** mạch chuyển mức |

UART: 2400 baud, 8E1. Chi tiết giao thức: [docs/protocol-CN105.md](docs/protocol-CN105.md).

<table>
  <tr>
    <td align="center"><img src="hardware/assembled-harness.jpg" width="240" alt="Bộ mạch đã hàn"><br><sub>Bộ mạch đã hàn: ESP32-C3 + mạch chuyển mức + giắc JST PAP-05V-S</sub></td>
    <td align="center"><img src="hardware/cn105-connected.jpg" width="240" alt="Giắc đã cắm vào CN105"><br><sub>Giắc JST cắm vào cổng CN105 trên board dàn lạnh (ngắt CB trước khi cắm)</sub></td>
  </tr>
</table>

**Lưu ý về nguồn:** bình thường ESP lấy nguồn từ chân 3 (5 V) của CN105. Trên một số máy, nguồn này yếu,
không đủ dòng khi ESP phát WiFi, khiến ESP liên tục khởi động lại. Khi đó lấy nguồn từ chân 1 (12 V) qua mạch hạ áp,
và phải chỉnh mạch hạ áp ra đúng 5 V **trước khi** nối vào ESP.

### Cấu trúc thư mục

```
MitsubishiAC_ESP32-C3/
├── README.md
├── LICENSE
├── .gitignore                  ← chặn file config.h (chứa mật khẩu) khỏi Git
├── firmware/
│   ├── MitsubishiAC/           ← firmware chính
│   │   ├── MitsubishiAC.ino
│   │   ├── web_ui.h            ← CSS / JavaScript của giao diện web
│   │   └── config.example.h    ← chép thành config.h rồi sửa
│   └── CN105_Test/             ← test đấu dây (chỉ đọc, dùng Serial Monitor)
│       └── CN105_Test.ino
├── hardware/
│   ├── wiring.png
│   ├── *.jpg                ← ảnh các board và bộ mạch đã lắp
│   └── BOM.md
└── docs/
    ├── protocol-CN105.md
    ├── troubleshooting.md
    └── screenshot-0*.PNG    ← ảnh chụp giao diện web
```

### Cài đặt

#### 1. Cài Arduino IDE

1. Cài **Arduino IDE 2.x**.
2. Mở **Boards Manager** → cài **esp32 by Espressif Systems**.
3. Trong menu **Tools**, chọn:
   - Board: **ESP32C3 Dev Module**
   - USB CDC On Boot: **Enabled**
   - Partition Scheme: **Default 4MB with spiffs** (**không** chọn các kiểu "No OTA")

Không cần cài thêm thư viện nào. Các thư viện WiFi, WebServer, ESPmDNS, ArduinoOTA, Preferences đã có sẵn trong bộ esp32.

#### 2. Tải mã nguồn

```bash
git clone https://github.com/dstuyen/MitsubishiAC_ESP32-C3.git
```
hoặc tải file ZIP từ trang GitHub.

#### 3. Test đấu dây (nên làm)

Mở `firmware/CN105_Test/CN105_Test.ino`, nạp qua USB, mở Serial Monitor ở tốc độ 115200.

1. **Loopback:** giắc JST *chưa* cắm vào máy lạnh, nối tắt chân 4 và chân 5 của giắc bằng một đoạn dây. Gõ `l` → kết quả phải là `PASS`.
2. Tháo dây nối tắt. **Rút dây 5 V khỏi chân 3** (trong lúc test này ESP lấy nguồn từ USB).
   **Ngắt CB**, cắm giắc JST vào CN105, **đóng CB**, rồi chờ khoảng 1 phút.
3. Gõ `c` → kết quả phải là `CONNECTED`. Sau đó gõ `s` (đọc cài đặt) và `r` (đọc nhiệt độ phòng), so sánh với remote xem có khớp không.

#### 4. Cấu hình

Trong thư mục `firmware/MitsubishiAC/`, chép file `config.example.h` thành **`config.h`**, rồi sửa các thông số:

| Thông số | Ý nghĩa |
|----------|---------|
| `CFG_WIFI_SSID`, `CFG_WIFI_PASS` | Tên và mật khẩu WiFi 2.4 GHz |
| `CFG_HOSTNAME` | Tên thiết bị (tên cổng OTA, địa chỉ `http://<hostname>.local`) |
| `CFG_OTA_PASS` | Mật khẩu nạp firmware qua WiFi, **nên đổi** |
| `CFG_USE_STATIC_IP` | 1 = IP cố định (khuyến nghị), 0 = để router tự cấp (DHCP) |
| `CFG_LOCAL_IP`, `CFG_GATEWAY`, `CFG_SUBNET`, `CFG_DNS1/2` | Thông số mạng khi dùng IP cố định |
| `CFG_TZ_INFO`, `CFG_TZ_OFFSET` | Múi giờ (mặc định Việt Nam, UTC+7) |

File `config.h` đã nằm trong `.gitignore` nên mật khẩu không bị đẩy lên GitHub.
IP cố định phải nằm **ngoài dải IP router tự cấp (DHCP)**, hoặc được đặt dành riêng cho địa chỉ MAC của ESP trên router.

#### 5. Nạp firmware (lần đầu qua USB)

1. **Ngắt CB**, rút giắc JST khỏi máy lạnh, **nối lại dây 5 V** vào chân 3.
2. Cắm USB, mở `firmware/MitsubishiAC/MitsubishiAC.ino`, bấm **Upload**.
3. Serial Monitor hiện `WiFi OK, IP: ...` và địa chỉ MAC.
4. **Rút USB**, cắm giắc JST vào CN105, **đóng CB**.
5. Mở `http://<IP cố định>` (mặc định `http://192.168.1.251`).

Từ đây trở đi, cập nhật firmware qua WiFi (xem phần [OTA](#cập-nhật-firmware-qua-wifi-ota)).

### Sử dụng trang web

| Phần | Nội dung |
|------|----------|
| **Trạng thái** (AC status) | Nguồn, nhiệt độ đặt, chế độ, nhiệt độ phòng, máy nén (Hz, đang chạy / nghỉ), trạng thái lỗi, các hẹn giờ đang chờ. Tự cập nhật mỗi 15 giây. |
| **Điều khiển ▶** (Control, thu gọn) | Chế độ, nhiệt độ, quạt, cánh dọc và 3 nút **Bật**, **Áp dụng**, **Tắt**. Bên dưới là **Hẹn BẬT** và **Hẹn TẮT**. |
| **Biểu đồ 24 giờ** (24-hour chart) | Đường cam: nhiệt độ phòng. Xanh dương: nhiệt độ đặt. Xanh lá: tần số máy nén. Vùng xám: máy tắt. Vạch tím đứt: sự kiện lịch / hẹn giờ. |
| **Lịch đêm ▶** (Night schedule, thu gọn) | Dòng tiêu đề hiện tóm tắt lịch, ví dụ `00:00→24 · 01:00→25 · 02:00→26`. |
| **Thông tin chi tiết** (Details) | Các giá trị mà máy lạnh có hỗ trợ, kể cả trạng thái i-See bật/tắt. |
| **Nhật ký** (Log) | 20 sự kiện gần nhất. |
| **Chẩn đoán ▶** (Diagnostics, thu gọn) | Dữ liệu HEX, phiên bản firmware, IP, MAC, sóng WiFi, thời gian chạy, RAM trống. |

Ngôn ngữ: **English** (mặc định) hoặc **Tiếng Việt**, chọn ở góc trên bên phải trang; mỗi trình duyệt tự nhớ lựa chọn.

Lưu ý: ô chọn giờ hiển thị theo cài đặt của trình duyệt / hệ điều hành, ví dụ `12:00 AM` là 00:00 (nửa đêm).

### Quy tắc: lịch, hẹn giờ, bảo vệ

**Lịch đêm (hằng ngày)**
- Mốc nhiệt độ chỉ chạy khi máy đang **BẬT** và ở chế độ **COOL**, và đặt đúng nhiệt độ của mốc.
- **Tôn trọng chỉnh tay:** sau khi lịch đã chạy ít nhất 1 mốc trong đêm, nếu đổi nhiệt độ bằng remote hoặc trên web
  thì các mốc nhiệt độ còn lại sẽ bị bỏ qua. Trạng thái này tự xóa khi máy tắt hoặc lúc 12:00 trưa
  (hoặc khi bấm "Cho lịch chạy lại").
- Cài đặt *trước* mốc đầu tiên, ví dụ đặt 23 °C lúc đi ngủ, **không** bị tính là chỉnh tay.
- Mốc "Tắt máy" tắt máy lạnh nếu máy đang bật.
- Lịch đêm **không bao giờ bật máy.** Lỡ mốc (do cúp điện, mất WiFi) thì không chạy bù.

**Hẹn giờ 1 lần**
- Chỉ có Hẹn BẬT do người dùng tự đặt mới được bật máy.
- Lỡ hẹn: chạy bù nếu trễ không quá 15 phút, quá 15 phút thì hủy và ghi nhật ký.
- Đến giờ Hẹn BẬT mà máy đang bật sẵn thì giữ nguyên cài đặt. Đến giờ Hẹn TẮT mà máy đã tắt thì bỏ qua.
- Hẹn BẬT không tính là chỉnh tay; sau đó lịch đêm vẫn chạy bình thường.
- Hẹn giờ được lưu trong flash và tự xóa sau khi chạy.

**Bảo vệ máy nén**
- Sau khi máy tắt (bằng bất kỳ cách nào), nút **Bật** bị khóa 3 phút, có hiển thị đếm ngược.
  Hẹn BẬT rơi vào thời gian khóa sẽ chờ hết khóa rồi mới bật.

### Cập nhật firmware qua WiFi (OTA)

1. Laptop dùng cùng mạng với ESP.
2. Trong Arduino IDE: **Tools → Port → Network ports → `<hostname> at <IP>`**. Cổng này có thể mất 10–30 giây mới hiện.
3. Bấm **Upload**, nhập mật khẩu `CFG_OTA_PASS`.
4. Khoảng 30 giây sau, kiểm tra phiên bản firmware trong mục **Chẩn đoán**.

⚠️ Mọi bản firmware sau này phải luôn giữ phần ArduinoOTA. Nếu không, lần sau sẽ phải mở dàn lạnh và nạp bằng USB.
Biểu đồ được tự động ghi vào flash trước khi nạp OTA.

### Xử lý sự cố

| Hiện tượng | Cách xử lý |
|------------|------------|
| Serial Monitor trống | Chọn USB CDC On Boot: **Enabled** |
| OTA báo `No response from device` | Tường lửa Windows chặn: chuyển mạng WiFi sang **Private**, hoặc cho phép `espota.exe` qua tường lửa |
| OTA báo `Unexpected response: '48'` sau khi đã 100 % | Thường không sao, kiểm tra phiên bản firmware trên trang web |
| ESP không vào được WiFi | Chỉ dùng được 2.4 GHz; kiểm tra lại `config.h`; thử bật dòng `WiFi.setTxPower(WIFI_POWER_8_5dBm)` |
| Không mở được địa chỉ `.local` | Truy cập bằng địa chỉ IP |
| Đồng hồ hiện `--:--`, lịch không chạy | ESP chưa lấy được giờ (NTP): kiểm tra gateway, DNS, Internet |
| ESP liên tục khởi động lại | Nguồn 5 V từ CN105 yếu → chuyển sang lấy 12 V qua mạch hạ áp |

Xem thêm (tiếng Anh): [docs/troubleshooting.md](docs/troubleshooting.md).

### Giới hạn đã biết

- **Remote không biết** các thay đổi từ web hay từ lịch. Lần bấm tiếp theo, remote sẽ gửi lại toàn bộ cài đặt đang hiện trên màn hình của nó.
- Thông tin đọc được tùy theo model. Trên máy của tác giả: không có nhiệt độ ngoài trời, không đo điện năng,
  chỉ đặt được nhiệt độ chẵn độ, cánh ngang chỉnh bằng tay (không có motor). Xem [docs/protocol-CN105.md](docs/protocol-CN105.md).
- Trang web **không có mật khẩu**: ai dùng chung mạng WiFi cũng điều khiển được máy lạnh.
  **Không** mở cổng 80 ra Internet.
- Nhãn giờ trên biểu đồ tính theo múi giờ cố định, không hỗ trợ giờ mùa hè.
- **i-See:** trên máy của tác giả, đổi **chế độ** qua CN105 sẽ làm tắt i-See (gửi kèm cờ i-See cũng không giữ được).
  Đổi nhiệt độ, quạt, cánh đảo, bật/tắt máy thì i-See vẫn giữ nguyên. Bấm 1 nút bất kỳ trên remote để bật lại i-See.
  Nhật ký ghi `i-See: BẬT/TẮT` mỗi khi trạng thái này thay đổi.
- Mới thử nghiệm trên một dàn lạnh Mitsubishi có i-See. Các model khác có thể hoạt động khác.

### Ghi nhận

Kiến thức về giao thức CN105 có được nhờ công trình phân tích ngược của cộng đồng:
[SwiCago/HeatPump](https://github.com/SwiCago/HeatPump) và
[echavet/MitsubishiCN105ESPHome](https://github.com/echavet/MitsubishiCN105ESPHome).
Dự án này được viết độc lập, không sao chép mã nguồn của các dự án trên.

### Giấy phép

[MIT](LICENSE) © 2026 Dao Son Tuyen (dstuyen)
