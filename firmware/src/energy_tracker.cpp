#include "energy_tracker.h"
#include <Preferences.h>
#include <time.h>
#include <math.h>
#include <stdio.h>

namespace
{
    constexpr const char *NVS_NAMESPACE = "must_stats";
    constexpr const char *KEY_HEADER = "hdr";
    constexpr const char *KEY_TODAY = "today";
    constexpr const char *KEY_DAYS = "days";
    constexpr const char *KEY_MODE = "mstate";
    constexpr const char *KEY_MONTHS = "months";
    constexpr uint32_t MIN_VALID_EPOCH = 1704067200UL; // 2024-01-01
    constexpr uint32_t MAX_RESTORE_AGE = 5UL * 86400UL;
}

DailyRecord EnergyTracker::upgradeV1(const DailyRecordV1 &oldRec)
{
    DailyRecord rec;
    rec.yyyymmdd = oldRec.yyyymmdd;
    rec.loadWh = oldRec.loadWh;
    rec.gridImportWh = oldRec.gridImportWh;
    rec.gridNightWh = 0.0f;
    rec.battChargeWh = oldRec.battChargeWh;
    rec.battDischargeWh = oldRec.battDischargeWh;
    rec.onBatterySec = oldRec.onBatterySec;
    return rec;
}

void EnergyTracker::begin(const char *ntpServer)
{
    if (initialized_)
    {
        return;
    }

    const char *primaryNtp = (ntpServer && ntpServer[0] != '\0') ? ntpServer : "pool.ntp.org";
    configTzTime("EET-2EEST,M3.5.0/3,M10.5.0/4", primaryNtp, "time.cloudflare.com", "time.google.com");

    bool migratedV1 = false;
    Preferences prefs;
    if (prefs.begin(NVS_NAMESPACE, true))
    {
        PersistHeader hdr{};
        if (prefs.getBytesLength(KEY_HEADER) == sizeof(PersistHeader) &&
            prefs.getBytes(KEY_HEADER, &hdr, sizeof(PersistHeader)) == sizeof(PersistHeader))
        {
            if (hdr.magic == STORAGE_MAGIC_V2)
            {
                headerWritten_ = true;
                if (prefs.getBytesLength(KEY_TODAY) == sizeof(DailyRecord))
                {
                    prefs.getBytes(KEY_TODAY, &today_, sizeof(DailyRecord));
                    savedLoadWh_ = today_.loadWh;
                }
                const uint8_t count = (hdr.dayCount <= MAX_HISTORY_DAYS) ? hdr.dayCount : MAX_HISTORY_DAYS;
                if (count > 0 && prefs.getBytesLength(KEY_DAYS) == count * sizeof(DailyRecord))
                {
                    prefs.getBytes(KEY_DAYS, history_, count * sizeof(DailyRecord));
                    historyCount_ = count;
                }
            }
            else if (hdr.magic == STORAGE_MAGIC_V1)
            {
                if (prefs.getBytesLength(KEY_TODAY) == sizeof(DailyRecordV1))
                {
                    DailyRecordV1 oldToday{};
                    prefs.getBytes(KEY_TODAY, &oldToday, sizeof(DailyRecordV1));
                    today_ = upgradeV1(oldToday);
                    savedLoadWh_ = today_.loadWh;
                    migratedV1 = true;
                }
                const uint8_t count = (hdr.dayCount <= MAX_HISTORY_DAYS) ? hdr.dayCount : MAX_HISTORY_DAYS;
                if (count > 0 && prefs.getBytesLength(KEY_DAYS) == count * sizeof(DailyRecordV1))
                {
                    DailyRecordV1 oldDays[MAX_HISTORY_DAYS];
                    prefs.getBytes(KEY_DAYS, oldDays, count * sizeof(DailyRecordV1));
                    for (uint8_t i = 0; i < count; ++i)
                    {
                        history_[i] = upgradeV1(oldDays[i]);
                    }
                    historyCount_ = count;
                    migratedV1 = true;
                }
            }
        }

        if (prefs.getBytesLength(KEY_MODE) == sizeof(PersistedModeState))
        {
            PersistedModeState ms{};
            if (prefs.getBytes(KEY_MODE, &ms, sizeof(PersistedModeState)) == sizeof(PersistedModeState) &&
                ms.magic == MODE_MAGIC_V1 && ms.sinceEpoch >= MIN_VALID_EPOCH)
            {
                savedMode_ = ms;
                savedModeValid_ = true;
            }
        }
        bool monthsLoaded = false;
        const size_t mLen = prefs.getBytesLength(KEY_MONTHS);
        if (mLen > 0 && (mLen % sizeof(MonthlyRecord)) == 0)
        {
            const uint8_t mCnt = static_cast<uint8_t>(mLen / sizeof(MonthlyRecord));
            if (mCnt <= MAX_HISTORY_MONTHS &&
                prefs.getBytes(KEY_MONTHS, months_, mCnt * sizeof(MonthlyRecord)) == mCnt * sizeof(MonthlyRecord))
            {
                monthsCount_ = mCnt;
                monthsLoaded = true;
            }
        }
        prefs.end();

        if (!monthsLoaded && historyCount_ > 0)
        {
            for (uint8_t i = 0; i < historyCount_; ++i)
            {
                addDayToMonth(history_[i]);
            }
            migratedV1 = true; // Trigger one-time NVS save of backfilled months
        }
    }

    if (migratedV1)
    {
        PersistedModeState dummy{};
        saveToNvs(SAVE_TODAY | SAVE_DAYS | SAVE_MONTHS, today_, history_, historyCount_, months_, monthsCount_, dummy);
        headerWritten_ = true;
    }

    lastSaveMs_ = millis();
    initialized_ = true;
}

