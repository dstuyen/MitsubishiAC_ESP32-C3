/*
  config.example.h – Example configuration for MitsubishiAC.ino
  ---------------------------------------------------------------
  HOW TO USE
    1. Copy this file to "config.h" in the same folder.
    2. Edit config.h with your own WiFi / network settings.
    3. config.h is listed in .gitignore, so your passwords are never committed.

  If config.h does not exist, the firmware falls back to this example file
  (it will compile, but it will not connect to your WiFi).
*/
#pragma once

// ---------------------------------------------------------------- WiFi
// ESP32-C3 supports 2.4 GHz WiFi only (no 5 GHz).
#define CFG_WIFI_SSID   "YOUR_WIFI_SSID"
#define CFG_WIFI_PASS   "YOUR_WIFI_PASSWORD"

// ---------------------------------------------------------------- Device
// Hostname -> web UI also reachable at http://<hostname>.local (mDNS)
// and shown as the network port name in Arduino IDE for OTA upload.
#define CFG_HOSTNAME    "mitsubishi-ac"
// Password required for OTA (WiFi) firmware upload. CHANGE IT.
#define CFG_OTA_PASS    "change-me"

// ---------------------------------------------------------------- Network
// 1 = static IP (recommended, easy to remember), 0 = DHCP (router assigns the IP)
#define CFG_USE_STATIC_IP 1
// Used only when CFG_USE_STATIC_IP = 1.
// Make sure the IP is OUTSIDE your router's DHCP range (or reserved for this device's MAC).
#define CFG_LOCAL_IP    192, 168, 1, 251
#define CFG_GATEWAY     192, 168, 1, 1
#define CFG_SUBNET      255, 255, 255, 0
#define CFG_DNS1        8, 8, 8, 8
#define CFG_DNS2        8, 8, 4, 4

// ---------------------------------------------------------------- Time
// POSIX TZ string and fixed UTC offset in seconds (used for chart labels).
// Default: Vietnam (UTC+7, no daylight saving).
// Note: chart hour labels assume a fixed offset (no DST).
#define CFG_TZ_INFO     "ICT-7"
#define CFG_TZ_OFFSET   25200
#define CFG_NTP1        "pool.ntp.org"
#define CFG_NTP2        "time.google.com"
