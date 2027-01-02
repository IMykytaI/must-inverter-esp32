#pragma once
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include "settings_manager.h"

struct OutageSummary
{
    bool enabled = false;
    bool valid = false;
    bool scheduledOffNow = false;
    uint32_t nextEventEpoch = 0;    // Next power-ON (if currently off) or next outage START (if currently on)
    uint32_t nextEventEndEpoch = 0; // End of next outage block (if currently on)
    uint32_t lastFetchEpoch = 0;
    char region[20] = "";
    char queue[8] = "";
    char lastError[48] = "";
};

class OutageSchedule
{
public:
    OutageSchedule();

    // Must be called sequentially from TelegramBot task (never concurrently with another TLS socket)
    void pollIfDue(const AppSettings &cfg);
    void forceRefresh();

    String buildScheduleText(const AppSettings &cfg) const;
    String buildScheduleText(const AppSettings &cfg, uint8_t langId) const;
    String buildScheduleJson(const AppSettings &cfg) const;

    OutageSummary getSummary(const AppSettings &cfg) const;

private:
    static constexpr uint32_t FETCH_INTERVAL_MS = 1200000UL; // 20 min
    static constexpr uint32_t RETRY_INTERVAL_MS = 180000UL;  // 3 min on error
    static constexpr size_t TOTAL_SLOTS = 96;                // 48 half-hours * 2 days

    mutable SemaphoreHandle_t mutex_;
    bool forceRefresh_ = false;
    uint32_t lastAttemptMs_ = 0;
    bool lastOk_ = false;

    char fetchedRegion_[20] = "";
    char fetchedQueue_[8] = "";
    uint32_t baseEpoch_ = 0;
    uint32_t lastFetchEpoch_ = 0;
    bool hasData_ = false;
    bool hasTomorrow_ = false;
    static String formatDayIntervals(const uint8_t *slots48, uint8_t langId);
    uint8_t offSlots_[TOTAL_SLOTS] = {}; // 1 = scheduled off, 0 = on
    char lastError_[48] = "";

    bool fetchFromGithub(const char *region, const char *queue);
};