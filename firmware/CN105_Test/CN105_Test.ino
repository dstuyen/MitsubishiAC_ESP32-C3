/*
  CN105_Test.ino – Wiring test between an ESP32-C3 and a Mitsubishi AC (CN105 port)
  ---------------------------------------------------------------------------------
  Author : Dao Son Tuyen (dstuyen) – License: MIT

  Use this BEFORE flashing the main firmware to verify the RX/TX wiring.
  This sketch is READ-ONLY: it never sends a control command to the AC.

  Wiring:
    CN105 pin 4 (AC TX) -> HV2 -> LV2 -> GPIO6 (ESP RX)
    CN105 pin 5 (AC RX) <- HV1 <- LV1 <- GPIO7 (ESP TX)
  CN105 UART: 2400 baud, 8 data bits, EVEN parity, 1 stop bit (8E1)

  Arduino IDE (core "esp32 by Espressif"):
    Board            : ESP32C3 Dev Module
    USB CDC On Boot  : Enabled   (required, otherwise Serial Monitor stays empty)
    Serial Monitor   : 115200 baud, "Newline" or "No line ending"

  Serial Monitor commands:
    l (letter L) or 1 : Loopback test (JST plug NOT in the AC, pins 4 and 5 of the plug shorted)
    c : Send CONNECT to the AC
    s : Read settings (power, mode, set temperature, fan, vane)
    r : Read room temperature
    a : Toggle auto mode (connect, then read every 3 seconds)
    h : Show menu

  SAFETY: while USB is plugged in, the 5V wire from CN105 pin 3 must NOT be connected to the
  ESP 5V pin at the same time (two 5V sources fighting). See README.
*/

#include <Arduino.h>

#define AC_RX_PIN 6      // GPIO6 <- LV2
#define AC_TX_PIN 7      // GPIO7 -> LV1
#define AC_BAUD   2400

HardwareSerial AC(1);    // UART1

const uint8_t PKT_CONNECT[] = {0xFC, 0x5A, 0x01, 0x30, 0x02, 0xCA, 0x01, 0xA8};

bool connectedAC = false;
bool autoMode    = false;
unsigned long lastPoll = 0;
uint8_t pollStep = 0;

// ---------------------------------------------------------------- helpers
uint8_t checksum(const uint8_t *b, size_t len) {
  uint16_t sum = 0;
  for (size_t i = 0; i < len; i++) sum += b[i];
  return (0xFC - sum) & 0xFF;
}

void printHex(const char *prefix, const uint8_t *b, size_t len) {
  Serial.print(prefix);
  for (size_t i = 0; i < len; i++) Serial.printf("%02X ", b[i]);
  Serial.println();
}

void flushRx() {
  while (AC.available()) AC.read();
}

void sendPacket(const uint8_t *b, size_t len) {
  flushRx();
  AC.write(b, len);
  AC.flush();
  printHex("TX >> ", b, len);
}

void sendInfoRequest(uint8_t code) {
  uint8_t p[22] = {0};
  p[0] = 0xFC; p[1] = 0x42; p[2] = 0x01; p[3] = 0x30; p[4] = 0x10;
  p[5] = code;                 // 0x02 = settings, 0x03 = room temperature
  p[21] = checksum(p, 21);
  sendPacket(p, 22);
}

// Reads one packet: FC | type | 01 30 | len | data[len] | checksum
// Returns byte count, 0 = timeout, -1 = error
int readPacket(uint8_t *buf, size_t maxLen, uint32_t timeoutMs) {
  uint32_t t0 = millis();
  size_t idx = 0, need = 0;
  while (millis() - t0 < timeoutMs) {
    if (!AC.available()) { delay(1); continue; }
    uint8_t c = AC.read();
    if (idx == 0 && c != 0xFC) {
      Serial.printf("   (stray byte, not a packet start: %02X)\n", c);
      continue;
    }
    buf[idx++] = c;
    if (idx == 5) {
      need = 5 + buf[4] + 1;
      if (need > maxLen) {
        printHex("   Error: abnormal packet length: ", buf, idx);
        return -1;
      }
    }
    if (need && idx >= need) return idx;
  }
  if (idx > 0) printHex("RX (incomplete packet) << ", buf, idx);
  return 0;
}

// ---------------------------------------------------------------- decoding
const char *modeName(uint8_t m) {
  if (m > 0x08) m -= 0x08;     // strip the i-See flag
  switch (m) {
    case 0x01: return "HEAT";
    case 0x02: return "DRY";
    case 0x03: return "COOL";
    case 0x07: return "FAN";
    case 0x08: return "AUTO";
    default:   return "unknown";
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
    default: return "unknown";
  }
}