void EnergyTracker::resetAll()
{
    today_ = DailyRecord{};
    pending_ = DailyRecord{};
    historyCount_ = 0;
    monthsCount_ = 0;
    savedLoadWh_ = 0.0f;
    headerWritten_ = false;
    savedModeValid_ = false;
    outageDisWh_ = 0.0f;
    outageStartSoc_ = -1;
    lastOutageSec_ = 0;
    lastOutageDisWh_ = 0.0f;
    chartHead_ = 0;
    chartCount_ = 0;

    Preferences prefs;
    if (prefs.begin(NVS_NAMESPACE, false))
    {
        prefs.clear();
        prefs.end();
    }
}

bool EnergyTracker::isBatteryMode(uint16_t workState)
{
    return workState == 2;
}

bool EnergyTracker::isNightHour(uint32_t epoch)
{
    if (epoch < MIN_VALID_EPOCH)
    {
        return false;
    }
    time_t ts = static_cast<time_t>(epoch);
    struct tm tmLocal{};
    localtime_r(&ts, &tmLocal);
    return (tmLocal.tm_hour >= 23 || tmLocal.tm_hour < 7);
}

uint32_t EnergyTracker::currentEpoch()
{
    time_t now = time(nullptr);
    return (now >= static_cast<time_t>(MIN_VALID_EPOCH)) ? static_cast<uint32_t>(now) : 0;
}

uint32_t EnergyTracker::epochToYmd(uint32_t epoch)
{
    if (epoch < MIN_VALID_EPOCH)
    {
        return 0;
    }
    time_t ts = static_cast<time_t>(epoch);
    struct tm tmLocal{};
    localtime_r(&ts, &tmLocal);
    return static_cast<uint32_t>((tmLocal.tm_year + 1900) * 10000 +
                                 (tmLocal.tm_mon + 1) * 100 +
                                 tmLocal.tm_mday);
}

void EnergyTracker::formatYmd(uint32_t ymd, char *buf, size_t len)
{
    if (ymd == 0)
    {
        strlcpy(buf, "unsynced", len);
        return;
    }
    const uint32_t y = ymd / 10000;
    const uint32_t m = (ymd / 100) % 100;
    const uint32_t d = ymd % 100;
    snprintf(buf, len, "%04lu-%02lu-%02lu",
             static_cast<unsigned long>(y),
             static_cast<unsigned long>(m),
             static_cast<unsigned long>(d));
}

float EnergyTracker::calcCost(const DailyRecord &r, const AppSettings &cfg)
{
    if (cfg.tariffDay <= 0.0f)
    {
        return 0.0f;
    }
    const float effNight = (cfg.tariffNight > 0.0f) ? cfg.tariffNight : cfg.tariffDay;
    const float nightWh = (r.gridNightWh <= r.gridImportWh) ? r.gridNightWh : r.gridImportWh;
    const float dayWh = r.gridImportWh - nightWh;
    return (dayWh / 1000.0f) * cfg.tariffDay + (nightWh / 1000.0f) * effNight;
}

