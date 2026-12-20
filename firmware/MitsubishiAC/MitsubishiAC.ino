/*
  MitsubishiAC.ino – Local web control, scheduling and 24 h chart for Mitsubishi air conditioners
                     through the CN105 port, running on an ESP32-C3.
  ----------------------------------------------------------------------------------------------
  Author : Dao Son Tuyen (dstuyen)
  License: MIT (see LICENSE)
  Protocol knowledge: community reverse-engineering of the CN105 protocol
                      (SwiCago/HeatPump, echavet/MitsubishiCN105ESPHome). No code copied.

  WEB UI  http://<static IP> or http://<hostname>.local
    Language: English (default) / Tiếng Việt, selected at the top of the page.
              The choice is stored per browser (cookie). Log lines are stored in both languages.
    Order: Status -> Control (collapsed) -> 24 h chart -> Night schedule (collapsed)
           -> Details -> Log -> Diagnostics (collapsed)

  CONTROL (collapsed to prevent accidental taps)
    - 3 buttons: On (= power on + apply selected settings) / Apply / Off. On and Off ask for confirmation.
    - 3-MINUTE POWER-ON LOCK after the AC turns off (compressor protection). Applies to the On
      button and to the one-shot ON timer.
    - One-shot ON timer (date, time, mode, temperature, fan) + one-shot OFF timer (date, time).
      Cleared after running. Missed (power cut / WiFi loss): run if late by <= 15 min, else cancel.
      ON timer while AC is already on -> keep current settings. OFF timer while AC is off -> skip.
      The ON timer does not count as a manual change.

  NIGHT SCHEDULE (every day, up to 6 slots)
    - Temperature slot: runs only when the AC is ON + COOL; sets exactly the slot temperature.
    - Respect manual changes: once at least one slot has run tonight, a manual temperature change
      (remote or web) skips the remaining temperature slots. Cleared when the AC turns off or at 12:00.
    - "Off" slot: turns the AC off if it is on.
    - The night schedule NEVER turns the AC on. Only the user-set ON timer may. Missed slots are not re-run.

  24 h CHART: one point every 5 min (room temp, set temp, average compressor frequency).
    Grey = AC off, dashed purple lines = schedule / timer events.
    Saved to flash every hour and right before an OTA upload.

  The page refreshes its status every 15 s. Headings: green = ON, black = OFF, grey = no connection.

  OTA UPDATE: Arduino IDE > Tools > Port > "<hostname>" (password CFG_OTA_PASS).
  ALWAYS keep the ArduinoOTA code in future firmware, otherwise you need USB again.

  WIRING: GPIO6 (RX) <- LV2 <- HV2 <- CN105 pin 4 (AC TX)
          GPIO7 (TX) -> LV1 -> HV1 -> CN105 pin 5 (AC RX)
          CN105 pin 2 GND, pin 3 5V (HV reference + ESP 5V), pin 1 12V NOT connected.
  ARDUINO IDE: Board "ESP32C3 Dev Module", USB CDC On Boot: Enabled,
               Partition Scheme: "Default 4MB with spiffs" (do NOT pick a "No OTA" scheme).

  Files: config.h (your settings, copy from config.example.h), web_ui.h (CSS).
  Note: since v1.1.0 the page JavaScript lives in this file (JS_APP); the JS block in web_ui.h is unused.
*/

#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <ArduinoOTA.h>
#include <Preferences.h>
#include <functional>
#include <time.h>

// Your settings live in config.h (copy config.example.h -> config.h). Falls back to the example.
#if __has_include("config.h")
#include "config.h"
#else
#include "config.example.h"
#warning "config.h not found - using config.example.h (copy it to config.h and edit your WiFi settings)"
#endif

#include "web_ui.h"

#define FW_VERSION "1.1.2"

const char *WIFI_SSID = CFG_WIFI_SSID;
const char *WIFI_PASS = CFG_WIFI_PASS;
const char *HOSTNAME  = CFG_HOSTNAME;
const char *OTA_PASS  = CFG_OTA_PASS;

IPAddress LOCAL_IP(CFG_LOCAL_IP);
IPAddress GATEWAY (CFG_GATEWAY);
IPAddress SUBNET  (CFG_SUBNET);
IPAddress DNS1    (CFG_DNS1);
IPAddress DNS2    (CFG_DNS2);

#define AC_RX_PIN  6
#define AC_TX_PIN  7
#define TZ_INFO    CFG_TZ_INFO
#define TZ_OFFSET  CFG_TZ_OFFSET
#define NSLOT      6                // night schedule slots
#define ACT_OFF    0                // slot action "turn off"
#define KEEP       255              // "keep current" (field not sent)
#define HIST_N     288              // 24 h x 12 points per hour
#define EV_N       24               // chart event markers kept
#define LOCK_MS    180000UL         // power-on lock after the AC turns off (3 min)
#define CATCHUP_S  900              // timers may run up to 15 min late
#define EV_OFF     0                // chart event code: OFF
#define EV_ON      1                //                   ON (16..31 = temperature)

HardwareSerial AC(1);
WebServer server(80);
Preferences prefs;

// Language: false = English (default), true = Vietnamese. Set per request from the "lang" cookie.
bool uiVi = false;

// ------------------------------------------------------------------ AC state
struct AcState {
  bool    valid = false;
  bool    power = false;
  uint8_t mode = 0;
  bool    iSee = false;
  float   setTemp = 0;
  float   roomTemp = 0;
  bool    halfDegMode = false;     // unit supports 0.5 °C steps
  uint8_t fan = 0;
  uint8_t vane = 0;
  unsigned long lastUpdate = 0;
} ac;

struct AcExtra {
  bool     statusValid = false;
  uint8_t  compFreq = 0;           // compressor frequency, Hz
  uint8_t  operating = 0;
  bool     errValid = false;
  uint8_t  errCode = 0;            // 0x80 = normal (community interpretation)
  bool     timerValid = false;     // timers stored inside the AC (set by remote)
  uint8_t  timerMode = 0;
  uint16_t onSet = 0, offSet = 0, onRemain = 0, offRemain = 0;   // minutes
} ex;

// Info request codes polled from the AC; raw replies kept for the Diagnostics section
const uint8_t INFO_CODES[] = {0x02, 0x03, 0x04, 0x05, 0x06, 0x09};
#define NINFO (sizeof(INFO_CODES))
struct InfoRaw {
  uint8_t len = 0;
  uint8_t b[24];
  unsigned long t = 0;             // millis() of last reply (0 = never)
  uint8_t miss = 0;
  bool    unsupported = false;     // no reply 3 times in a row -> stop asking
} info[NINFO];

bool connectedAC = false;
uint8_t failCount = 0;
unsigned long lastPoll = 0;
uint32_t pollCycle = 0;
bool espBusy = false;              // ESP itself is sending a command (not a manual change)
unsigned long lastOffMs = 0;       // when the AC was last seen turning off
bool offSeen = false;
uint32_t freqSum = 0;              // compressor frequency accumulator for the 5-min average
uint16_t freqN = 0;

// ------------------------------------------------------------------ night schedule
struct Slot {
  uint8_t en;    // 1 = enabled
  uint8_t h;
  uint8_t m;
  uint8_t act;   // 0 = turn off, 16..31 = temperature
};
Slot slots[NSLOT];
int  slotLastYday[NSLOT];
bool sessionApplied = false;       // at least one temperature slot ran tonight
bool manualOverride = false;       // respecting a manual change -> skip temperature slots
int  lastNoonYday = -1;

// ------------------------------------------------------------------ one-shot ON / OFF timers
struct TimerOn  { uint8_t en, mode, temp, fan; uint32_t at; };
struct TimerOff { uint8_t en, r1, r2, r3; uint32_t at; };
TimerOn  tOn  = {0, 3, 26, 0, 0};
TimerOff tOff = {0, 0, 0, 0, 0};
unsigned long tOnNextTry = 0, tOffNextTry = 0;

// ------------------------------------------------------------------ chart history
struct Sample { uint32_t ts; int8_t room; int8_t set; uint8_t freq; uint8_t flags; };
#define SF_VALID 0x01
#define SF_POWER 0x02
struct Hist { uint16_t head; uint16_t count; Sample s[HIST_N]; };
struct Ev   { uint32_t ts; uint8_t code; uint8_t r[3]; };
struct Evs  { uint8_t head; uint8_t count; uint8_t r[2]; Ev e[EV_N]; };
Hist hist;
Evs  evs;
int  lastSampleKey = -1;
int  lastSaveKey = -1;

// Status values shared by the page and the /status JSON.
// Must be declared near the top: Arduino IDE auto-inserts the makeStatus() prototype above.
struct StatusView {
  String st, title, big, mode, room, freq, err, upd, now, tmr, note;
  unsigned long lock;
};

const uint8_t PKT_CONNECT[] = {0xFC, 0x5A, 0x01, 0x30, 0x02, 0xCA, 0x01, 0xA8};

// NOTE: keep all type declarations ABOVE the first function definition. Arduino IDE inserts
// auto-generated function prototypes right before the first function in the file.

// ------------------------------------------------------------------ language helper
// Returns the English or Vietnamese text depending on the current request's language
const char *T(const char *en, const char *vi) {
  return uiVi ? vi : en;
}

// ------------------------------------------------------------------ time helpers
String two(int v) {
  char b[4];
  snprintf(b, sizeof(b), "%02d", v);
  return String(b);
}

