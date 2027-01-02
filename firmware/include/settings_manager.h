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

struct __attribute__((packed)) AwayPreset
{
    uint16_t loadW; // 0 = disabled (hidden in Telegram bot)
    uint8_t delayMin;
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
    uint16_t fastLoadW = 1500;
    uint8_t fastDelayMin = 1;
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

    static constexpr size_t AWAY_PRESET_COUNT = 4;

    bool awayEnabled = false;
    bool awayAuto = false;         // Smart Away via router presence (/api/presence)
    uint16_t awayMaxLoadW = 450;   // normal threshold while away (W)
    uint8_t awayDelayMin = 10;     // normal continuous duration (min)
    uint16_t awayFastLoadW = 1500; // emergency parallel threshold (W); 0 = disabled
    uint8_t awayFastDelayMin = 1;  // emergency continuous duration (min)
    AwayPreset awayPresets[AWAY_PRESET_COUNT] = {
        {300, 10},
        {450, 10},
        {700, 5},
        {1000, 3}};

    // Outage Schedule (uapowerguardkit/outage-data-ua)
    char outageRegion[20] = "";  // "", "kyiv", "kyiv-region"
    char outageQueue[8] = "1.1"; // "1.1" .. "6.2"
    uint8_t outageWarnMin = 15;  // pre-outage warning (0 = disabled)

    // Localization
    char lang[4] = "uk"; // "uk" or "en"
};

class SettingsManager
{
public:
    SettingsManager();

    void begin();
    AppSettings get() const;
    bool save(const AppSettings &next);
    bool setAway(bool enabled, uint16_t newMaxLoadW = 0, uint8_t newDelayMin = 0);
    void clearAwayOverride();
    AwayRuntimeState updatePresence(bool isHome);
    AwayRuntimeState getAwayState() const;
    void factoryReset();
    static void buildDefaultHostname(char *dst, size_t dstSize);
    static void buildDefaultApSsid(char *dst, size_t dstSize);

private:
    mutable SemaphoreHandle_t mutex_;
    AppSettings data_;

    // RAM-only presence & manual override (0 NVS writes)
    bool presenceKnown_ = false;
    bool presenceHome_ = true;
    uint32_t lastPresenceMs_ = 0;
    AwayOverride awayOverride_ = AwayOverride::None;

    AwayRuntimeState buildAwayStateLocked() const;
    static void applyDefaults(AppSettings &cfg);
    static void sanitize(AppSettings &cfg);
};