void EnergyTracker::addDayToMonth(const DailyRecord &rec)
{
    if (rec.yyyymmdd == 0)
        return;
    const uint32_t ym = rec.yyyymmdd / 100;
    for (uint8_t i = 0; i < monthsCount_; ++i)
    {
        if (months_[i].yyyymm == ym)
        {
            months_[i].loadWh += rec.loadWh;
            months_[i].gridImportWh += rec.gridImportWh;
            months_[i].gridNightWh += rec.gridNightWh;
            months_[i].battChargeWh += rec.battChargeWh;
            months_[i].battDischargeWh += rec.battDischargeWh;
            months_[i].onBatterySec += rec.onBatterySec;
            if (months_[i].daysCount < 31)
                months_[i].daysCount++;
            return;
        }
    }
    MonthlyRecord m{};
    m.yyyymm = ym;
    m.loadWh = rec.loadWh;
    m.gridImportWh = rec.gridImportWh;
    m.gridNightWh = rec.gridNightWh;
    m.battChargeWh = rec.battChargeWh;
    m.battDischargeWh = rec.battDischargeWh;
    m.onBatterySec = rec.onBatterySec;
    m.daysCount = 1;
    if (monthsCount_ < MAX_HISTORY_MONTHS)
    {
        months_[monthsCount_++] = m;
    }
    else
    {
        memmove(&months_[0], &months_[1], (MAX_HISTORY_MONTHS - 1) * sizeof(MonthlyRecord));
        months_[MAX_HISTORY_MONTHS - 1] = m;
    }
}

void EnergyTracker::archiveDay(const DailyRecord &rec)
{
    if (rec.yyyymmdd == 0)
    {
        return;
    }
    if (rec.loadWh < 1.0f && rec.gridImportWh < 1.0f && rec.battDischargeWh < 1.0f && rec.onBatterySec == 0)
    {
        return;
    }
    if (historyCount_ > 0 && history_[historyCount_ - 1].yyyymmdd == rec.yyyymmdd)
    {
        history_[historyCount_ - 1] = rec;
        return;
    }
    addDayToMonth(rec);
    if (historyCount_ < MAX_HISTORY_DAYS)
    {
        history_[historyCount_++] = rec;
    }
    else
    {
        memmove(&history_[0], &history_[1], (MAX_HISTORY_DAYS - 1) * sizeof(DailyRecord));
        history_[MAX_HISTORY_DAYS - 1] = rec;
    }
}

void EnergyTracker::pushChartPoint(const InverterTelemetry &t, uint32_t epoch, bool onBatt)
{
    HistoryPoint pt;
    pt.epochSec = epoch;
    pt.soc = (t.bmsValid && t.bmsSoc >= 0 && t.bmsSoc <= 100) ? static_cast<int8_t>(t.bmsSoc) : -1;
    pt.onBattery = onBatt ? 1 : 0;
    pt.loadW = (t.loadPowerW > 0) ? static_cast<uint16_t>(t.loadPowerW) : 0;
    pt.gridV10 = (t.gridVoltage > 0.0f) ? static_cast<uint16_t>(lroundf(t.gridVoltage * 10.0f)) : 0;

    chart_[chartHead_] = pt;
    chartHead_ = (chartHead_ + 1) % MAX_CHART_POINTS;
    if (chartCount_ < MAX_CHART_POINTS)
    {
        ++chartCount_;
    }
}

