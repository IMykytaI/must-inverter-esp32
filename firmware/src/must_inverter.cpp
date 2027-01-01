#include "must_inverter.h"
#include "config.h"

namespace
{
    struct ModbusProfile
    {
        uint32_t baud;
        uint8_t slaveId;
    };

    constexpr ModbusProfile PROBE_PROFILES[] = {
        {19200, 4}, // MUST PV1800 / PV18-3224 VPM II / PV18-6248 ECO
        {9600, 1},  // Older MUST / PH1800 / alternative default
        {9600, 4},
        {19200, 1},
        {19200, 2},
        {19200, 3},
        {9600, 2},
        {9600, 3},
    };
    constexpr size_t PROBE_PROFILE_COUNT = sizeof(PROBE_PROFILES) / sizeof(PROBE_PROFILES[0]);
    constexpr uint8_t DISCOVERY_TRIGGER_ERRS = 5;
    constexpr uint32_t PROBE_TIMEOUT_MS = 350;

    constexpr uint16_t MIN_INTERFRAME_MS = 60;
    constexpr uint16_t DEFAULT_INTERFRAME_MS = 120;
    constexpr uint16_t MAX_INTERFRAME_MS = 350;
    constexpr uint8_t CLEAN_CYCLES_TO_SPEED = 15;

    constexpr uint8_t BATT_ERR_THRESHOLD = 5;
    constexpr uint8_t BMS_ERR_THRESHOLD = 5;
    constexpr uint8_t OPT_ERR_THRESHOLD = 3;

    constexpr uint16_t BATT_BACKOFF_CYCLES = 150;  // ~5 хв (щоциклу)
    constexpr uint16_t BMS_BACKOFF_CYCLES = 150;   // ~5 хв (щоциклу)
    constexpr uint16_t CHG_BACKOFF_CYCLES = 150;   // ~15 хв (кожен 3-й цикл)
    constexpr uint16_t FAULT_BACKOFF_CYCLES = 150; // ~15 хв (кожен 3-й цикл)
    constexpr uint32_t BMS_STALE_TIMEOUT_MS = 15000;
}

MustInverter::MustInverter(ModbusRtuClient &client, SettingsManager &settings)
    : client_(client), settings_(settings)
{
    mutex_ = xSemaphoreCreateMutex();
}

void MustInverter::begin()
{
    const AppSettings cfg = settings_.get();
    slaveId_ = lastCfgSlaveId_ = cfg.slaveId;
    baudRate_ = lastCfgBaudRate_ = cfg.baudRate;
    interFrameGapMs_ = DEFAULT_INTERFRAME_MS;
    resetCapabilities();

    if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(500)) == pdTRUE)
    {
        tracker_.begin(cfg.ntpServer);
        xSemaphoreGive(mutex_);
    }
}

void MustInverter::resetCapabilities()
{
    battCap_ = BlockCap{};
    bmsCap_ = BlockCap{};
    chgCap_ = BlockCap{};
    faultCap_ = BlockCap{};
}

bool MustInverter::shouldPollCap(BlockCap &cap)
{
    if (cap.skipCycles > 0)
    {
        --cap.skipCycles;
        return false;
    }
    return true;
}

void MustInverter::updateBlockCap(BlockCap &cap, ModbusError err, uint8_t errThreshold, uint16_t backoffCycles)
{
    if (err == ModbusError::Ok)
    {
        cap.state = CapState::Supported;
        cap.consecErrors = 0;
        cap.skipCycles = 0;
    }
    else if (err == ModbusError::Exception)
    {
        cap.state = CapState::Unsupported;
        cap.consecErrors = 0;
        cap.skipCycles = backoffCycles;
    }
    else if (++cap.consecErrors >= errThreshold)
    {
        cap.state = CapState::Unsupported;
        cap.consecErrors = 0;
        cap.skipCycles = backoffCycles;
    }
}