bool timeValid() {
  return time(nullptr) > 1700000000;
}

// English: "Dec 20 14:05", Vietnamese: "20/12 14:05"
String fmtTime(uint32_t e, bool withSec) {
  if (!e) return "--";
  time_t x = e;
  struct tm t;
  localtime_r(&x, &t);
  char b[24];
  if (uiVi) strftime(b, sizeof(b), withSec ? "%d/%m %H:%M:%S" : "%d/%m %H:%M", &t);
  else      strftime(b, sizeof(b), withSec ? "%b %d %H:%M:%S" : "%b %d %H:%M", &t);
  return String(b);
}

String nowStr() {
  if (!timeValid()) return "--";
  return fmtTime(time(nullptr), true);
}

String fmtEpoch(uint32_t e) {
  return fmtTime(e, false);
}

String dtValue(uint32_t e) {          // value for <input type='datetime-local'>
  time_t x = e;
  struct tm t;
  localtime_r(&x, &t);
  char b[20];
  strftime(b, sizeof(b), "%Y-%m-%dT%H:%M", &t);
  return String(b);
}

bool parseDT(const String &s, uint32_t &out) {   // "YYYY-MM-DDTHH:MM"
  int Y, M, D, hh, mm;
  if (sscanf(s.c_str(), "%d-%d-%dT%d:%d", &Y, &M, &D, &hh, &mm) != 5) return false;
  struct tm t = {};
  t.tm_year = Y - 1900; t.tm_mon = M - 1; t.tm_mday = D;
  t.tm_hour = hh; t.tm_min = mm; t.tm_sec = 0; t.tm_isdst = -1;
  time_t e = mktime(&t);
  if (e <= 0) return false;
  out = (uint32_t)e;
  return true;
}

String hexStr(const uint8_t *b, int len) {
  String s;
  char x[4];
  for (int i = 0; i < len; i++) {
    snprintf(x, sizeof(x), "%02X ", b[i]);
    s += x;
  }
  return s;
}

String fmtT(float v) {
  if (fabs(v - (int)v) < 0.01f) return String((int)v);
  return String(v, 1);
}

// ------------------------------------------------------------------ log (ring buffer, both languages)
#define LOG_N 20
uint32_t logTs[LOG_N];
String logEn[LOG_N], logVi[LOG_N];
int logIdx = 0;

void addLog2(const String &en, const String &vi) {
  Serial.println(en);
  logTs[logIdx] = timeValid() ? (uint32_t)time(nullptr) : 0;
  logEn[logIdx] = en;
  logVi[logIdx] = vi;
  logIdx = (logIdx + 1) % LOG_N;
}

// Builds the message once per language (the builder uses T() and the name helpers)
void logL(std::function<String()> build) {
  bool saved = uiVi;
  uiVi = false; String en = build();
  uiVi = true;  String vi = build();
  uiVi = saved;
  addLog2(en, vi);
}

void logOverride() {
  addLog2("-> Respecting manual change: remaining temperature slots skipped",
          "-> Tôn trọng chỉnh tay: bỏ qua các mốc nhiệt độ còn lại");
}

int infoIndex(uint8_t code) {
  for (int i = 0; i < (int)NINFO; i++)
    if (INFO_CODES[i] == code) return i;
  return -1;
}

// ------------------------------------------------------------------ display names
const char *modeName(uint8_t m) {
  switch (m) {
    case 0x01: return T("HEAT", "HEAT (sưởi)");
    case 0x02: return T("DRY", "DRY (hút ẩm)");
    case 0x03: return T("COOL", "COOL (làm lạnh)");
    case 0x07: return T("FAN", "FAN (quạt)");
    case 0x08: return "AUTO";
    default:   return "?";
  }
}

const char *modeShort(uint8_t m) {
  switch (m) {
    case 0x01: return "HEAT";
    case 0x02: return "DRY";
    case 0x03: return "COOL";
    case 0x07: return "FAN";
    case 0x08: return "AUTO";
    default:   return "?";
  }
}

const char *fanName(uint8_t f) {
  switch (f) {
    case 0: return "AUTO";
    case 1: return "QUIET";
    case 2: return "1";
    case 3: return "2";
    case 5: return "3";
    case 6: return "4";
    default: return "?";
  }
}

String vaneName(uint8_t v) {
  if (v == 0) return "AUTO";
  if (v == 7) return T("SWING", "SWING (đảo)");
  if (v >= 1 && v <= 5) return String(T("Position ", "Vị trí ")) + String(v);
  return "?";
}

const char *timerModeName(uint8_t m) {
  switch (m) {
    case 0: return T("None", "Không hẹn");
    case 1: return T("OFF timer", "Hẹn TẮT");
    case 2: return T("ON timer", "Hẹn BẬT");
    case 3: return T("ON + OFF timers", "Hẹn BẬT + TẮT");
    default: return "?";
  }
}

String actName(uint8_t a) {
  if (a == ACT_OFF) return T("Turn off", "Tắt máy");
  return String(a) + " °C";
}

// Seconds left of the power-on lock (0 = unlocked)
unsigned long lockRemainS() {
  if (!offSeen) return 0;
  unsigned long e = millis() - lastOffMs;
  if (e >= LOCK_MS) return 0;
  return (LOCK_MS - e + 999) / 1000;
}

void addEvent(uint8_t code) {
  if (!timeValid()) return;
  Ev &e = evs.e[evs.head];
  e.ts = time(nullptr);
  e.code = code;
  evs.head = (evs.head + 1) % EV_N;
  if (evs.count < EV_N) evs.count++;
}

// ------------------------------------------------------------------ CN105 protocol
// Packet: FC | type | 01 30 | len | data[len] | checksum, checksum = (0xFC - sum(bytes)) & 0xFF
// UART 2400 baud, 8 data bits, EVEN parity, 1 stop bit.
uint8_t checksum(const uint8_t *b, size_t len) {
  uint16_t sum = 0;
  for (size_t i = 0; i < len; i++) sum += b[i];
  return (0xFC - sum) & 0xFF;
}

// Returns packet length, 0 = timeout, -1 = invalid length
int readPacket(uint8_t *buf, size_t maxLen, uint32_t timeoutMs) {
  uint32_t t0 = millis();
  size_t idx = 0, need = 0;
  while (millis() - t0 < timeoutMs) {
    if (!AC.available()) { delay(1); continue; }
    uint8_t c = AC.read();
    if (idx == 0 && c != 0xFC) continue;
    buf[idx++] = c;
    if (idx == 5) {
      need = 5 + buf[4] + 1;
      if (need > maxLen) return -1;
    }
    if (need && idx >= need) return idx;
  }
  return 0;
}

// Called whenever new settings are read: detects off / on / manual changes
void onSettingsChanged(bool prevPower, float prevTemp) {
  if (prevPower && !ac.power) {
    lastOffMs = millis();
    offSeen = true;
    addLog2("AC turned OFF", "Máy lạnh TẮT");
    if (sessionApplied || manualOverride)
      addLog2("-> Tonight's schedule state reset", "-> Reset trạng thái lịch đêm nay");
    sessionApplied = false;
    manualOverride = false;
    return;
  }
  if (!prevPower && ac.power) {
    logL([&]() {
      return String(T("AC turned ON, ", "Máy lạnh BẬT, ")) + modeShort(ac.mode) + ", " + fmtT(ac.setTemp) + " °C";
    });
    return;
  }
  if (!espBusy && ac.power && fabs(ac.setTemp - prevTemp) > 0.1) {
    logL([&]() {
      return String(T("Manual change (remote): ", "Chỉnh tay (remote): ")) + fmtT(prevTemp) + " -> " +
             fmtT(ac.setTemp) + " °C";
    });
    if (sessionApplied && !manualOverride) {
      manualOverride = true;
      logOverride();
    }
  }
}