uint8_t EnergyTracker::update(const InverterTelemetry &t)
{
    const uint32_t nowMs = millis();
    const uint32_t epoch = currentEpoch();
    const uint32_t ymd = epochToYmd(epoch);
    const bool rawOnBatt = isBatteryMode(t.workState);

    lastSoc_ = (t.bmsValid && t.bmsSoc >= 0 && t.bmsSoc <= 100) ? static_cast<int8_t>(t.bmsSoc) : -1;

    uint8_t saveFlags = 0;

    // 1. Mode tracking with NVS restore (survives reboots & midnight) and 10s debounce
    if (!modeKnown_)
    {
        modeKnown_ = true;
        onBattery_ = rawOnBatt;
        pendingOnBatt_ = rawOnBatt;
        modeChangedMs_ = nowMs;

        const bool modeMatchesSaved = savedModeValid_ && (savedMode_.onBattery == (rawOnBatt ? 1 : 0));
        const bool ageSane = (epoch == 0) ||
                             (epoch >= savedMode_.sinceEpoch && (epoch - savedMode_.sinceEpoch) <= MAX_RESTORE_AGE);

        if (modeMatchesSaved && ageSane)
        {
            modeSinceEpoch_ = savedMode_.sinceEpoch;
            outageDisWh_ = rawOnBatt ? savedMode_.outageDisWh : 0.0f;
            outageStartSoc_ = rawOnBatt ? savedMode_.startSoc : -1;
        }
        else
        {
            modeSinceEpoch_ = epoch;
            outageDisWh_ = 0.0f;
            outageStartSoc_ = rawOnBatt ? lastSoc_ : -1;
            if (epoch >= MIN_VALID_EPOCH)
            {
                saveFlags |= SAVE_MODE;
            }
        }
    }
    else
    {
        // Validate restored timestamp once NTP syncs
        if (modeSinceEpoch_ >= MIN_VALID_EPOCH && epoch >= MIN_VALID_EPOCH)
        {
            if (epoch < modeSinceEpoch_ || (epoch - modeSinceEpoch_) > MAX_RESTORE_AGE)
            {
                const uint32_t elapsedSec = (nowMs - modeChangedMs_) / 1000;
                modeSinceEpoch_ = (epoch > elapsedSec) ? (epoch - elapsedSec) : epoch;
                saveFlags |= SAVE_MODE;
            }
        }
        else if (modeSinceEpoch_ == 0 && epoch >= MIN_VALID_EPOCH)
        {
            const uint32_t elapsedSec = (nowMs - modeChangedMs_) / 1000;
            modeSinceEpoch_ = (epoch > elapsedSec) ? (epoch - elapsedSec) : epoch;
            saveFlags |= SAVE_MODE;
        }

        if (onBattery_ && outageStartSoc_ < 0 && lastSoc_ >= 0)
        {
            outageStartSoc_ = lastSoc_;
            if (modeSinceEpoch_ >= MIN_VALID_EPOCH)
            {
                saveFlags |= SAVE_MODE;
            }
        }

        if (rawOnBatt != onBattery_)
        {
            if (pendingOnBatt_ != rawOnBatt)
            {
                pendingOnBatt_ = rawOnBatt;
                pendingSinceMs_ = nowMs;
                pendingSinceEpoch_ = epoch;
            }
            else if ((nowMs - pendingSinceMs_) >= MODE_DEBOUNCE_MS)
            {
                const uint32_t transEpoch = (pendingSinceEpoch_ >= MIN_VALID_EPOCH) ? pendingSinceEpoch_ : epoch;
                if (onBattery_ && !rawOnBatt)
                {
                    // Confirmed battery -> grid recovery
                    if (modeSinceEpoch_ >= MIN_VALID_EPOCH && transEpoch >= modeSinceEpoch_)
                    {
                        lastOutageSec_ = transEpoch - modeSinceEpoch_;
                    }
                    else
                    {
                        lastOutageSec_ = (nowMs - modeChangedMs_) / 1000;
                    }
                    lastOutageDisWh_ = outageDisWh_;
                    ++outageEndSeq_;
                }

                onBattery_ = rawOnBatt;
                modeChangedMs_ = pendingSinceMs_;
                modeSinceEpoch_ = transEpoch;
                outageDisWh_ = 0.0f;
                outageStartSoc_ = onBattery_ ? lastSoc_ : -1;

                // Reset power EMA on mode switch so forecast reacts immediately
                emaBattW_ = static_cast<float>(t.batteryPowerW);
                emaInit_ = true;

                if (modeSinceEpoch_ >= MIN_VALID_EPOCH)
                {
                    saveFlags |= SAVE_MODE;
                }
            }
        }
        else
        {
            pendingOnBatt_ = onBattery_;
        }
    }

    // 2. Time-aware EMA for battery power (tau=300s discharge, tau=60s charge)
    const float rawBattW = static_cast<float>(t.batteryPowerW);
    if (!emaInit_)
    {
        emaBattW_ = rawBattW;
        emaInit_ = true;
    }
    else if ((rawBattW > 120.0f && emaBattW_ < 30.0f) || (rawBattW < -120.0f && emaBattW_ > -30.0f))
    {
        emaBattW_ = rawBattW; // instant snap when charger or load starts from idle
    }
    else
    {
        const float dtSec = (lastUpdateMs_ != 0 && (nowMs - lastUpdateMs_) <= 15000)
                                ? (static_cast<float>(nowMs - lastUpdateMs_) / 1000.0f)
                                : 2.0f;
        const float tauSec = (rawBattW < 0.0f) ? 300.0f : 60.0f;
        const float alpha = dtSec / (tauSec + dtSec);
        emaBattW_ = alpha * rawBattW + (1.0f - alpha) * emaBattW_;
    }

    // 3. Daily rollover & pending energy flush
    if (ymd != 0)
    {
        if (today_.yyyymmdd == 0)
        {
            today_.yyyymmdd = ymd;
        }
        else if (today_.yyyymmdd != ymd)
        {
            archiveDay(today_);
            today_ = DailyRecord{};
            today_.yyyymmdd = ymd;
            savedLoadWh_ = 0.0f;
            saveFlags |= (SAVE_TODAY | SAVE_DAYS | SAVE_MONTHS);
        }
        if (pending_.loadWh > 0.0f || pending_.gridImportWh > 0.0f ||
            pending_.battChargeWh > 0.0f || pending_.battDischargeWh > 0.0f || pending_.onBatterySec > 0)
        {
            today_.loadWh += pending_.loadWh;
            today_.gridImportWh += pending_.gridImportWh;
            today_.gridNightWh += pending_.gridNightWh;
            today_.battChargeWh += pending_.battChargeWh;
            today_.battDischargeWh += pending_.battDischargeWh;
            today_.onBatterySec += pending_.onBatterySec;
            pending_ = DailyRecord{};
        }
    }

    // 4. Energy integration (+ = charge, - = discharge)
    if (lastUpdateMs_ != 0)
    {
        const uint32_t dtMs = nowMs - lastUpdateMs_;
        if (dtMs > 0 && dtMs <= 15000)
        {
            const float dtHours = static_cast<float>(dtMs) / 3600000.0f;
            DailyRecord &target = (ymd != 0) ? today_ : pending_;

            if (t.loadPowerW > 0)
            {
                target.loadWh += static_cast<float>(t.loadPowerW) * dtHours;
            }
            if (t.gridPowerW < 0)
            {
                const float gWh = static_cast<float>(-t.gridPowerW) * dtHours;
                target.gridImportWh += gWh;
                if (isNightHour(epoch))
                {
                    target.gridNightWh += gWh;
                }
            }
            if (t.batteryPowerW > 0)
            {
                target.battChargeWh += static_cast<float>(t.batteryPowerW) * dtHours;
            }
            else if (t.batteryPowerW < 0)
            {
                const float disWh = static_cast<float>(-t.batteryPowerW) * dtHours;
                target.battDischargeWh += disWh;
                if (onBattery_)
                {
                    outageDisWh_ += disWh;
                }
            }
            if (onBattery_)
            {
                target.onBatterySec += (dtMs + 500) / 1000;
            }
        }
    }
    lastUpdateMs_ = nowMs;

    if (chartCount_ == 0 || (nowMs - lastChartMs_) >= CHART_INTERVAL_MS)
    {
        pushChartPoint(t, epoch, onBattery_);
        lastChartMs_ = nowMs;
    }

    // 5. Periodic NVS checkpoint (every 30 min, only today + mode if on battery)
    if (ymd != 0 && (nowMs - lastSaveMs_) >= NVS_SAVE_INTERVAL_MS)
    {
        if (fabsf(today_.loadWh - savedLoadWh_) >= 25.0f)
        {
            saveFlags |= SAVE_TODAY;
            if (!headerWritten_)
            {
                saveFlags |= SAVE_DAYS;
            }
        }
        if (onBattery_ && modeSinceEpoch_ >= MIN_VALID_EPOCH)
        {
            saveFlags |= SAVE_MODE;
        }
        lastSaveMs_ = nowMs;
    }

    if (saveFlags & SAVE_TODAY)
    {
        savedLoadWh_ = today_.loadWh;
        lastSaveMs_ = nowMs;
        if (!headerWritten_)
        {
            saveFlags |= SAVE_DAYS;
        }
    }
    if (saveFlags & SAVE_DAYS)
    {
        headerWritten_ = true;
    }
    return saveFlags;
}