bool MustInverter::tryAutoDiscoverStep()
{
    if (paused_.load())
    {
        return false;
    }

    // Обираємо наступний профіль, пропускаючи поточний (він щойно не відповів)
    ModbusProfile cand{};
    bool picked = false;
    for (size_t i = 0; i < PROBE_PROFILE_COUNT; ++i)
    {
        const ModbusProfile &p = PROBE_PROFILES[probeIndex_];
        probeIndex_ = static_cast<uint8_t>((probeIndex_ + 1) % PROBE_PROFILE_COUNT);
        if (p.baud == baudRate_ && p.slaveId == slaveId_)
        {
            continue;
        }
        cand = p;
        picked = true;
        break;
    }
    if (!picked)
    {
        return false;
    }

    uint16_t probeRegs[3] = {0};
    client_.setBaudRate(cand.baud);

    const ModbusError first = client_.readHoldingRegisters(
        cand.slaveId, InverterTelemetry::MAIN_START, 3, probeRegs, PROBE_TIMEOUT_MS);

    if (first == ModbusError::Ok && !paused_.load())
    {
        vTaskDelay(pdMS_TO_TICKS(interFrameGapMs_));
        const ModbusError confirm = client_.readHoldingRegisters(
            cand.slaveId, InverterTelemetry::MAIN_START, 3, probeRegs, PROBE_TIMEOUT_MS);

        if (confirm == ModbusError::Ok)
        {
            slaveId_ = cand.slaveId;
            baudRate_ = cand.baud;
            consecMainErrs_ = 0;
            interFrameGapMs_ = DEFAULT_INTERFRAME_MS;
            cleanCycles_ = 0;
            resetCapabilities();

            AppSettings next = settings_.get();
            next.slaveId = slaveId_;
            next.baudRate = baudRate_;
            lastCfgSlaveId_ = slaveId_;
            lastCfgBaudRate_ = baudRate_;
            settings_.save(next);

            Serial.printf("[Modbus] Auto-discovery locked: %lu baud, Slave ID %u\n",
                          static_cast<unsigned long>(baudRate_), slaveId_);
            return true;
        }
    }

    // Повертаємо поточний baud, доки не знайдено підтверджений профіль
    client_.setBaudRate(baudRate_);
    return false;
}

void MustInverter::setPaused(bool paused)
{
    paused_.store(paused);
}

void MustInverter::resetStats()
{
    if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(500)) == pdTRUE)
    {
        tracker_.resetAll();
        xSemaphoreGive(mutex_);
    }
}