// Decodes one received packet, returns its type byte (0 = bad checksum)
uint8_t handlePacket(const uint8_t *p, int len) {
  if (len < 6 || checksum(p, len - 1) != p[len - 1]) return 0;
  const uint8_t *d = p + 5;
  switch (p[1]) {
    case 0x7A:                       // CONNECT acknowledged
      connectedAC = true;
      break;

    case 0x62: {                     // info reply, d[0] = info code
      int idx = infoIndex(d[0]);
      if (idx >= 0) {
        int n = len > 24 ? 24 : len;
        memcpy(info[idx].b, p, n);
        info[idx].len = n;
        info[idx].t = millis();
        if (info[idx].t == 0) info[idx].t = 1;
        info[idx].miss = 0;
        info[idx].unsupported = false;
      }
      switch (d[0]) {
        case 0x02: {                 // settings
          bool  prevValid = ac.valid;
          bool  prevPower = ac.power;
          bool  prevISee  = ac.iSee;
          float prevTemp  = ac.setTemp;
          ac.power = d[3];
          ac.iSee = d[4] > 0x08;     // +0x08 on the mode byte = i-See active
          ac.mode = ac.iSee ? d[4] - 0x08 : d[4];
          if (prevValid && prevISee != ac.iSee)
            addLog2(ac.iSee ? "i-See: ON" : "i-See: OFF", ac.iSee ? "i-See: BẬT" : "i-See: TẮT");
          if (d[11] != 0) { ac.halfDegMode = true;  ac.setTemp = (d[11] - 128) / 2.0f; }
          else            { ac.halfDegMode = false; ac.setTemp = 31 - d[5]; }
          ac.fan = d[6];
          ac.vane = d[7];
          ac.valid = true;
          ac.lastUpdate = millis();
          if (prevValid) onSettingsChanged(prevPower, prevTemp);
          break;
        }
        case 0x03:                   // room temperature
          ac.roomTemp = (d[6] != 0) ? (d[6] - 128) / 2.0f : (float)(d[3] + 10);
          break;
        case 0x04: {                 // error / status code
          uint8_t code = d[4];
          if (code != 0x80 && (!ex.errValid || ex.errCode != code))
            logL([&]() {
              return String(T("WARNING: the AC reports an abnormal code 0x",
                              "CẢNH BÁO: máy lạnh báo mã bất thường 0x")) + hexStr(&code, 1);
            });
          if (code == 0x80 && ex.errValid && ex.errCode != 0x80)
            addLog2("Status code back to normal", "Mã trạng thái trở lại bình thường");
          ex.errValid = true;
          ex.errCode = code;
          break;
        }
        case 0x05:                   // timers stored in the AC
          ex.timerValid = true;
          ex.timerMode = d[3];
          ex.onSet = d[4] * 10;
          ex.offSet = d[5] * 10;
          ex.onRemain = d[6] * 10;
          ex.offRemain = d[7] * 10;
          break;
        case 0x06:                   // compressor status
          ex.statusValid = true;
          ex.compFreq = d[3];
          ex.operating = d[4];
          freqSum += d[3];
          freqN++;
          break;
      }
      break;
    }
  }
  return p[1];
}

// Sends a packet and waits for a reply of the expected type
bool transact(const uint8_t *pkt, size_t len, uint8_t expectType) {
  while (AC.available()) AC.read();
  AC.write(pkt, len);
  AC.flush();
  uint8_t buf[64];
  uint32_t t0 = millis();
  while (millis() - t0 < 1000) {
    int n = readPacket(buf, sizeof(buf), 600);
    if (n <= 0) break;
    if (handlePacket(buf, n) == expectType) return true;
  }
  return false;
}

bool acConnect() {
  return transact(PKT_CONNECT, sizeof(PKT_CONNECT), 0x7A);
}

bool acRequest(uint8_t code) {
  uint8_t p[22] = {0};
  p[0] = 0xFC; p[1] = 0x42; p[2] = 0x01; p[3] = 0x30; p[4] = 0x10;
  p[5] = code;
  p[21] = checksum(p, 21);
  return transact(p, 22, 0x62);
}

// Requests one info code; marks it unsupported after 3 missed replies
void requestInfo(uint8_t code) {
  int idx = infoIndex(code);
  if (idx < 0 || info[idx].unsupported) return;
  unsigned long before = info[idx].t;
  acRequest(code);
  if (info[idx].t == before) {
    if (++info[idx].miss >= 3) {
      info[idx].unsupported = true;
      logL([&]() {
        return String(T("Code 0x", "Mã 0x")) + hexStr(&code, 1) +
               T(": no reply -> not supported", ": máy không trả lời -> không hỗ trợ");
      });
    }
  }
}

void buildSetHeader(uint8_t *p) {
  memset(p, 0, 22);
  p[0] = 0xFC; p[1] = 0x41; p[2] = 0x01; p[3] = 0x30; p[4] = 0x10;
  p[5] = 0x01;                     // SET settings
}

void putTemp(uint8_t *p, float t) {
  if (t < 16) t = 16;
  if (t > 31) t = 31;
  if (ac.halfDegMode) p[19] = (uint8_t)(t * 2 + 128);
  else                p[10] = (uint8_t)(31 - (int)t);
}

bool acSendTemp(float t) {
  uint8_t p[22];
  buildSetHeader(p);
  p[6] = 0x04;                     // flag: temperature only
  putTemp(p, t);
  p[21] = checksum(p, 21);
  return transact(p, 22, 0x61);
}

bool acSendPowerOff() {
  uint8_t p[22];
  buildSetHeader(p);
  p[6] = 0x01;                     // flag: power only
  p[8] = 0x00;                     // OFF
  p[21] = checksum(p, 21);
  return transact(p, 22, 0x61);
}

// (power if setPower) + (mode if setMode) + temperature + fan (+ vertical vane unless KEEP)
bool acSendFull(bool setPower, bool powerOn, bool setMode, uint8_t modeByte, float t, uint8_t fan, uint8_t vane) {
  uint8_t p[22];
  buildSetHeader(p);
  p[6] = 0x04 | 0x08;
  if (setPower) { p[6] |= 0x01; p[8] = powerOn ? 1 : 0; }
  if (setMode)  { p[6] |= 0x02; p[9] = modeByte; }
  putTemp(p, t);
  p[11] = fan;
  if (vane != KEEP) { p[6] |= 0x10; p[12] = vane; }
  p[21] = checksum(p, 21);
  return transact(p, 22, 0x61);
}

// The *Verified functions send, read back and retry up to 3 times
bool acSetTempVerified(float t) {
  espBusy = true;
  bool ok = false;
  for (int i = 0; i < 3 && !ok; i++) {
    if (!connectedAC) acConnect();
    acSendTemp(t);
    delay(1500);
    ok = acRequest(0x02) && fabs(ac.setTemp - t) < 0.1f;
    if (!ok) delay(1000);
  }
  espBusy = false;
  return ok;
}

bool acPowerOffVerified() {
  espBusy = true;
  bool ok = false;
  for (int i = 0; i < 3 && !ok; i++) {
    if (!connectedAC) acConnect();
    acSendPowerOff();
    delay(2000);
    ok = acRequest(0x02) && !ac.power;
    if (!ok) delay(1000);
  }
  espBusy = false;
  return ok;
}

// i-See handling (tested on the author's unit):
//  - The mode byte reported by the AC carries an i-See flag (+0x08).
//  - Any SET that includes the mode turns i-See OFF, even when mode + 0x08 is sent.
//    So the mode is sent ONLY when it actually changes (temperature / fan / vane / power keep i-See).
//  - Pressing any button on the IR remote turns i-See back ON (the remote always sends it).
bool acSetFullVerified(bool setPower, bool powerOn, uint8_t mode, float t, uint8_t fan, uint8_t vane) {
  espBusy = true;
  bool modeChange = !ac.valid || ac.mode != mode;
  bool iSeeLost   = modeChange && ac.valid && ac.iSee;
  bool ok = false;
  for (int i = 0; i < 3 && !ok; i++) {
    if (!connectedAC) acConnect();
    acSendFull(setPower, powerOn, modeChange, mode, t, fan, vane);
    delay(2000);
    ok = acRequest(0x02) && ac.mode == mode && (!setPower || ac.power == powerOn);
    if (ok && mode != 0x07) ok = fabs(ac.setTemp - t) < 0.1f;   // FAN mode has no set temperature
    if (!ok) delay(1000);
  }
  espBusy = false;
  if (ok && iSeeLost && !ac.iSee)
    addLog2("-> Mode changed: i-See is now off (press any remote button to turn it back on)",
            "-> Đổi chế độ: i-See đã tắt (bấm 1 nút bất kỳ trên remote để bật lại)");
  return ok;
}

bool readSettingsRetry() {
  for (int k = 0; k < 5; k++) {
    if (!connectedAC) acConnect();
    if (acRequest(0x02)) return true;
    delay(2000);
  }
  return false;
}

// Called every 15 s
void pollAC() {
  if (!connectedAC) {
    if (acConnect()) { addLog2("AC connection OK", "Kết nối máy lạnh OK"); failCount = 0; }
    return;
  }
  bool ok = acRequest(0x02);
  if (ok) failCount = 0;
  else if (++failCount >= 3) {
    connectedAC = false;
    addLog2("No response from the AC, reconnecting", "Mất phản hồi từ máy lạnh, sẽ kết nối lại");
    return;
  }
  requestInfo(0x03);
  requestInfo(0x06);
  if (pollCycle % 4 == 0) {        // about once per minute
    requestInfo(0x04);
    requestInfo(0x05);
    requestInfo(0x09);
  }
  pollCycle++;
}

// ------------------------------------------------------------------ chart: sampling + persistence
void addSample(uint32_t ts) {
  Sample &s = hist.s[hist.head];
  s.ts = ts;
  s.flags = 0;
  s.room = 0; s.set = 0; s.freq = 0;
  if (connectedAC && ac.valid) {
    s.flags |= SF_VALID;
    if (ac.power) s.flags |= SF_POWER;
    s.room = (int8_t)lroundf(ac.roomTemp);
    s.set  = (int8_t)lroundf(ac.setTemp);
    s.freq = freqN ? (uint8_t)((freqSum + freqN / 2) / freqN) : ex.compFreq;
  }
  freqSum = 0;
  freqN = 0;
  hist.head = (hist.head + 1) % HIST_N;
  if (hist.count < HIST_N) hist.count++;
}

void saveHist() {
  prefs.putBytes("hist", &hist, sizeof(hist));
  prefs.putBytes("evs", &evs, sizeof(evs));
}

