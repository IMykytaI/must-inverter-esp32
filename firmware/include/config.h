#pragma once
#include <Arduino.h>

#define MUST_STR_IMPL(x) #x
#define MUST_STR(x) MUST_STR_IMPL(x)

namespace Config
{
    // --- Firmware & Release ---
#ifdef FW_VERSION_RAW
    constexpr const char *VERSION = MUST_STR(FW_VERSION_RAW);
#else
    constexpr const char *VERSION = "0.8.0";
#endif
    constexpr const char *GITHUB_REPO = "IMykytaI/must-inverter-esp32";

    // --- Factory Defaults (configured via AP portal / /settings in NVS) ---
    constexpr const char *WIFI_SSID = "";
    constexpr const char *WIFI_PASS = "";
    constexpr const char *OTA_PASS = "admin";
    constexpr const char *AP_PASS = "12345678";

    // --- Network & System ---
    constexpr const char *HOSTNAME = "must-inverter";
    constexpr const char *AP_SSID = "MUST-Inverter-AP";
    constexpr const char *DEFAULT_NTP_SERVER = "pool.ntp.org";
    constexpr uint16_t WEB_PORT = 80;
    constexpr uint32_t WIFI_CONNECT_TIMEOUT_MS = 15000;
    constexpr uint32_t WDT_TIMEOUT_SEC = 15;

    // --- Hardware (ESP32-S3 Super Mini + HW-726) ---
    constexpr int PIN_RS485_TX = 4;
    constexpr int PIN_RS485_RX = 5;
    constexpr int PIN_BOOT_BTN = 0; // Hold 5s for factory reset
    constexpr uint32_t FACTORY_RESET_HOLD_MS = 5000;

    // --- Modbus Defaults (can be overridden in /settings) ---
    constexpr uint32_t RS485_BAUD = 19200;
    constexpr uint8_t MUST_SLAVE_ID = 0x04;
    constexpr uint32_t MODBUS_TIMEOUT_MS = 500;
    constexpr uint32_t POLL_INTERVAL_MS = 2000;
}