void MustInverter::pollOnce()
{
    if (paused_.load())
    {
        return;
    }

    // Синхронізація з ручними змінами в /settings без перезавантаження
    const AppSettings cfg = settings_.get();
    if (cfg.slaveId != lastCfgSlaveId_ || cfg.baudRate != lastCfgBaudRate_)
    {
        slaveId_ = lastCfgSlaveId_ = cfg.slaveId;
        baudRate_ = lastCfgBaudRate_ = cfg.baudRate;
        client_.setBaudRate(baudRate_);
        consecMainErrs_ = 0;
        probeIndex_ = 0;
        interFrameGapMs_ = DEFAULT_INTERFRAME_MS;
        cleanCycles_ = 0;
        resetCapabilities();
        Serial.printf("[Modbus] Applied settings: %lu baud, Slave ID %u\n",
                      static_cast<unsigned long>(baudRate_), slaveId_);
    }

    ++pollCycle_;

    uint16_t mainRegs[InverterTelemetry::MAIN_COUNT] = {0};
    uint16_t battRegs[InverterTelemetry::BATT_COUNT] = {0};
    uint16_t bmsRegs[InverterTelemetry::BMS_COUNT] = {0};
    uint16_t chgRegs[InverterTelemetry::CHG_COUNT] = {0};
    uint16_t faultRegs[InverterTelemetry::FAULT_COUNT] = {0};

    uint8_t excCode = 0;
    char rxHex[64] = {0};

    ModbusError err = client_.readHoldingRegisters(
        slaveId_,
        InverterTelemetry::MAIN_START,
        InverterTelemetry::MAIN_COUNT,
        mainRegs,
        Config::MODBUS_TIMEOUT_MS,
        &excCode,
        rxHex,
        sizeof(rxHex));

    ModbusError battErr = ModbusError::Timeout;
    ModbusError bmsErr = ModbusError::Timeout;
    ModbusError chgErr = ModbusError::Timeout;
    ModbusError faultErr = ModbusError::Timeout;

    bool battPolled = false;
    bool bmsPolled = false;
    bool chgPolled = false;
    bool faultPolled = false;
    bool supportedBlockFailed = false;

    if (err == ModbusError::Ok && !paused_.load())
    {
        consecMainErrs_ = 0;

        // 1. Battery power/current block
        if (shouldPollCap(battCap_))
        {
            vTaskDelay(pdMS_TO_TICKS(interFrameGapMs_));
            battPolled = true;
            const bool wasSupported = (battCap_.state == CapState::Supported);
            battErr = client_.readHoldingRegisters(
                slaveId_,
                InverterTelemetry::BATT_START,
                InverterTelemetry::BATT_COUNT,
                battRegs,
                Config::MODBUS_TIMEOUT_MS);
            if (wasSupported && battErr != ModbusError::Ok && battErr != ModbusError::Exception)
            {
                supportedBlockFailed = true;
            }
            updateBlockCap(battCap_, battErr, BATT_ERR_THRESHOLD, BATT_BACKOFF_CYCLES);
        }

        // 2. BMS SOC/SOH block
        if (!paused_.load() && shouldPollCap(bmsCap_))
        {
            vTaskDelay(pdMS_TO_TICKS(interFrameGapMs_));
            bmsPolled = true;
            const bool wasSupported = (bmsCap_.state == CapState::Supported);
            bmsErr = client_.readHoldingRegisters(
                slaveId_,
                InverterTelemetry::BMS_START,
                InverterTelemetry::BMS_COUNT,
                bmsRegs,
                Config::MODBUS_TIMEOUT_MS);
            if (wasSupported && bmsErr != ModbusError::Ok && bmsErr != ModbusError::Exception)
            {
                supportedBlockFailed = true;
            }
            updateBlockCap(bmsCap_, bmsErr, BMS_ERR_THRESHOLD, BMS_BACKOFF_CYCLES);
        }

        // 3. Charger temps block (кожен 3-й цикл)
        if (!paused_.load() && (pollCycle_ == 1 || (pollCycle_ % 3) == 0) && shouldPollCap(chgCap_))
        {
            vTaskDelay(pdMS_TO_TICKS(interFrameGapMs_));
            chgPolled = true;
            const bool wasSupported = (chgCap_.state == CapState::Supported);
            chgErr = client_.readHoldingRegisters(
                slaveId_,
                InverterTelemetry::CHG_START,
                InverterTelemetry::CHG_COUNT,
                chgRegs,
                Config::MODBUS_TIMEOUT_MS);
            if (wasSupported && chgErr != ModbusError::Ok && chgErr != ModbusError::Exception)
            {
                supportedBlockFailed = true;
            }
            updateBlockCap(chgCap_, chgErr, OPT_ERR_THRESHOLD, CHG_BACKOFF_CYCLES);
        }

        // 4. Faults / Warnings block (кожен 3-й цикл зі зсувом)
        if (!paused_.load() && (pollCycle_ == 1 || (pollCycle_ % 3) == 1) && shouldPollCap(faultCap_))
        {
            vTaskDelay(pdMS_TO_TICKS(interFrameGapMs_));
            faultPolled = true;
            const bool wasSupported = (faultCap_.state == CapState::Supported);
            faultErr = client_.readHoldingRegisters(
                slaveId_,
                InverterTelemetry::FAULT_START,
                InverterTelemetry::FAULT_COUNT,
                faultRegs,
                Config::MODBUS_TIMEOUT_MS);
            if (wasSupported && faultErr != ModbusError::Ok && faultErr != ModbusError::Exception)
            {
                supportedBlockFailed = true;
            }
            updateBlockCap(faultCap_, faultErr, OPT_ERR_THRESHOLD, FAULT_BACKOFF_CYCLES);
        }

        // AIMD адаптація міжфреймової паузи
        if (supportedBlockFailed)
        {
            cleanCycles_ = 0;
            interFrameGapMs_ = (interFrameGapMs_ + 40 <= MAX_INTERFRAME_MS)
                                   ? static_cast<uint16_t>(interFrameGapMs_ + 40)
                                   : MAX_INTERFRAME_MS;
        }
        else if (++cleanCycles_ >= CLEAN_CYCLES_TO_SPEED)
        {
            cleanCycles_ = 0;
            if (interFrameGapMs_ > MIN_INTERFRAME_MS)
            {
                interFrameGapMs_ = (interFrameGapMs_ > MIN_INTERFRAME_MS + 10)
                                       ? static_cast<uint16_t>(interFrameGapMs_ - 10)
                                       : MIN_INTERFRAME_MS;
            }
        }
    }
    else if (err != ModbusError::Ok)
    {
        if (consecMainErrs_ < 255)
        {
            ++consecMainErrs_;
        }
        cleanCycles_ = 0;
        if (interFrameGapMs_ + 40 <= MAX_INTERFRAME_MS)
        {
            interFrameGapMs_ = static_cast<uint16_t>(interFrameGapMs_ + 40);
        }
    }

    uint8_t persistFlags = 0;
    DailyRecord saveToday{};
    DailyRecord saveDays[EnergyTracker::MAX_HISTORY_DAYS];
    uint8_t saveDaysCount = 0;
    MonthlyRecord saveMonths[EnergyTracker::MAX_HISTORY_MONTHS];
    uint8_t saveMonthsCount = 0;
    PersistedModeState saveMode{};

    if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(100)) == pdTRUE)
    {
        const uint32_t nowMs = millis();

        state_.lastError = err;
        state_.lastExceptionCode = excCode;
        strlcpy(state_.lastRxHex, rxHex, sizeof(state_.lastRxHex));

        if (err == ModbusError::Ok)
        {
            memcpy(state_.rawMain, mainRegs, sizeof(mainRegs));

            state_.workState = mainRegs[0];                               // 25201
            state_.batteryVoltage = mainRegs[4] * 0.1f;                   // 25205
            state_.inverterVoltage = mainRegs[5] * 0.1f;                  // 25206
            state_.gridVoltage = mainRegs[6] * 0.1f;                      // 25207
            state_.busVoltage = mainRegs[7] * 0.1f;                       // 25208
            state_.inverterCurrent = mainRegs[9] * 0.1f;                  // 25210
            state_.gridCurrent = mainRegs[10] * 0.1f;                     // 25211
            state_.inverterPowerW = static_cast<int16_t>(mainRegs[12]);   // 25213
            state_.gridPowerW = static_cast<int16_t>(mainRegs[13]);       // 25214
            state_.loadPowerW = static_cast<int16_t>(mainRegs[14]);       // 25215
            state_.loadPercent = mainRegs[15];                            // 25216
            state_.acRadiatorTempC = static_cast<int16_t>(mainRegs[32]);  // 25233
            state_.transformerTempC = static_cast<int16_t>(mainRegs[33]); // 25234
            state_.dcRadiatorTempC = static_cast<int16_t>(mainRegs[34]);  // 25235

            if (battPolled && battErr == ModbusError::Ok)
            {
                memcpy(state_.rawBatt, battRegs, sizeof(battRegs));
                const int32_t normP = -static_cast<int32_t>(static_cast<int16_t>(battRegs[0]));
                const int32_t normI = -static_cast<int32_t>(static_cast<int16_t>(battRegs[1]));
                state_.batteryPowerW = static_cast<int16_t>(constrain(normP, -32767, 32767));
                state_.batteryCurrentRaw = static_cast<int16_t>(constrain(normI, -32767, 32767));
            }

            if (bmsPolled && bmsErr == ModbusError::Ok)
            {
                memcpy(state_.rawBms, bmsRegs, sizeof(bmsRegs));
                if (bmsRegs[0] <= 100)
                {
                    state_.bmsSoc = static_cast<int16_t>(bmsRegs[0]);
                    state_.bmsSoh = (bmsRegs[1] <= 100) ? static_cast<int16_t>(bmsRegs[1]) : -1;
                    state_.bmsValid = true;
                    state_.lastBmsSuccessMs = nowMs;
                }
            }
            else if (state_.bmsValid && (nowMs - state_.lastBmsSuccessMs) > BMS_STALE_TIMEOUT_MS)
            {
                state_.bmsValid = false;
                state_.bmsSoc = -1;
                state_.bmsSoh = -1;
            }

            if (chgPolled && chgErr == ModbusError::Ok)
            {
                memcpy(state_.rawChg, chgRegs, sizeof(chgRegs));
                state_.chgRadiatorTempC = static_cast<int16_t>(chgRegs[0]);
                state_.chgExternalTempC = static_cast<int16_t>(chgRegs[1]);
                state_.chgTempValid = true;
            }

            if (faultPolled && faultErr == ModbusError::Ok)
            {
                memcpy(state_.rawFault, faultRegs, sizeof(faultRegs));
                state_.errorMask[0] = faultRegs[0];
                state_.errorMask[1] = faultRegs[1];
                state_.errorMask[2] = faultRegs[2];
                state_.warningMask[0] = faultRegs[4];
                state_.warningMask[1] = faultRegs[5];
                state_.faultValid = true;
            }

            state_.valid = true;
            state_.lastSuccessMs = nowMs;
            state_.okCount++;

            persistFlags = tracker_.update(state_);
            if (persistFlags != 0)
            {
                tracker_.copyPersistData(saveToday, saveDays, saveDaysCount, saveMonths, saveMonthsCount, saveMode);
            }
        }
        else
        {
            state_.errCount++;
            if ((nowMs - state_.lastSuccessMs) > 10000)
            {
                state_.valid = false;
            }
        }
        xSemaphoreGive(mutex_);
    }

    if (persistFlags != 0 && !paused_.load())
    {
        tracker_.saveToNvs(persistFlags, saveToday, saveDays, saveDaysCount, saveMonths, saveMonthsCount, saveMode);
    }

    // Якщо основний профіль мовчить >= 5 циклів поспіль — робимо 1 крок автопошуку
    if (err != ModbusError::Ok && consecMainErrs_ >= DISCOVERY_TRIGGER_ERRS && !paused_.load())
    {
        tryAutoDiscoverStep();
    }
}