void loadHist() {
  memset(&hist, 0, sizeof(hist));
  memset(&evs, 0, sizeof(evs));
  if (prefs.getBytesLength("hist") == sizeof(hist)) prefs.getBytes("hist", &hist, sizeof(hist));
  if (prefs.getBytesLength("evs") == sizeof(evs))   prefs.getBytes("evs", &evs, sizeof(evs));
  if (hist.head >= HIST_N || hist.count > HIST_N) memset(&hist, 0, sizeof(hist));
  if (evs.head >= EV_N || evs.count > EV_N)       memset(&evs, 0, sizeof(evs));
}

// Sample every 5 minutes (aligned to the clock), save to flash every hour
void checkHistory() {
  struct tm t;
  if (!getLocalTime(&t, 10) || t.tm_year < (2024 - 1900)) return;
  int key = t.tm_yday * 1440 + t.tm_hour * 60 + t.tm_min;
  if (t.tm_min % 5 == 0 && key != lastSampleKey) {
    lastSampleKey = key;
    addSample(time(nullptr));
  }
  int hk = t.tm_yday * 24 + t.tm_hour;
  if (t.tm_min == 0 && hk != lastSaveKey) {
    lastSaveKey = hk;
    saveHist();
  }
}

// ------------------------------------------------------------------ night schedule
void runSlot(int i) {
  const Slot &s = slots[i];
  auto tag = [&]() -> String {
    return String(T("Slot ", "Mốc ")) + two(s.h) + ":" + two(s.m) + " (" + actName(s.act) + "): ";
  };

  if (!readSettingsRetry()) {
    logL([&]() { return tag() + T("cannot read the AC, skipped", "không đọc được máy lạnh, bỏ qua"); });
    return;
  }
  if (!ac.power) {
    logL([&]() { return tag() + T("AC is OFF, skipped", "máy đang TẮT, bỏ qua"); });
    return;
  }

  if (s.act == ACT_OFF) {
    if (acPowerOffVerified()) {
      logL([&]() { return tag() + T("AC turned OFF ✔", "đã TẮT máy ✔"); });
      addEvent(EV_OFF);
    } else {
      logL([&]() { return tag() + T("TURN OFF FAILED", "TẮT MÁY THẤT BẠI"); });
    }
    return;
  }

  if (manualOverride) {
    logL([&]() { return tag() + T("respecting manual change, skipped", "đang tôn trọng chỉnh tay, bỏ qua"); });
    return;
  }
  if (ac.mode != 0x03) {
    logL([&]() { return tag() + T("not in COOL mode, skipped", "không ở chế độ COOL, bỏ qua"); });
    return;
  }
  if (fabs(ac.setTemp - s.act) < 0.1f) {
    sessionApplied = true;           // slot counts as run (AC already at this value)
    logL([&]() {
      return tag() + T("already set to ", "máy đã đặt đúng ") + String(s.act) + T(" °C, unchanged", " °C, giữ nguyên");
    });
    return;
  }
  float oldT = ac.setTemp;
  if (acSetTempVerified(s.act)) {
    sessionApplied = true;
    addEvent(s.act);
    logL([&]() {
      return tag() + T("changed ", "đã đổi ") + fmtT(oldT) + " -> " + String(s.act) + " °C ✔";
    });
  } else {
    logL([&]() { return tag() + T("TEMPERATURE CHANGE FAILED", "ĐỔI NHIỆT ĐỘ THẤT BẠI"); });
  }
}

void checkSchedule() {
  struct tm t;
  if (!getLocalTime(&t, 10)) return;
  if (t.tm_year < (2024 - 1900)) return;             // no NTP time yet

  // 12:00 noon: reset tonight's schedule state
  if (t.tm_hour == 12 && t.tm_min == 0 && lastNoonYday != t.tm_yday) {
    lastNoonYday = t.tm_yday;
    if (sessionApplied || manualOverride)
      addLog2("12:00 – night schedule state reset", "12:00 – reset trạng thái lịch đêm");
    sessionApplied = false;
    manualOverride = false;
  }

  for (int i = 0; i < NSLOT; i++) {
    if (!slots[i].en) continue;
    if (t.tm_hour == slots[i].h && t.tm_min == slots[i].m && slotLastYday[i] != t.tm_yday) {
      slotLastYday[i] = t.tm_yday;
      runSlot(i);
    }
  }
}

void defaultSlots() {
  const Slot def[NSLOT] = {
    {1,  0, 0, 24},
    {1,  1, 0, 25},
    {1,  2, 0, 26},
    {0,  6, 0, ACT_OFF},
    {0,  0, 0, 26},
    {0,  0, 0, 26},
  };
  memcpy(slots, def, sizeof(slots));
}

void loadSlots() {
  if (prefs.getBytesLength("slots") == sizeof(slots)) {
    prefs.getBytes("slots", slots, sizeof(slots));
    for (int i = 0; i < NSLOT; i++) {
      Slot &s = slots[i];
      bool bad = s.h > 23 || s.m > 59 || (s.act != ACT_OFF && (s.act < 16 || s.act > 31));
      if (bad) { defaultSlots(); break; }
    }
  } else {
    defaultSlots();
  }
}

void saveSlots() {
  prefs.putBytes("slots", slots, sizeof(slots));
}

String schedSummary() {
  String s;
  for (int i = 0; i < NSLOT; i++) {
    if (!slots[i].en) continue;
    if (s.length()) s += " · ";
    s += two(slots[i].h) + ":" + two(slots[i].m) + "→";
    if (slots[i].act == ACT_OFF) s += T("OFF", "TẮT");
    else s += String(slots[i].act);
  }
  if (!s.length()) s = T("(empty)", "(trống)");
  return s;
}

// ------------------------------------------------------------------ one-shot ON / OFF timers
void saveTimers() {
  prefs.putBytes("ton", &tOn, sizeof(tOn));
  prefs.putBytes("toff", &tOff, sizeof(tOff));
}

void loadTimers() {
  if (prefs.getBytesLength("ton") == sizeof(tOn))   prefs.getBytes("ton", &tOn, sizeof(tOn));
  if (prefs.getBytesLength("toff") == sizeof(tOff)) prefs.getBytes("toff", &tOff, sizeof(tOff));
}

String timerOnDesc() {
  return String(modeShort(tOn.mode)) + " " + String(tOn.temp) + " °C, " + T("fan ", "quạt ") + fanName(tOn.fan);
}

// true = done (success or skipped), false = retry later
bool runTimerOn() {
  if (!readSettingsRetry()) {
    addLog2("ON timer: cannot read the AC, will retry", "Hẹn BẬT: không đọc được máy lạnh, sẽ thử lại");
    return false;
  }
  if (ac.power) {
    addLog2("ON timer: AC already on, settings kept", "Hẹn BẬT: máy đang bật sẵn, giữ nguyên cài đặt");
    return true;
  }
  if (acSetFullVerified(true, true, tOn.mode, tOn.temp, tOn.fan, KEEP)) {
    logL([&]() { return String(T("ON timer: turned ON ", "Hẹn BẬT: đã BẬT ")) + timerOnDesc() + " ✔"; });
    addEvent(EV_ON);
    return true;
  }
  addLog2("ON timer: FAILED, will retry", "Hẹn BẬT: THẤT BẠI, sẽ thử lại");
  return false;
}

bool runTimerOff() {
  if (!readSettingsRetry()) {
    addLog2("OFF timer: cannot read the AC, will retry", "Hẹn TẮT: không đọc được máy lạnh, sẽ thử lại");
    return false;
  }
  if (!ac.power) {
    addLog2("OFF timer: AC already off, skipped", "Hẹn TẮT: máy đã tắt, bỏ qua");
    return true;
  }
  if (acPowerOffVerified()) {
    addLog2("OFF timer: AC turned OFF ✔", "Hẹn TẮT: đã TẮT máy ✔");
    addEvent(EV_OFF);
    return true;
  }
  addLog2("OFF timer: FAILED, will retry", "Hẹn TẮT: THẤT BẠI, sẽ thử lại");
  return false;
}

void checkTimers() {
  if (!timeValid()) return;
  uint32_t now = time(nullptr);

  if (tOn.en && now >= tOn.at && millis() >= tOnNextTry) {
    if (now - tOn.at > CATCHUP_S) {
      logL([&]() {
        return String(T("ON timer ", "Hẹn BẬT ")) + fmtEpoch(tOn.at) +
               T(": more than 15 min late, cancelled", ": trễ quá 15 phút, hủy");
      });
      tOn.en = 0; saveTimers();
    } else if (lockRemainS() > 0) {
      // wait until the compressor protection lock expires
    } else if (runTimerOn()) {
      tOn.en = 0; saveTimers();
    } else {
      tOnNextTry = millis() + 30000;
    }
  }

  if (tOff.en && now >= tOff.at && millis() >= tOffNextTry) {
    if (now - tOff.at > CATCHUP_S) {
      logL([&]() {
        return String(T("OFF timer ", "Hẹn TẮT ")) + fmtEpoch(tOff.at) +
               T(": more than 15 min late, cancelled", ": trễ quá 15 phút, hủy");
      });
      tOff.en = 0; saveTimers();
    } else if (runTimerOff()) {
      tOff.en = 0; saveTimers();
    } else {
      tOffNextTry = millis() + 30000;
    }
  }
}

// ------------------------------------------------------------------ web helpers
// Language from the "lang" cookie (default English)
void setLangFromRequest() {
  uiVi = server.header("Cookie").indexOf("lang=vi") >= 0;
}

// Pages are sent in chunks to keep RAM usage low
void beginChunked(const char *type) {
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, type, "");
}