void EnergyTracker::copyPersistData(DailyRecord &outToday, DailyRecord *outDays, uint8_t &outCount,
                                    MonthlyRecord *outMonths, uint8_t &outMonthsCount,
                                    PersistedModeState &outMode) const
{
    outToday = today_;
    outCount = historyCount_;
    if (outCount > 0)
        memcpy(outDays, history_, outCount * sizeof(DailyRecord));
    outMonthsCount = monthsCount_;
    if (outMonthsCount > 0)
        memcpy(outMonths, months_, outMonthsCount * sizeof(MonthlyRecord));
    outMode.magic = MODE_MAGIC_V1;
    outMode.onBattery = onBattery_ ? 1 : 0;
    outMode.startSoc = outageStartSoc_;
    outMode.sinceEpoch = modeSinceEpoch_;
    outMode.outageDisWh = outageDisWh_;
}

void EnergyTracker::saveToNvs(uint8_t flags, const DailyRecord &todayData, const DailyRecord *daysData,
                              uint8_t daysCount, const MonthlyRecord *monthsData, uint8_t monthsCount,
                              const PersistedModeState &modeData)
{
    if (flags == 0)
        return;
    Preferences prefs;
    if (!prefs.begin(NVS_NAMESPACE, false))
        return;
    if (flags & SAVE_DAYS)
    {
        PersistHeader hdr{};
        hdr.magic = STORAGE_MAGIC_V2;
        hdr.dayCount = (daysCount <= MAX_HISTORY_DAYS) ? daysCount : MAX_HISTORY_DAYS;
        prefs.putBytes(KEY_HEADER, &hdr, sizeof(PersistHeader));
        if (hdr.dayCount > 0)
            prefs.putBytes(KEY_DAYS, daysData, hdr.dayCount * sizeof(DailyRecord));
    }
    if ((flags & SAVE_MONTHS) && monthsData && monthsCount > 0)
    {
        const uint8_t mc = (monthsCount <= MAX_HISTORY_MONTHS) ? monthsCount : MAX_HISTORY_MONTHS;
        prefs.putBytes(KEY_MONTHS, monthsData, mc * sizeof(MonthlyRecord));
    }
    if (flags & SAVE_TODAY)
        prefs.putBytes(KEY_TODAY, &todayData, sizeof(DailyRecord));
    if (flags & SAVE_MODE)
        prefs.putBytes(KEY_MODE, &modeData, sizeof(PersistedModeState));
    prefs.end();
}

