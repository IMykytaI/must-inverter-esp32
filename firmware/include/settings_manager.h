#pragma once
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

enum class AwayOverride : uint8_t
{
    None = 0,
    ForceOn = 1,
    ForceOff = 2
};

struct AwayRuntimeState
{
    bool autoEnabled = false;
    bool presenceKnown = false;
    bool presenceHome = true;
    uint32_t lastSeenMs = 0;
    AwayOverride overrideMode = AwayOverride::None;
    bool effectiveAway = false;
    uint16_t maxLoadW = 450;
    uint8_t delayMin = 10;
};

struct AppSettings
{
    // Network & Security
    char wifiSsid[33] = "";
    char wifiPass[65] = "";
    char adminPass[33] = "admin";
    char ntpServer[65] = "pool.ntp.org";
    char hostname[33] = "";

    // Modbus
    uint8_t slaveId = 4;
    uint32_t baudRate = 19200;

    // Battery & Tariff
    uint16_t batteryCapacityWh = 5120; // e.g., 51.2V * 100Ah
    uint8_t reserveSocPct = 10;        // lower reserve for runtime estimate
    float tariffDay = 0.0f;            // single tariff (or day rate 07:00-23:00)
    float tariffNight = 0.0f;          // optional night rate (23:00-07:00); 0 = use tariffDay

    // Telegram & Away Watchdog
    bool tgEnabled = false;
    char tgToken[65] = "";
    char tgChatIds[65] = "";
    uint8_t tgLowSoc1 = 20;
    uint8_t tgLowSoc2 = 10;
    uint8_t tgQuietStart = 23;
    uint8_t tgQuietEnd = 7;

    bool awayEnabled = false;
    bool awayAuto = false;       // Smart Away via router presence (/api/presence)
    uint16_t awayMaxLoadW = 450; // alert if load stays above this while away
    uint8_t awayDelayMin = 10;   // continuous duration before alerting
};

class SettingsManager
{
public:
    SettingsManager();

    void begin();
    AppSettings get() const;
    bool save(const AppSettings &next);
    bool setAway(bool enabled, uint16_t newMaxLoadW = 0);
    void clearAwayOverride();
    AwayRuntimeState updatePresence(bool isHome);
    AwayRuntimeState getAwayState() const;
    void factoryReset();
    static void buildDefaultHostname(char *dst, size_t dstSize);
    static void buildDefaultApSsid(char *dst, size_t dstSize);

private:
    mutable SemaphoreHandle_t mutex_;
    AppSettings data_;

    // RAM-only presence & manual VPN override (0 NVS writes)
    bool presenceKnown_ = false;
    bool presenceHome_ = true;
    uint32_t lastPresenceMs_ = 0;
    AwayOverride awayOverride_ = AwayOverride::None;

    AwayRuntimeState buildAwayStateLocked() const;
    static void applyDefaults(AppSettings &cfg);
    static void sanitize(AppSettings &cfg);
};