void sendPart(String &h) {
  if (h.length()) {
    server.sendContent(h);
    h = "";
  }
}

void endChunked() {
  server.sendContent("");
}

void addOpt(String &h, int v, const String &label, int cur) {
  h += "<option value='" + String(v) + "'";
  if (v == cur) h += " selected";
  h += ">" + label + "</option>";
}

void addRow(String &h, const String &k, const String &v) {
  h += "<tr><td>" + k + "</td><td>" + v + "</td></tr>";
}

void modeOpts(String &h, int cur) {
  addOpt(h, 3, modeName(3), cur);
  addOpt(h, 2, modeName(2), cur);
  addOpt(h, 7, modeName(7), cur);
  addOpt(h, 8, modeName(8), cur);
  addOpt(h, 1, modeName(1), cur);
}

void tempOpts(String &h, int cur) {
  for (int t = 16; t <= 31; t++) addOpt(h, t, String(t) + " °C", cur);
}

void fanOpts(String &h, int cur) {
  addOpt(h, 0, "AUTO", cur);
  addOpt(h, 1, "QUIET", cur);
  addOpt(h, 2, "1", cur);
  addOpt(h, 3, "2", cur);
  addOpt(h, 5, "3", cur);
  addOpt(h, 6, "4", cur);
}

// ------------------------------------------------------------------ web: status (page + JSON)
StatusView makeStatus() {
  StatusView v;
  bool ok = connectedAC && ac.valid;
  if (!ok)           { v.st = "na";  v.title = T("AC – NOT CONNECTED", "Máy lạnh – MẤT KẾT NỐI"); }
  else if (ac.power) { v.st = "on";  v.title = T("AC – ON", "Máy lạnh – BẬT"); }
  else               { v.st = "off"; v.title = T("AC – OFF", "Máy lạnh – TẮT"); }

  if (!ok) {
    v.big = T("Not connected to the AC", "Chưa kết nối được máy lạnh");
    v.mode = "—"; v.room = "—"; v.freq = "—"; v.upd = "—";
  } else {
    v.big = String(ac.power ? T("ON", "BẬT") : T("OFF", "TẮT")) + " · " + fmtT(ac.setTemp) + " °C";
    v.mode = modeName(ac.mode);
    v.room = fmtT(ac.roomTemp) + " °C";
    if (ex.statusValid) {
      v.freq = String(ex.compFreq) + " Hz";
      v.freq += ex.operating ? T(" (running)", " (đang chạy)") : T(" (idle)", " (nghỉ)");
    } else {
      v.freq = "—";
    }
    v.upd = String((millis() - ac.lastUpdate) / 1000) + T(" s ago", " giây trước");
  }

  if (!ex.errValid)             v.err = "—";
  else if (ex.errCode == 0x80)  v.err = T("Normal", "Bình thường");
  else                          v.err = String("<b class='err'>") + T("Abnormal code 0x", "Mã bất thường 0x") +
                                        hexStr(&ex.errCode, 1) + "</b>";

  v.now = nowStr();

  v.tmr = "";
  if (tOn.en)
    v.tmr += String("⏰ ") + T("ON timer", "Hẹn BẬT") + ": <b>" + fmtEpoch(tOn.at) + "</b> (" + timerOnDesc() + ")<br>";
  if (tOff.en)
    v.tmr += String("⏰ ") + T("OFF timer", "Hẹn TẮT") + ": <b>" + fmtEpoch(tOff.at) + "</b><br>";

  v.note = "";
  if (manualOverride)
    v.note = String("<span class='warn'>") +
             T("Respecting a manual change: remaining temperature slots are skipped.",
               "Đang tôn trọng chỉnh tay: bỏ qua các mốc nhiệt độ còn lại.") +
             "</span> <a href='/clear'>" + T("Resume schedule", "Cho lịch chạy lại") + "</a>";
  else if (sessionApplied)
    v.note = T("Tonight's schedule is running.", "Lịch đêm nay đang chạy.");

  v.lock = lockRemainS();
  return v;
}

// Values never contain double quotes or backslashes, so no JSON escaping is needed
void jsonKV(String &j, const char *k, const String &v) {
  j += "\"";
  j += k;
  j += "\":\"";
  j += v;
  j += "\",";
}

void handleStatus() {
  setLangFromRequest();
  StatusView v = makeStatus();
  String j = "{";
  jsonKV(j, "st", v.st);
  jsonKV(j, "title", v.title);
  jsonKV(j, "big", v.big);
  jsonKV(j, "mode", v.mode);
  jsonKV(j, "room", v.room);
  jsonKV(j, "freq", v.freq);
  jsonKV(j, "err", v.err);
  jsonKV(j, "upd", v.upd);
  jsonKV(j, "now", v.now);
  jsonKV(j, "tmr", v.tmr);
  jsonKV(j, "note", v.note);
  j += "\"lock\":" + String(v.lock) + "}";
  server.send(200, "application/json; charset=utf-8", j);
}

// ------------------------------------------------------------------ web: main page
// Page JavaScript. Expects "var lock, LON, LLK" to be emitted before it.
//  - Refreshes the status card every 15 s via /status (no full page reload)
//  - Counts down the 3-minute power-on lock (compressor protection)
//  - Reloads the 24 h chart image every 5 minutes
static const char JS_APP[] = R"JS(
function g(i){return document.getElementById(i)}
function setLock(){var b=g('bon');if(!b)return;
 if(lock>0){b.disabled=true;b.textContent=LON+' ('+LLK+' '+lock+'s)';}else{b.disabled=false;b.textContent=LON;}}
function upd(){fetch('/status').then(function(r){return r.json()}).then(function(s){
 document.body.className=s.st;document.title=s.title;
 ['big','mode','room','freq','err','upd','now','tmr','note'].forEach(function(k){var e=g(k);if(e)e.innerHTML=s[k];});
 lock=s.lock;setLock();}).catch(function(e){});}
setInterval(function(){if(lock>0){lock--;setLock();}},1000);
setInterval(upd,15000);
setInterval(function(){var c=g('chart');if(c)c.src='/chart.svg?t='+Date.now();},300000);
setLock();
)JS";