void decode(const uint8_t *p, int len) {
  printHex("RX << ", p, len);
  uint8_t cs = checksum(p, len - 1);
  if (cs != p[len - 1]) {
    Serial.printf("   BAD CHECKSUM: computed %02X, received %02X -> noise or wrong UART settings\n",
                  cs, p[len - 1]);
    return;
  }
  const uint8_t *d = p + 5;
  switch (p[1]) {
    case 0x7A:
      connectedAC = true;
      Serial.println("   => CONNECTED: the AC answered CONNECT. TX/RX wiring is CORRECT.");
      break;

    case 0x62:
      if (d[0] == 0x02) {
        float tSet = (d[11] != 0) ? (d[11] - 128) / 2.0f : (float)(31 - d[5]);
        Serial.println("   => CURRENT SETTINGS:");
        Serial.printf("      Power      : %s\n", d[3] ? "ON" : "OFF");
        Serial.printf("      Mode       : %s\n", modeName(d[4]));
        Serial.printf("      Set temp   : %.1f C\n", tSet);
        Serial.printf("      Fan        : %s\n", fanName(d[6]));
        if (d[7] == 0)      Serial.println("      Vane       : AUTO");
        else if (d[7] == 7) Serial.println("      Vane       : SWING");
        else                Serial.printf("      Vane       : %d\n", d[7]);
      } else if (d[0] == 0x03) {
        float tRoom = (d[6] != 0) ? (d[6] - 128) / 2.0f : (float)(d[3] + 10);
        Serial.printf("   => ROOM TEMPERATURE: %.1f C\n", tRoom);
      } else {
        Serial.printf("   Info packet type %02X (not decoded in this test)\n", d[0]);
      }
      break;

    case 0x5A:
    case 0x42:
      Serial.println("   !! Received the packet the ESP just sent -> TX is looping back to RX"
                     " (pins 4-5 still shorted, or wires touching).");
      break;

    default:
      Serial.printf("   Packet type %02X (not decoded in this test)\n", p[1]);
  }
}

void waitAndDecode(uint32_t timeoutMs = 800) {
  uint8_t buf[64];
  int n = readPacket(buf, sizeof(buf), timeoutMs);
  if (n > 0) decode(buf, n);
  else if (n == 0) Serial.println("   (no response)");
}

// ---------------------------------------------------------------- loopback
void loopbackTest() {
  Serial.println("\n--- LOOPBACK TEST ---");
  Serial.println("Requires: JST plug NOT connected to the AC, pin 4 shorted to pin 5 on the plug.");
  const uint8_t test[] = {0x55, 0xAA, 0x01, 0xFE, 0x5A, 0xA5, 0x00, 0xFF};
  uint8_t got[16];
  size_t n = 0;
  flushRx();
  AC.write(test, sizeof(test));
  AC.flush();
  uint32_t t0 = millis();
  while (millis() - t0 < 300 && n < sizeof(test)) {
    if (AC.available()) got[n++] = AC.read();
  }
  printHex("Sent    : ", test, sizeof(test));
  printHex("Received: ", got, n);
  if (n == sizeof(test) && memcmp(test, got, n) == 0) {
    Serial.println("=> PASS: GPIO7 -> LV1 -> HV1 -> plug -> HV2 -> LV2 -> GPIO6 path is OK.");
  } else if (n == 0) {
    Serial.println("=> FAIL: nothing received. Check: the short on the plug, HV has 5V, LV has 3.3V,"
                   " common GND, correct HV1/HV2 channels.");
  } else {
    Serial.println("=> FAIL: data corrupted. Check level shifter HV/LV supply and solder joints.");
  }
}

// ---------------------------------------------------------------- menu
void printMenu() {
  Serial.println("\n===== CN105 TEST – ESP32-C3 =====");
  Serial.printf("UART1: RX=GPIO%d, TX=GPIO%d, %d baud 8E1\n", AC_RX_PIN, AC_TX_PIN, AC_BAUD);
  Serial.println("l (letter L) or 1: Loopback | c: Connect | s: Settings | r: Room temperature");
  Serial.println("a: Toggle auto mode | h: Menu");
  Serial.printf("Auto: %s | Connected: %s\n", autoMode ? "ON" : "OFF", connectedAC ? "YES" : "NO");
}

void setup() {
  Serial.begin(115200);
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 3000) delay(10);
  AC.begin(AC_BAUD, SERIAL_8E1, AC_RX_PIN, AC_TX_PIN);
  delay(200);
  printMenu();
}

void loop() {
  if (Serial.available()) {
    char c = tolower(Serial.read());
    switch (c) {
      case 'l':
      case '1': autoMode = false; loopbackTest(); break;
      case 'c': Serial.println("\n--- CONNECT ---"); sendPacket(PKT_CONNECT, sizeof(PKT_CONNECT)); waitAndDecode(); break;
      case 's': Serial.println("\n--- READ SETTINGS ---"); sendInfoRequest(0x02); waitAndDecode(); break;
      case 'r': Serial.println("\n--- READ ROOM TEMPERATURE ---"); sendInfoRequest(0x03); waitAndDecode(); break;
      case 'a': autoMode = !autoMode; Serial.printf("\nAuto: %s\n", autoMode ? "ON" : "OFF"); break;
      case 'h': printMenu(); break;
      case '\r': case '\n': case ' ': break;
      default: Serial.printf("\nInvalid command '%c'. Type h for the menu.\n", c); break;
    }
  }

  if (autoMode && millis() - lastPoll > 3000) {
    lastPoll = millis();
    if (!connectedAC) {
      Serial.println("\n[auto] CONNECT");
      sendPacket(PKT_CONNECT, sizeof(PKT_CONNECT));
    } else if (pollStep++ % 2 == 0) {
      Serial.println("\n[auto] Read settings");
      sendInfoRequest(0x02);
    } else {
      Serial.println("\n[auto] Read room temperature");
      sendInfoRequest(0x03);
    }
    waitAndDecode();
  }
}
