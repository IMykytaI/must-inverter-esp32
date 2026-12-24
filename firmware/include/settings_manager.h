#pragma once
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

struct AppSettings {
    // Network & Security
    char wifiSsid[33]  = "";
    char wifiPass[65]  = "";
    char adminPass[33] = "admin";
    char ntpServer[65] = "pool.ntp.org";

    // Modbus
    uint8_t  slaveId  = 4;
    uint32_t baudRate = 19200;

    // Battery & Tariff
    uint16_t batteryCapacityWh = 5120; // e.g., 51.2V * 100Ah
    uint8_t  reserveSocPct     = 10;   // lower reserve for runtime estimate
    float    tariffDay         = 0.0f; // single tariff (or day rate 07:00-23:00)
    float    tariffNight       = 0.0f; // optional night rate (23:00-07:00); 0 = use tariffDay

    // Telegram (stored now, used by TelegramNotifier in v0.3.0)
    bool    tgEnabled    = false;
    char    tgToken[65]  = "";
    char    tgChatIds[65] = "";
    uint8_t tgLowSoc1    = 20;
    uint8_t tgLowSoc2    = 10;
    uint8_t tgQuietStart = 23;
    uint8_t tgQuietEnd   = 7;
};

class SettingsManager {
public:
    SettingsManager();

    void begin();
    AppSettings get() const;
    bool save(const AppSettings& next);
    void factoryReset();

private:
    mutable SemaphoreHandle_t mutex_;
    AppSettings data_;

    static void applyDefaults(AppSettings& cfg);
    static void sanitize(AppSettings& cfg);
};