void handleRoot() {
  setLangFromRequest();
  StatusView sv = makeStatus();
  beginChunked("text/html; charset=utf-8");
  String h;
  h.reserve(6000);

  h += String("<!DOCTYPE html><html lang='") + T("en", "vi") + "'><head><meta charset='utf-8'>"
       "<meta name='viewport' content='width=device-width,initial-scale=1'><title>";
  h += sv.title;
  h += "</title><style>";
  h += CSS;
  h += "</style></head><body class='" + sv.st + "'>";

  // --- language selector
  h += "<div style='text-align:right;font-size:14px;margin:4px 0'>🌐 ";
  if (uiVi) h += "<a href='/lang?l=en'>English</a> | <b>Tiếng Việt</b>";
  else      h += "<b>English</b> | <a href='/lang?l=vi'>Tiếng Việt</a>";
  h += "</div>";

  // --- 1. Status
  h += String("<div class='c'><div class='t'>") + T("AC status", "Trạng thái máy lạnh") + "</div>";
  h += "<div class='big' id='big'>" + sv.big + "</div><table>";
  h += String("<tr><td>") + T("Mode", "Chế độ") + "</td><td id='mode'>" + sv.mode + "</td></tr>";
  h += String("<tr><td>") + T("Room temperature", "Nhiệt độ phòng") + "</td><td id='room'>" + sv.room + "</td></tr>";
  h += String("<tr><td>") + T("Compressor", "Máy nén") + "</td><td id='freq'>" + sv.freq + "</td></tr>";
  h += String("<tr><td>") + T("Error status", "Trạng thái lỗi") + "</td><td id='err'>" + sv.err + "</td></tr>";
  h += String("<tr><td>") + T("Updated", "Cập nhật") + "</td><td id='upd'>" + sv.upd + "</td></tr></table>";
  h += "<div id='tmr'>" + sv.tmr + "</div><div id='note'>" + sv.note + "</div>";
  h += String("<p class='q'>") + T("ESP time: ", "Giờ ESP: ") + "<span id='now'>" + sv.now + "</span> · " +
       T("auto-refresh every 15 s", "tự cập nhật mỗi 15 giây") + "</p></div>";
  sendPart(h);

  // --- 2. Control (collapsed)
  uint8_t curMode = ac.valid ? ac.mode : 0x03;
  int curT = ac.valid ? (int)ac.setTemp : 26;
  if (curT < 16 || curT > 31) curT = 26;
  h += String("<div class='c'><details><summary><span class='t'>") + T("Control", "Điều khiển") + "</span></summary>";
  h += "<form action='/ctl'><table>";
  h += String("<tr><td>") + T("Mode", "Chế độ") + "</td><td><select name='mode'>";
  modeOpts(h, curMode);
  h += String("</select></td></tr><tr><td>") + T("Temperature", "Nhiệt độ") + "</td><td><select name='t'>";
  tempOpts(h, curT);
  h += String("</select></td></tr><tr><td>") + T("Fan", "Quạt") + "</td><td><select name='fan'>";
  fanOpts(h, ac.fan);
  h += String("</select></td></tr><tr><td>") + T("Vertical vane", "Cánh dọc") + "</td><td><select name='vane'>";
  addOpt(h, 0, "AUTO", ac.vane);
  for (int v = 1; v <= 5; v++) addOpt(h, v, vaneName(v), ac.vane);
  addOpt(h, 7, vaneName(7), ac.vane);
  h += "</select></td></tr></table><div class='btns'>";
  h += String("<button name='do' value='on' id='bon' class='bon' onclick=\"return confirm('") +
       T("Turn the AC on?", "Bật máy lạnh?") + "')\">" + T("On", "Bật") + "</button>";
  h += String("<button name='do' value='apply'>") + T("Apply", "Áp dụng") + "</button>";
  h += String("<button name='do' value='off' class='boff' onclick=\"return confirm('") +
       T("Turn the AC off?", "Tắt máy lạnh?") + "')\">" + T("Off", "Tắt") + "</button>";
  h += String("</div></form><small>") +
       T("On = turn on with the selected settings. Apply = change settings, keep the on/off state. "
         "After the AC turns off, On is locked for 3 minutes to protect the compressor. "
         "Changing the mode turns i-See off; press any button on the remote to turn it back on.",
         "Bật = bật máy với cài đặt đang chọn. Áp dụng = đổi cài đặt, giữ nguyên bật/tắt. "
         "Sau khi máy tắt, nút Bật bị khóa 3 phút để bảo vệ máy nén. "
         "Đổi chế độ sẽ tắt i-See; bấm 1 nút bất kỳ trên remote để bật lại.") + "</small><hr>";
  sendPart(h);

  // One-shot ON / OFF timers
  uint32_t nowE = time(nullptr);
  h += String("<form action='/timer'><b>") + T("ON timer", "Hẹn BẬT") + "</b> (" + T("one-shot", "1 lần") + ")<table>";
  h += "<tr><td><input type='checkbox' name='on_en' value='1'";
  if (tOn.en) h += " checked";
  h += String("> ") + T("Enable", "Bật hẹn") + "</td><td><input type='datetime-local' name='on_dt' value='";
  if (tOn.at > nowE) h += dtValue(tOn.at);
  h += "'></td></tr>";
  h += String("<tr><td>") + T("Mode", "Chế độ") + "</td><td><select name='on_mode'>";
  modeOpts(h, tOn.mode);
  h += String("</select></td></tr><tr><td>") + T("Temperature", "Nhiệt độ") + "</td><td><select name='on_t'>";
  tempOpts(h, tOn.temp);
  h += String("</select></td></tr><tr><td>") + T("Fan", "Quạt") + "</td><td><select name='on_fan'>";
  fanOpts(h, tOn.fan);
  h += "</select></td></tr></table>";
  h += String("<b>") + T("OFF timer", "Hẹn TẮT") + "</b> (" + T("one-shot", "1 lần") + ")<table>"
       "<tr><td><input type='checkbox' name='off_en' value='1'";
  if (tOff.en) h += " checked";
  h += String("> ") + T("Enable", "Bật hẹn") + "</td><td><input type='datetime-local' name='off_dt' value='";
  if (tOff.at > nowE) h += dtValue(tOff.at);
  h += String("'></td></tr></table><button>") + T("Save timers", "Lưu hẹn giờ") + "</button></form>";
  h += String("<small>") +
       T("Timers clear after running. A missed timer still runs if it is at most 15 min late. "
         "If the AC is already on at the ON time, its current settings are kept.",
         "Hẹn tự xóa sau khi chạy. Lỡ hẹn: chạy bù nếu trễ ≤ 15 phút. "
         "Đến giờ hẹn BẬT mà máy đang bật thì giữ nguyên.") + "</small></details></div>";
  sendPart(h);

  // --- 3. 24 h chart
  h += String("<div class='c'><div class='t'>") + T("24-hour chart", "Biểu đồ 24 giờ") +
       "</div><img id='chart' src='/chart.svg' alt='chart'>";
  h += String("<small>") +
       T("5 min per point. Grey: AC off. Dashed: schedule / timer events.",
         "5 phút / điểm. Vùng xám: máy tắt. Vạch đứt: mốc lịch / hẹn giờ đã chạy.") + "</small></div>";
  sendPart(h);

  // --- 4. Night schedule (collapsed, summary in the heading)
  h += String("<div class='c'><details><summary><span class='t'>") + T("Night schedule: ", "Lịch đêm: ") +
       schedSummary() + "</span></summary>";
  h += String("<form action='/save'><table><tr><td>") + T("On", "Bật") + "</td><td>" + T("Time", "Giờ") +
       "</td><td>" + T("Action", "Hành động") + "</td></tr>";
  for (int i = 0; i < NSLOT; i++) {
    String si = String(i);
    h += "<tr><td><input type='checkbox' name='en" + si + "' value='1'";
    if (slots[i].en) h += " checked";
    h += "></td><td><input type='time' name='tm" + si + "' value='" + two(slots[i].h) + ":" + two(slots[i].m) + "'></td>";
    h += "<td><select name='a" + si + "'>";
    addOpt(h, ACT_OFF, actName(ACT_OFF), slots[i].act);
    tempOpts(h, slots[i].act);
    h += "</select></td></tr>";
    if (i % 2 == 1) sendPart(h);
  }
  h += String("</table><button>") + T("Save schedule", "Lưu lịch") + "</button></form>";
  h += String("<small>") +
       T("Temperature slots run only when the AC is ON + COOL and set exactly the slot temperature. "
         "A manual change (remote or web) after the schedule has run skips the remaining temperature slots "
         "(cleared when the AC turns off or at 12:00 noon). A Turn-off slot runs if the AC is ON. "
         "The night schedule never turns the AC on.",
         "Mốc nhiệt độ: chỉ chạy khi máy BẬT + COOL, đặt đúng giá trị của mốc. "
         "Chỉnh tay (remote hoặc web) sau khi lịch đã chạy thì bỏ qua các mốc nhiệt độ còn lại "
         "(tự xóa khi tắt máy hoặc 12:00 trưa). Mốc Tắt máy chạy nếu máy đang BẬT. "
         "Lịch đêm không bao giờ bật máy.") + "</small></details></div>";
  sendPart(h);

  // --- 5. Details
  h += String("<div class='c'><div class='t'>") + T("Details", "Thông tin chi tiết") + "</div><table>";
  if (ac.valid) {
    addRow(h, T("Power", "Nguồn"), ac.power ? T("ON", "BẬT") : T("OFF", "TẮT"));
    addRow(h, T("Mode", "Chế độ"), modeName(ac.mode));
    addRow(h, "i-See", ac.iSee ? T("On", "Bật") : T("Off", "Tắt"));
    addRow(h, T("Set temperature", "Nhiệt độ đặt"), fmtT(ac.setTemp) + " °C");
    addRow(h, T("Fan", "Quạt"), fanName(ac.fan));
    addRow(h, T("Vertical vane", "Cánh dọc"), vaneName(ac.vane));
    addRow(h, T("Room temperature", "Nhiệt độ phòng"), fmtT(ac.roomTemp) + " °C");
  } else {
    addRow(h, T("Air conditioner", "Máy lạnh"), T("Not connected", "Chưa kết nối"));
  }
  if (ex.statusValid) {
    addRow(h, T("Compressor frequency", "Tần số máy nén"), String(ex.compFreq) + " Hz");
    addRow(h, T("Compressor", "Máy nén"), ex.operating ? T("Running", "Đang chạy") : T("Idle", "Nghỉ"));
  }
  addRow(h, T("Error status", "Trạng thái lỗi"), sv.err);
  if (ex.timerValid && ex.timerMode != 0) {
    addRow(h, T("Built-in AC timer", "Hẹn giờ trên máy"), timerModeName(ex.timerMode));
    addRow(h, T("ON (AC timer)", "Hẹn BẬT (máy)"),
           String(ex.onSet) + T(" min (", " phút (") + T("left ", "còn ") + String(ex.onRemain) + ")");
    addRow(h, T("OFF (AC timer)", "Hẹn TẮT (máy)"),
           String(ex.offSet) + T(" min (", " phút (") + T("left ", "còn ") + String(ex.offRemain) + ")");
  }
  h += "</table></div>";
  sendPart(h);

  // --- 6. Log
  h += String("<div class='c'><div class='t'>") + T("Log", "Nhật ký") + "</div><div class='log'>";
  for (int i = 0; i < LOG_N; i++) {
    int k = (logIdx - 1 - i + LOG_N) % LOG_N;
    if (!logEn[k].length()) continue;
    h += fmtTime(logTs[k], true) + "  " + (uiVi ? logVi[k] : logEn[k]) + "\n";
  }
  h += "</div></div>";
  sendPart(h);

  // --- 7. Diagnostics (collapsed)
  h += String("<div class='c'><details><summary><span class='t'>") + T("Diagnostics", "Chẩn đoán") +
       "</span></summary><div class='hex'>";
  for (int i = 0; i < (int)NINFO; i++) {
    h += "<b>0x" + hexStr(&INFO_CODES[i], 1) + "</b>: ";
    if (info[i].t)                h += hexStr(info[i].b, info[i].len) + "(" + String((millis() - info[i].t) / 1000) + "s)";
    else if (info[i].unsupported) h += T("not supported", "không hỗ trợ");
    else                          h += T("not received", "chưa nhận");
    h += "\n";
  }
  h += "</div><p class='q'>Firmware " FW_VERSION " · IP " + WiFi.localIP().toString() +
       " · MAC " + WiFi.macAddress() + " · WiFi " + String((int)WiFi.RSSI()) + " dBm · " +
       T("Uptime ", "Chạy ") + String(millis() / 3600000UL) + T(" h · Free RAM ", " giờ · RAM trống ") +
       String(ESP.getFreeHeap() / 1024) + " KB</p>";
  h += "</details></div>";

  h += "<script>var lock=" + String(sv.lock) + ",LON='" + T("On", "Bật") + "',LLK='" + T("locked", "khóa") + "';";
  h += JS_APP;
  h += "</script></body></html>";
  sendPart(h);
  endChunked();
}

