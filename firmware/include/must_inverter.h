#pragma once
#include <Arduino.h>
#include <atomic>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include "modbus_client.h"
#include "types.h"
#include "energy_tracker.h"
#include "settings_manager.h"

class MustInverter
{
public:
    MustInverter(ModbusRtuClient &client, SettingsManager &settings);

    void begin();
    void pollOnce();
    void setPaused(bool paused);
    void resetStats();

    InverterTelemetry getSnapshot() const;
    TrackerSnapshot getTrackerSnapshot() const;
    String buildHistoryJson() const;
    String buildStatsJson() const;
    String buildStatsCsv() const;

private:
    enum class CapState : uint8_t
    {
        Unknown = 0,
        Supported = 1,
        Unsupported = 2
    };

    struct BlockCap
    {
        CapState state = CapState::Unknown;
        uint8_t consecErrors = 0;
        uint16_t skipCycles = 0;
    };

    void resetCapabilities();
    bool tryAutoDiscoverStep();
    static bool shouldPollCap(BlockCap &cap);
    static void updateBlockCap(BlockCap &cap, ModbusError err, uint8_t errThreshold, uint16_t backoffCycles);

    ModbusRtuClient &client_;
    SettingsManager &settings_;

    uint8_t slaveId_ = 4;
    uint32_t baudRate_ = 19200;
    uint8_t lastCfgSlaveId_ = 4;
    uint32_t lastCfgBaudRate_ = 19200;

    mutable SemaphoreHandle_t mutex_;
    InverterTelemetry state_;
    EnergyTracker tracker_;

    std::atomic<bool> paused_{false};
    uint32_t pollCycle_ = 0;
    uint8_t consecMainErrs_ = 0;
    uint8_t probeIndex_ = 0;

    uint16_t interFrameGapMs_ = 120;
    uint8_t cleanCycles_ = 0;

    BlockCap battCap_{};
    BlockCap bmsCap_{};
    BlockCap chgCap_{};
    BlockCap faultCap_{};
};