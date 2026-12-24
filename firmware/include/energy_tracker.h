#pragma once
#include <Arduino.h>
#include "types.h"
#include "settings_manager.h"

struct DailyRecord {
    uint32_t yyyymmdd        = 0;
    float    loadWh          = 0.0f;
    float    gridImportWh    = 0.0f;
    float    gridNightWh     = 0.0f; // 23:00..07:00 portion of gridImportWh
    float    battChargeWh    = 0.0f;
    float    battDischargeWh = 0.0f;
    uint32_t onBatterySec    = 0;
};

struct HistoryPoint {
    uint32_t epochSec  = 0;
    int8_t   soc       = -1;
    uint8_t  onBattery = 0;
    uint16_t loadW     = 0;
    uint16_t gridV10   = 0;
};

struct TrackerSnapshot {
    DailyRecord today;
    bool        timeSynced      = false;
    bool        onBattery       = false;
    uint32_t    modeDurationSec = 0;
    uint32_t    modeSinceEpoch  = 0;
    float       emaBattPowerW   = 0.0f;
    int32_t     estMinutes      = -1;
    int8_t      estDirection    = 0;
    float       todayCost       = 0.0f;
    bool        tariffActive    = false;
};

class EnergyTracker {
public:
    static constexpr uint8_t  MAX_HISTORY_DAYS     = 30;
    static constexpr uint16_t MAX_CHART_POINTS     = 720;
    static constexpr uint32_t CHART_INTERVAL_MS    = 120000;
    static constexpr uint32_t NVS_SAVE_INTERVAL_MS = 900000;

    void begin(const char* ntpServer);
    bool update(const InverterTelemetry& t);
    void resetAll();

    TrackerSnapshot getSnapshot(const AppSettings& cfg) const;
    void copyPersistData(DailyRecord& outToday, DailyRecord* outDays, uint8_t& outCount) const;
    void saveToNvs(const DailyRecord& todayData, const DailyRecord* daysData, uint8_t daysCount);

    void appendHistoryJson(String& out) const;
    void appendStatsJson(String& out, const AppSettings& cfg) const;
    void appendStatsCsv(String& out, const AppSettings& cfg) const;

private:
    static constexpr uint32_t STORAGE_MAGIC_V1 = 0x4D535431; // "MST1"
    static constexpr uint32_t STORAGE_MAGIC_V2 = 0x4D535432; // "MST2"

    struct DailyRecordV1 {
        uint32_t yyyymmdd;
        float    loadWh;
        float    gridImportWh;
        float    battChargeWh;
        float    battDischargeWh;
        uint32_t onBatterySec;
    };

    struct PersistHeader {
        uint32_t magic;
        uint8_t  dayCount;
        uint8_t  reserved[3];
    };

    bool        initialized_    = false;
    uint32_t    lastUpdateMs_   = 0;
    uint32_t    lastSaveMs_     = 0;
    uint32_t    lastChartMs_    = 0;
    float       savedLoadWh_    = 0.0f;
    int8_t      lastSoc_        = -1;

    DailyRecord today_;
    DailyRecord pending_;
    DailyRecord history_[MAX_HISTORY_DAYS];
    uint8_t     historyCount_   = 0;

    bool        modeKnown_      = false;
    bool        onBattery_      = false;
    uint32_t    modeChangedMs_  = 0;
    uint32_t    modeSinceEpoch_ = 0;

    bool        emaInit_        = false;
    float       emaBattW_       = 0.0f;

    HistoryPoint chart_[MAX_CHART_POINTS];
    uint16_t     chartHead_     = 0;
    uint16_t     chartCount_    = 0;

    static bool     isBatteryMode(uint16_t workState);
    static bool     isNightHour(uint32_t epoch);
    static uint32_t currentEpoch();
    static uint32_t epochToYmd(uint32_t epoch);
    static void     formatYmd(uint32_t ymd, char* buf, size_t len);
    static float    calcCost(const DailyRecord& r, const AppSettings& cfg);
    static DailyRecord upgradeV1(const DailyRecordV1& oldRec);

    void archiveDay(const DailyRecord& rec);
    void pushChartPoint(const InverterTelemetry& t, uint32_t epoch, bool onBatt);
};