// ------------------------------------------------------------------ web: 24 h chart (SVG)
void handleChart() {
  setLangFromRequest();
  const int W = 460, L = 30, R = 10, PW = W - L - R;
  const int T1 = 22, P1 = 120, T2 = 190, P2 = 80, HT = 300;   // two stacked plots

  beginChunked("image/svg+xml; charset=utf-8");
  String h;
  h.reserve(6000);
  h += "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 " + String(W) + " " + String(HT) +
       "' font-family='sans-serif' font-size='10'><rect width='100%' height='100%' fill='#fff'/>";

  if (!timeValid() || hist.count == 0) {
    h += "<text x='" + String(W / 2) + "' y='60' text-anchor='middle' fill='#888'>" +
         T("No data yet (5 min per point)", "Chưa có dữ liệu (5 phút / điểm)") + "</text></svg>";
    sendPart(h);
    endChunked();
    return;
  }

  uint32_t now = time(nullptr);
  uint32_t t0 = now - 86400;

  // axis ranges
  int lo = 100, hi = -100, fmax = 0;
  for (int i = 0; i < hist.count; i++) {
    const Sample &s = hist.s[(hist.head + HIST_N - hist.count + i) % HIST_N];
    if (s.ts < t0 || !(s.flags & SF_VALID)) continue;
    lo = min(lo, (int)s.room); hi = max(hi, (int)s.room);
    if (s.flags & SF_POWER) { lo = min(lo, (int)s.set); hi = max(hi, (int)s.set); }
    fmax = max(fmax, (int)s.freq);
  }
  if (lo > hi) { lo = 20; hi = 30; }
  lo -= 1; hi += 1;
  if (hi - lo < 4) hi = lo + 4;
  int fm = ((fmax + 9) / 10) * 10;
  if (fm < 60) fm = 60;

  auto X  = [&](uint32_t ts) -> float {
    if (ts < t0) ts = t0;
    if (ts > now) ts = now;
    return L + (float)(ts - t0) * PW / 86400.0f;
  };
  auto Y1 = [&](float v) -> float { return T1 + (hi - v) * P1 / (float)(hi - lo); };
  auto Y2 = [&](float v) -> float { return T2 + (fm - v) * P2 / (float)fm; };

  // grey areas while the AC is off (or not connected)
  bool inRun = false;
  uint32_t rs = 0, re = 0;
  for (int i = 0; i <= hist.count; i++) {
    bool off = false;
    if (i < hist.count) {
      const Sample &s = hist.s[(hist.head + HIST_N - hist.count + i) % HIST_N];
      if (s.ts < t0) continue;
      off = !(s.flags & SF_VALID) || !(s.flags & SF_POWER);
      if (off) {
        if (!inRun) { inRun = true; rs = s.ts; }
        re = s.ts;
      }
    }
    if (!off && inRun) {
      inRun = false;
      float x1 = X(rs > 150 ? rs - 150 : rs), x2 = X(re + 150);
      String w = String(x2 - x1, 1);
      h += "<rect x='" + String(x1, 1) + "' y='" + String(T1) + "' width='" + w + "' height='" + String(P1) + "' fill='#e8e8e8'/>";
      h += "<rect x='" + String(x1, 1) + "' y='" + String(T2) + "' width='" + w + "' height='" + String(P2) + "' fill='#e8e8e8'/>";
    }
  }
  sendPart(h);

  // horizontal grid + Y labels
  int step = (hi - lo) > 8 ? 2 : 1;
  for (int v = lo; v <= hi; v += step) {
    float y = Y1(v);
    h += "<line x1='" + String(L) + "' x2='" + String(L + PW) + "' y1='" + String(y, 1) + "' y2='" + String(y, 1) +
         "' stroke='#eee'/><text x='" + String(L - 3) + "' y='" + String(y + 3, 1) + "' text-anchor='end' fill='#666'>" +
         String(v) + "</text>";
  }
  for (int v = 0; v <= fm; v += fm / 2) {
    float y = Y2(v);
    h += "<line x1='" + String(L) + "' x2='" + String(L + PW) + "' y1='" + String(y, 1) + "' y2='" + String(y, 1) +
         "' stroke='#eee'/><text x='" + String(L - 3) + "' y='" + String(y + 3, 1) + "' text-anchor='end' fill='#666'>" +
         String(v) + "</text>";
  }

  // vertical grid every 3 hours + hour labels
  uint32_t first = ((t0 + TZ_OFFSET) / 10800 + 1) * 10800 - TZ_OFFSET;
  for (uint32_t ts = first; ts <= now; ts += 10800) {
    float x = X(ts);
    int hr = ((ts + TZ_OFFSET) / 3600) % 24;
    String lbl = two(hr) + "h";
    h += "<line x1='" + String(x, 1) + "' x2='" + String(x, 1) + "' y1='" + String(T1) + "' y2='" + String(T1 + P1) + "' stroke='#eee'/>";
    h += "<line x1='" + String(x, 1) + "' x2='" + String(x, 1) + "' y1='" + String(T2) + "' y2='" + String(T2 + P2) + "' stroke='#eee'/>";
    h += "<text x='" + String(x, 1) + "' y='" + String(T1 + P1 + 12) + "' text-anchor='middle' fill='#666'>" + lbl + "</text>";
    h += "<text x='" + String(x, 1) + "' y='" + String(T2 + P2 + 12) + "' text-anchor='middle' fill='#666'>" + lbl + "</text>";
  }
  sendPart(h);

  // event markers (schedule slots / timers)
  for (int i = 0; i < evs.count; i++) {
    const Ev &e = evs.e[(evs.head + EV_N - evs.count + i) % EV_N];
    if (e.ts < t0 || e.ts > now) continue;
    float x = X(e.ts);
    String lbl;
    if (e.code == EV_OFF)     lbl = T("OFF", "TẮT");
    else if (e.code == EV_ON) lbl = T("ON", "BẬT");
    else                      lbl = String(e.code) + "°";
    h += "<line x1='" + String(x, 1) + "' x2='" + String(x, 1) + "' y1='" + String(T1) + "' y2='" + String(T2 + P2) +
         "' stroke='#7b1fa2' stroke-dasharray='3,3'/>";
    h += "<text x='" + String(x, 1) + "' y='" + String(T1 - 3) + "' text-anchor='middle' fill='#7b1fa2'>" + lbl + "</text>";
  }
  sendPart(h);

  // data lines (broken where there is a gap > 10 min)
  String pRoom, pSet, pFreq;
  pRoom.reserve(4000); pSet.reserve(4000); pFreq.reserve(4000);
  uint32_t lr = 0, ls = 0, lf = 0;
  for (int i = 0; i < hist.count; i++) {
    const Sample &s = hist.s[(hist.head + HIST_N - hist.count + i) % HIST_N];
    if (s.ts < t0) continue;
    String xs = String(X(s.ts), 1);
    if (s.flags & SF_VALID) {
      pRoom += (lr && s.ts - lr <= 600) ? "L" : "M";
      pRoom += xs + "," + String(Y1(s.room), 1);
      lr = s.ts;
      pFreq += (lf && s.ts - lf <= 600) ? "L" : "M";
      pFreq += xs + "," + String(Y2(s.freq), 1);
      lf = s.ts;
    } else {
      lr = 0; lf = 0;
    }
    if ((s.flags & SF_VALID) && (s.flags & SF_POWER)) {
      pSet += (ls && s.ts - ls <= 600) ? "L" : "M";
      pSet += xs + "," + String(Y1(s.set), 1);
      ls = s.ts;
    } else {
      ls = 0;
    }
  }
  if (pSet.length())  { h += "<path d='" + pSet  + "' fill='none' stroke='#1565c0' stroke-width='1.5'/>"; sendPart(h); }
  if (pRoom.length()) { h += "<path d='" + pRoom + "' fill='none' stroke='#e65100' stroke-width='1.8'/>"; sendPart(h); }
  if (pFreq.length()) { h += "<path d='" + pFreq + "' fill='none' stroke='#2e7d32' stroke-width='1.5'/>"; sendPart(h); }

  // frames + legend
  h += "<rect x='" + String(L) + "' y='" + String(T1) + "' width='" + String(PW) + "' height='" + String(P1) + "' fill='none' stroke='#bbb'/>";
  h += "<rect x='" + String(L) + "' y='" + String(T2) + "' width='" + String(PW) + "' height='" + String(P2) + "' fill='none' stroke='#bbb'/>";
  h += "<text x='" + String(L) + "' y='10' fill='#333'>°C: <tspan fill='#e65100'>━ " + T("Room", "Phòng") +
       "</tspan> <tspan fill='#1565c0'>━ " + T("Set", "Đặt") + "</tspan></text>";
  h += "<text x='" + String(L) + "' y='" + String(T2 - 6) + "' fill='#333'><tspan fill='#2e7d32'>━ " +
       T("Compressor (Hz)", "Máy nén (Hz)") + "</tspan></text>";
  h += "</svg>";
  sendPart(h);
  endChunked();
}

