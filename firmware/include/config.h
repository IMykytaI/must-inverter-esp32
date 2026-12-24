#pragma once
#include <Arduino.h>

// secrets.h is optional: if absent, the firmware boots into AP setup mode
// with default admin password "admin" so anyone can flash a prebuilt binary.
#if defined(__has_include) && __has_include("secrets.h")
    #include "secrets.h"
    #define MUST_HAS_SECRETS 1
#else
    #define MUST_HAS_SECRETS 0
#endif

namespace Config {
#if MUST_HAS_SECRETS
    constexpr const char* WIFI_SSID = Secrets::WIFI_SSID;
    constexpr const char* WIFI_PASS = Secrets::WIFI_PASS;
    constexpr const char* OTA_PASS  = Secrets::OTA_PASS;
    constexpr const char* AP_PASS   = Secrets::AP_PASS;
#else
    constexpr const char* WIFI_SSID = "";
    constexpr const char* WIFI_PASS = "";
    constexpr const char* OTA_PASS  = "admin";
    constexpr const char* AP_PASS   = "12345678";
#endif

    // --- Network & System ---
    constexpr const char* HOSTNAME                = "must-inverter";
    constexpr const char* AP_SSID                 = "MUST-Inverter-AP";
    constexpr const char* DEFAULT_NTP_SERVER      = "pool.ntp.org";
    constexpr uint16_t    WEB_PORT                = 80;
    constexpr uint32_t    WIFI_CONNECT_TIMEOUT_MS = 15000;
    constexpr uint32_t    WDT_TIMEOUT_SEC         = 15;

    // --- Hardware (ESP32-S3 Super Mini + HW-726) ---
    constexpr int      PIN_RS485_TX          = 4;
    constexpr int      PIN_RS485_RX          = 5;
    constexpr int      PIN_BOOT_BTN          = 0;     // Hold 5s for factory reset
    constexpr uint32_t FACTORY_RESET_HOLD_MS = 5000;

    // --- Modbus Defaults (can be overridden in /settings) ---
    constexpr uint32_t RS485_BAUD        = 19200;
    constexpr uint8_t  MUST_SLAVE_ID     = 0x04;
    constexpr uint32_t MODBUS_TIMEOUT_MS = 500;
    constexpr uint32_t POLL_INTERVAL_MS  = 2000;
}