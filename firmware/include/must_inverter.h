#pragma once
#include <Arduino.h>
#include <atomic>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include "modbus_client.h"
#include "types.h"
#include "energy_tracker.h"
#include "settings_manager.h"

class MustInverter {
public:
    MustInverter(ModbusRtuClient& client, SettingsManager& settings);

    void begin();
    void pollOnce();
    void setPaused(bool paused);
    void resetStats();

    InverterTelemetry getSnapshot() const;
    TrackerSnapshot   getTrackerSnapshot() const;
    String            buildHistoryJson() const;
    String            buildStatsJson() const;
    String            buildStatsCsv() const;

private:
    ModbusRtuClient& client_;
    SettingsManager& settings_;
    uint8_t slaveId_ = 4;
    mutable SemaphoreHandle_t mutex_;
    InverterTelemetry state_;
    EnergyTracker tracker_;

    std::atomic<bool> paused_{false};
    uint32_t pollCycle_       = 0;
    uint8_t  bmsConsecErrors_ = 0;
    uint8_t  bmsBackoff_      = 0;
    uint8_t  chgBackoff_      = 0;
    uint8_t  faultBackoff_    = 0;
};