// ------------------------------------------------------------------ web: command handlers
void redirectHome() {
  server.sendHeader("Location", "/");
  server.send(303);
}

// Language switch: stores the choice in a cookie for one year
void handleLang() {
  String l = server.arg("l") == "vi" ? "vi" : "en";
  server.sendHeader("Set-Cookie", "lang=" + l + "; Path=/; Max-Age=31536000");
  redirectHome();
}

// A web change after the schedule has run counts as a manual change
void markManualFromWeb() {
  if (sessionApplied && !manualOverride) {
    manualOverride = true;
    logOverride();
  }
}

bool validMode(int m) { return m == 1 || m == 2 || m == 3 || m == 7 || m == 8; }
bool validFan(int f)  { return f == 0 || f == 1 || f == 2 || f == 3 || f == 5 || f == 6; }

void handleCtl() {
  setLangFromRequest();
  String act = server.arg("do");
  if (act == "off") {
    if (acPowerOffVerified()) addLog2("Web: AC turned OFF ✔", "Web: TẮT máy ✔");
    else                      addLog2("Web: turn OFF FAILED", "Web: TẮT máy THẤT BẠI");
    redirectHome();
    return;
  }

  int mode = server.arg("mode").toInt();
  int t    = server.arg("t").toInt();
  int fan  = server.arg("fan").toInt();
  int vane = server.arg("vane").toInt();
  bool okVane = (vane >= 0 && vane <= 5) || vane == 7;
  if (!validMode(mode) || t < 16 || t > 31 || !validFan(fan) || !okVane) {
    addLog2("Web: invalid control values", "Web: giá trị điều khiển không hợp lệ");
    redirectHome();
    return;
  }

  bool turnOn = (act == "on");
  if (turnOn && lockRemainS() > 0) {
    unsigned long left = lockRemainS();
    logL([&]() {
      return String(T("Web: power-on locked (compressor protection), ",
                      "Web: Bật bị khóa bảo vệ máy nén, còn ")) + String(left) + T(" s left", " giây");
    });
    redirectHome();
    return;
  }

  auto desc = [&]() -> String {
    return String(modeShort(mode)) + " " + String(t) + " °C, " + T("fan ", "quạt ") + fanName(fan);
  };
  if (acSetFullVerified(turnOn, true, mode, t, fan, vane)) {
    logL([&]() { return String(turnOn ? T("Web: ON ", "Web: BẬT ") : T("Web: apply ", "Web: áp dụng ")) + desc() + " ✔"; });
    markManualFromWeb();
  } else {
    logL([&]() {
      return String(turnOn ? T("Web: ON ", "Web: BẬT ") : T("Web: apply ", "Web: áp dụng ")) + desc() +
             T(" FAILED", " THẤT BẠI");
    });
  }
  redirectHome();
}

void handleTimer() {
  setLangFromRequest();
  if (!timeValid()) {
    addLog2("Timers: ESP has no clock time yet, not saved", "Hẹn giờ: ESP chưa có giờ chuẩn, chưa lưu được");
    redirectHome();
    return;
  }
  uint32_t now = time(nullptr);

  // ON timer
  if (server.hasArg("on_en")) {
    uint32_t at = 0;
    int mode = server.arg("on_mode").toInt();
    int t    = server.arg("on_t").toInt();
    int fan  = server.arg("on_fan").toInt();
    if (!parseDT(server.arg("on_dt"), at) || at <= now) {
      addLog2("ON timer: date/time empty, invalid or in the past -> not saved",
              "Hẹn BẬT: ngày giờ trống, sai hoặc đã qua -> không lưu");
      tOn.en = 0;
    } else if (!validMode(mode) || t < 16 || t > 31 || !validFan(fan)) {
      addLog2("ON timer: invalid settings -> not saved", "Hẹn BẬT: cài đặt không hợp lệ -> không lưu");
      tOn.en = 0;
    } else {
      tOn.en = 1; tOn.at = at;
      tOn.mode = mode; tOn.temp = t; tOn.fan = fan;
      tOnNextTry = 0;
      logL([&]() {
        return String(T("ON timer saved: ", "Lưu hẹn BẬT: ")) + fmtEpoch(at) + ", " + timerOnDesc();
      });
    }
  } else if (tOn.en) {
    tOn.en = 0;
    addLog2("ON timer cancelled", "Hủy hẹn BẬT");
  }

  // OFF timer
  if (server.hasArg("off_en")) {
    uint32_t at = 0;
    if (!parseDT(server.arg("off_dt"), at) || at <= now) {
      addLog2("OFF timer: date/time empty, invalid or in the past -> not saved",
              "Hẹn TẮT: ngày giờ trống, sai hoặc đã qua -> không lưu");
      tOff.en = 0;
    } else {
      tOff.en = 1; tOff.at = at;
      tOffNextTry = 0;
      logL([&]() { return String(T("OFF timer saved: ", "Lưu hẹn TẮT: ")) + fmtEpoch(at); });
    }
  } else if (tOff.en) {
    tOff.en = 0;
    addLog2("OFF timer cancelled", "Hủy hẹn TẮT");
  }

  saveTimers();
  redirectHome();
}

void handleSave() {
  setLangFromRequest();
  for (int i = 0; i < NSLOT; i++) {
    String si = String(i);
    slots[i].en = server.hasArg("en" + si) ? 1 : 0;
    String tm = server.arg("tm" + si);           // "HH:MM"
    int c = tm.indexOf(':');
    if (c > 0) {
      int hh = tm.substring(0, c).toInt();
      int mm = tm.substring(c + 1).toInt();
      if (hh >= 0 && hh < 24 && mm >= 0 && mm < 60) { slots[i].h = hh; slots[i].m = mm; }
    }
    if (server.hasArg("a" + si)) {
      int a = server.arg("a" + si).toInt();
      if (a == ACT_OFF || (a >= 16 && a <= 31)) slots[i].act = a;
    }
    slotLastYday[i] = -1;
  }
  saveSlots();
  logL([&]() { return String(T("Night schedule saved: ", "Lưu lịch đêm: ")) + schedSummary(); });
  redirectHome();
}

void handleClear() {
  setLangFromRequest();
  manualOverride = false;
  addLog2("Schedule resumed (manual-change state cleared)", "Cho lịch chạy lại (bỏ trạng thái chỉnh tay)");
  redirectHome();
}

// ------------------------------------------------------------------ setup / loop
void setup() {
  Serial.begin(115200);
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 2000) delay(10);

  AC.begin(2400, SERIAL_8E1, AC_RX_PIN, AC_TX_PIN);

  prefs.begin("sched2", false);
  loadSlots();
  loadTimers();
  loadHist();
  for (int i = 0; i < NSLOT; i++) slotLastYday[i] = -1;

  WiFi.setHostname(HOSTNAME);
  WiFi.mode(WIFI_STA);
#if CFG_USE_STATIC_IP
  if (!WiFi.config(LOCAL_IP, GATEWAY, SUBNET, DNS1, DNS2))
    Serial.println("Static IP configuration failed");
#endif
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  // Some ESP32-C3 SuperMini boards have a poor antenna and fail to join WiFi.
  // If yours does, uncomment the next line:
  // WiFi.setTxPower(WIFI_POWER_8_5dBm);
  t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000) delay(250);
  Serial.println("MAC: " + WiFi.macAddress());
  if (WiFi.status() == WL_CONNECTED)
    Serial.println("WiFi OK, IP: " + WiFi.localIP().toString());
  else
    Serial.println("WiFi not connected yet, will keep retrying...");
  WiFi.setAutoReconnect(true);

  configTzTime(TZ_INFO, CFG_NTP1, CFG_NTP2);

  ArduinoOTA.setHostname(HOSTNAME);
  ArduinoOTA.setPassword(OTA_PASS);
  ArduinoOTA.onStart([]() { saveHist(); });    // keep the chart across firmware updates
  ArduinoOTA.begin();                           // also starts mDNS "<hostname>.local"
  MDNS.addService("http", "tcp", 80);

  const char *headerKeys[] = {"Cookie"};       // needed to read the language cookie
  server.collectHeaders(headerKeys, 1);
  server.on("/", handleRoot);
  server.on("/status", handleStatus);
  server.on("/chart.svg", handleChart);
  server.on("/lang", handleLang);
  server.on("/ctl", handleCtl);
  server.on("/timer", handleTimer);
  server.on("/save", handleSave);
  server.on("/clear", handleClear);
  server.begin();

  addLog2("Started " FW_VERSION, "Khởi động " FW_VERSION);
}

void loop() {
  ArduinoOTA.handle();
  server.handleClient();

  if (millis() - lastPoll > 15000 || lastPoll == 0) {
    lastPoll = millis();
    pollAC();
  }

  static unsigned long lastCheck = 0;
  if (millis() - lastCheck > 1000) {
    lastCheck = millis();
    checkSchedule();
    checkTimers();
    checkHistory();
  }

  static bool wasConnected = false;
  bool nowConnected = (WiFi.status() == WL_CONNECTED);
  if (nowConnected && !wasConnected) {
    String m = "WiFi OK, IP: " + WiFi.localIP().toString();
    addLog2(m, m);
  }
  wasConnected = nowConnected;
}