TrackerSnapshot EnergyTracker::getSnapshot(const AppSettings &cfg) const
{
    TrackerSnapshot s;
    s.today = today_;
    s.today.loadWh += pending_.loadWh;
    s.today.gridImportWh += pending_.gridImportWh;
    s.today.gridNightWh += pending_.gridNightWh;
    s.today.battChargeWh += pending_.battChargeWh;
    s.today.battDischargeWh += pending_.battDischargeWh;
    s.today.onBatterySec += pending_.onBatterySec;

    const uint32_t nowEpoch = currentEpoch();
    s.timeSynced = (nowEpoch >= MIN_VALID_EPOCH);
    s.onBattery = onBattery_;
    s.modeSinceEpoch = modeSinceEpoch_;

    if (!modeKnown_)
    {
        s.modeDurationSec = 0;
    }
    else if (s.timeSynced && modeSinceEpoch_ >= MIN_VALID_EPOCH && nowEpoch >= modeSinceEpoch_)
    {
        s.modeDurationSec = nowEpoch - modeSinceEpoch_;
    }
    else
    {
        s.modeDurationSec = (millis() - modeChangedMs_) / 1000;
    }

    s.lastOutageSec = lastOutageSec_;
    s.lastOutageDisWh = lastOutageDisWh_;
    s.outageEndSeq = outageEndSeq_;
    s.emaBattPowerW = emaBattW_;
    s.tariffActive = (cfg.tariffDay > 0.0f);
    s.todayCost = calcCost(s.today, cfg);

    const float capWh = static_cast<float>(cfg.batteryCapacityWh);
    const float resPct = static_cast<float>(cfg.reserveSocPct);

    if (lastSoc_ >= 0 && lastSoc_ <= 100 && capWh > 0.0f)
    {
        if (onBattery_ && emaBattW_ < -40.0f)
        {
            const float usablePct = static_cast<float>(lastSoc_) - resPct;
            const float usableWh = (usablePct > 0.0f) ? (capWh * usablePct / 100.0f) : 0.0f;
            float estMin = (usableWh / (-emaBattW_)) * 60.0f;

            // Blend with empirical SOC burn slope once outage has >= 20 min and >= 4% drop
            if (outageStartSoc_ > lastSoc_ && usablePct > 0.0f && s.modeDurationSec >= 1200)
            {
                const float socDrop = static_cast<float>(outageStartSoc_ - lastSoc_);
                if (socDrop >= 4.0f)
                {
                    const float elapsedMin = static_cast<float>(s.modeDurationSec) / 60.0f;
                    const float estSocMin = usablePct * (elapsedMin / socDrop);
                    const float wSoc = fminf(0.65f, 0.35f + (socDrop - 4.0f) * 0.0375f);
                    estMin = (1.0f - wSoc) * estMin + wSoc * estSocMin;
                }
            }

            s.estMinutes = static_cast<int32_t>(lroundf(estMin));
            s.estDirection = -1;
            if (s.timeSynced && s.estMinutes > 0)
            {
                s.estEtaEpoch = nowEpoch + static_cast<uint32_t>(s.estMinutes) * 60UL;
            }
        }
        else if (!onBattery_ && emaBattW_ > 40.0f && lastSoc_ < 100)
        {
            const float remWh = capWh * (100.0f - static_cast<float>(lastSoc_)) / 100.0f;
            float estMin = (remWh / emaBattW_) * 60.0f;
            // LiFePO4 CV taper margin near 95..100%
            if (lastSoc_ < 95 && emaBattW_ > 350.0f)
            {
                estMin = estMin * 1.06f + 12.0f;
            }
            s.estMinutes = static_cast<int32_t>(lroundf(estMin));
            s.estDirection = 1;
            if (s.timeSynced && s.estMinutes > 0)
            {
                s.estEtaEpoch = nowEpoch + static_cast<uint32_t>(s.estMinutes) * 60UL;
            }
        }
    }
    return s;
}