InverterTelemetry MustInverter::getSnapshot() const
{
    InverterTelemetry copy;
    if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(100)) == pdTRUE)
    {
        copy = state_;
        xSemaphoreGive(mutex_);
    }
    return copy;
}

TrackerSnapshot MustInverter::getTrackerSnapshot() const
{
    const AppSettings cfg = settings_.get();
    TrackerSnapshot copy;
    if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(100)) == pdTRUE)
    {
        copy = tracker_.getSnapshot(cfg);
        xSemaphoreGive(mutex_);
    }
    return copy;
}

String MustInverter::buildHistoryJson() const
{
    String out;
    if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(150)) == pdTRUE)
    {
        tracker_.appendHistoryJson(out);
        xSemaphoreGive(mutex_);
    }
    else
    {
        out = "{\"points\":[]}";
    }
    return out;
}

String MustInverter::buildStatsJson() const
{
    const AppSettings cfg = settings_.get();
    String out;
    if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(150)) == pdTRUE)
    {
        tracker_.appendStatsJson(out, cfg);
        xSemaphoreGive(mutex_);
    }
    else
    {
        out = "{\"tariff_active\":false,\"days\":[]}";
    }
    return out;
}

String MustInverter::buildStatsCsv() const
{
    const AppSettings cfg = settings_.get();
    String out;
    if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(150)) == pdTRUE)
    {
        tracker_.appendStatsCsv(out, cfg);
        xSemaphoreGive(mutex_);
    }
    return out;
}