void EnergyTracker::appendHistoryJson(String &out) const
{
    out.reserve(chartCount_ * 28 + 64);
    out += "{\"points\":[";
    const uint16_t start = (chartCount_ < MAX_CHART_POINTS) ? 0 : chartHead_;
    char buf[48];
    for (uint16_t i = 0; i < chartCount_; ++i)
    {
        const HistoryPoint &p = chart_[(start + i) % MAX_CHART_POINTS];
        if (i > 0)
            out += ',';
        snprintf(buf, sizeof(buf), "[%lu,%d,%u,%u]",
                 static_cast<unsigned long>(p.epochSec),
                 static_cast<int>(p.soc),
                 static_cast<unsigned>(p.loadW),
                 static_cast<unsigned>(p.onBattery));
        out += buf;
    }
    out += "]}";
}

void EnergyTracker::appendStatsJson(String &out, const AppSettings &cfg) const
{
    out.reserve((historyCount_ + 1) * 160 + 112);

    char head[128];
    snprintf(head, sizeof(head),
             "{\"lang\":\"%s\",\"tariff_active\":%s,\"tariff_day\":%.2f,\"tariff_night\":%.2f,\"days\":[",
             cfg.lang,
             (cfg.tariffDay > 0.0f) ? "true" : "false",
             cfg.tariffDay,
             cfg.tariffNight);
    out += head;

    auto appendRec = [&](const DailyRecord &r, bool isToday, bool first)
    {
        char dateBuf[16];
        formatYmd(r.yyyymmdd, dateBuf, sizeof(dateBuf));
        char row[192];
        if (!first)
            out += ',';
        snprintf(row, sizeof(row),
                 "{\"date\":\"%s\",\"today\":%s,\"load_kwh\":%.3f,\"grid_kwh\":%.3f,\"grid_night_kwh\":%.3f,\"chg_kwh\":%.3f,\"dis_kwh\":%.3f,\"batt_min\":%lu,\"cost\":%.2f}",
                 dateBuf,
                 isToday ? "true" : "false",
                 r.loadWh / 1000.0f,
                 r.gridImportWh / 1000.0f,
                 r.gridNightWh / 1000.0f,
                 r.battChargeWh / 1000.0f,
                 r.battDischargeWh / 1000.0f,
                 static_cast<unsigned long>(r.onBatterySec / 60),
                 calcCost(r, cfg));
        out += row;
    };

    const TrackerSnapshot snap = getSnapshot(cfg);
    appendRec(snap.today, true, true);

    for (int i = static_cast<int>(historyCount_) - 1; i >= 0; --i)
    {
        appendRec(history_[i], false, false);
    }
    out += "],\"months\":[";

    MonthlyRecord mList[MAX_HISTORY_MONTHS + 1];
    uint8_t mCnt = monthsCount_;
    if (mCnt > 0)
        memcpy(mList, months_, mCnt * sizeof(MonthlyRecord));

    const uint32_t curYm = snap.today.yyyymmdd / 100;
    if (curYm > 0)
    {
        bool found = false;
        for (uint8_t i = 0; i < mCnt; ++i)
        {
            if (mList[i].yyyymm == curYm)
            {
                mList[i].loadWh += snap.today.loadWh;
                mList[i].gridImportWh += snap.today.gridImportWh;
                mList[i].gridNightWh += snap.today.gridNightWh;
                mList[i].battChargeWh += snap.today.battChargeWh;
                mList[i].battDischargeWh += snap.today.battDischargeWh;
                mList[i].onBatterySec += snap.today.onBatterySec;
                if (mList[i].daysCount < 31)
                    mList[i].daysCount++;
                found = true;
                break;
            }
        }
        if (!found)
        {
            MonthlyRecord cur{};
            cur.yyyymm = curYm;
            cur.loadWh = snap.today.loadWh;
            cur.gridImportWh = snap.today.gridImportWh;
            cur.gridNightWh = snap.today.gridNightWh;
            cur.battChargeWh = snap.today.battChargeWh;
            cur.battDischargeWh = snap.today.battDischargeWh;
            cur.onBatterySec = snap.today.onBatterySec;
            cur.daysCount = 1;
            mList[mCnt++] = cur;
        }
    }

    for (int i = static_cast<int>(mCnt) - 1; i >= 0; --i)
    {
        const MonthlyRecord &m = mList[i];
        DailyRecord tmp{};
        tmp.gridImportWh = m.gridImportWh;
        tmp.gridNightWh = m.gridNightWh;
        char ymBuf[12];
        snprintf(ymBuf, sizeof(ymBuf), "%04lu-%02lu",
                 static_cast<unsigned long>(m.yyyymm / 100),
                 static_cast<unsigned long>(m.yyyymm % 100));
        char row[210];
        if (i < static_cast<int>(mCnt) - 1)
            out += ',';
        snprintf(row, sizeof(row),
                 "{\"month\":\"%s\",\"current\":%s,\"days\":%u,\"load_kwh\":%.3f,\"grid_kwh\":%.3f,\"grid_night_kwh\":%.3f,\"chg_kwh\":%.3f,\"dis_kwh\":%.3f,\"batt_min\":%lu,\"cost\":%.2f}",
                 ymBuf,
                 (m.yyyymm == curYm) ? "true" : "false",
                 static_cast<unsigned>(m.daysCount),
                 m.loadWh / 1000.0f,
                 m.gridImportWh / 1000.0f,
                 m.gridNightWh / 1000.0f,
                 m.battChargeWh / 1000.0f,
                 m.battDischargeWh / 1000.0f,
                 static_cast<unsigned long>(m.onBatterySec / 60),
                 calcCost(tmp, cfg));
        out += row;
    }
    out += "]}";
}

void EnergyTracker::appendStatsCsv(String &out, const AppSettings &cfg) const
{
    out.reserve((historyCount_ + 2) * 80);
    out += "date,load_kwh,grid_import_kwh,grid_night_kwh,batt_charge_kwh,batt_discharge_kwh,on_battery_min,est_cost\n";

    auto appendLine = [&](const DailyRecord &r)
    {
        char dateBuf[16];
        formatYmd(r.yyyymmdd, dateBuf, sizeof(dateBuf));
        char line[128];
        snprintf(line, sizeof(line), "%s,%.3f,%.3f,%.3f,%.3f,%.3f,%lu,%.2f\n",
                 dateBuf,
                 r.loadWh / 1000.0f,
                 r.gridImportWh / 1000.0f,
                 r.gridNightWh / 1000.0f,
                 r.battChargeWh / 1000.0f,
                 r.battDischargeWh / 1000.0f,
                 static_cast<unsigned long>(r.onBatterySec / 60),
                 calcCost(r, cfg));
        out += line;
    };

    for (uint8_t i = 0; i < historyCount_; ++i)
    {
        appendLine(history_[i]);
    }
    const TrackerSnapshot snap = getSnapshot(cfg);
    appendLine(snap.today);
}