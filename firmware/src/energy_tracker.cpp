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
    constexpr uint32_t MIN_VALID_EPOCH = 1704067200UL; // 2024-01-01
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
        prefs.end();
    }

    if (migratedV1)
    {
        saveToNvs(today_, history_, historyCount_);
    }

    lastSaveMs_ = millis();
    initialized_ = true;
}

void EnergyTracker::resetAll()
{
    today_ = DailyRecord{};
    pending_ = DailyRecord{};
    historyCount_ = 0;
    savedLoadWh_ = 0.0f;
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

bool EnergyTracker::update(const InverterTelemetry &t)
{
    const uint32_t nowMs = millis();
    const uint32_t epoch = currentEpoch();
    const uint32_t ymd = epochToYmd(epoch);
    const bool onBatt = isBatteryMode(t.workState);

    lastSoc_ = (t.bmsValid && t.bmsSoc >= 0 && t.bmsSoc <= 100) ? static_cast<int8_t>(t.bmsSoc) : -1;

    bool needSave = false;

    if (!modeKnown_)
    {
        modeKnown_ = true;
        onBattery_ = onBatt;
        modeChangedMs_ = nowMs;
        modeSinceEpoch_ = epoch;
    }
    else
    {
        if (modeSinceEpoch_ == 0 && epoch > 0)
        {
            const uint32_t elapsedSec = (nowMs - modeChangedMs_) / 1000;
            modeSinceEpoch_ = (epoch > elapsedSec) ? (epoch - elapsedSec) : epoch;
        }
        if (onBatt != onBattery_)
        {
            onBattery_ = onBatt;
            modeChangedMs_ = nowMs;
            modeSinceEpoch_ = epoch;
        }
    }

    const float rawBattW = static_cast<float>(t.batteryPowerW);
    if (!emaInit_)
    {
        emaBattW_ = rawBattW;
        emaInit_ = true;
    }
    else
    {
        emaBattW_ = 0.15f * rawBattW + 0.85f * emaBattW_;
    }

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
            needSave = true;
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
                target.battDischargeWh += static_cast<float>(-t.batteryPowerW) * dtHours;
            }
            if (onBatt)
            {
                target.onBatterySec += (dtMs + 500) / 1000;
            }
        }
    }
    lastUpdateMs_ = nowMs;

    if (chartCount_ == 0 || (nowMs - lastChartMs_) >= CHART_INTERVAL_MS)
    {
        pushChartPoint(t, epoch, onBatt);
        lastChartMs_ = nowMs;
    }

    if (ymd != 0 && (nowMs - lastSaveMs_) >= NVS_SAVE_INTERVAL_MS)
    {
        if (fabsf(today_.loadWh - savedLoadWh_) >= 10.0f)
        {
            needSave = true;
        }
        lastSaveMs_ = nowMs;
    }

    if (needSave)
    {
        savedLoadWh_ = today_.loadWh;
        lastSaveMs_ = nowMs;
    }
    return needSave;
}

void EnergyTracker::copyPersistData(DailyRecord &outToday, DailyRecord *outDays, uint8_t &outCount) const
{
    outToday = today_;
    outCount = historyCount_;
    if (outCount > 0)
    {
        memcpy(outDays, history_, outCount * sizeof(DailyRecord));
    }
}

void EnergyTracker::saveToNvs(const DailyRecord &todayData, const DailyRecord *daysData, uint8_t daysCount)
{
    Preferences prefs;
    if (!prefs.begin(NVS_NAMESPACE, false))
    {
        return;
    }
    PersistHeader hdr{};
    hdr.magic = STORAGE_MAGIC_V2;
    hdr.dayCount = (daysCount <= MAX_HISTORY_DAYS) ? daysCount : MAX_HISTORY_DAYS;

    prefs.putBytes(KEY_HEADER, &hdr, sizeof(PersistHeader));
    prefs.putBytes(KEY_TODAY, &todayData, sizeof(DailyRecord));
    if (hdr.dayCount > 0)
    {
        prefs.putBytes(KEY_DAYS, daysData, hdr.dayCount * sizeof(DailyRecord));
    }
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

    s.timeSynced = (currentEpoch() > 0);
    s.onBattery = onBattery_;
    s.modeDurationSec = modeKnown_ ? ((millis() - modeChangedMs_) / 1000) : 0;
    s.modeSinceEpoch = modeSinceEpoch_;
    s.emaBattPowerW = emaBattW_;
    s.tariffActive = (cfg.tariffDay > 0.0f);
    s.todayCost = calcCost(s.today, cfg);

    const float capWh = static_cast<float>(cfg.batteryCapacityWh);
    const float resPct = static_cast<float>(cfg.reserveSocPct);

    if (lastSoc_ >= 0 && lastSoc_ <= 100 && capWh > 0.0f)
    {
        if (emaBattW_ < -40.0f)
        {
            const float usablePct = static_cast<float>(lastSoc_) - resPct;
            const float usableWh = (usablePct > 0.0f) ? (capWh * usablePct / 100.0f) : 0.0f;
            const float hours = usableWh / (-emaBattW_);
            s.estMinutes = static_cast<int32_t>(lroundf(hours * 60.0f));
            s.estDirection = -1;
        }
        else if (emaBattW_ > 40.0f && lastSoc_ < 100)
        {
            const float remWh = capWh * (100.0f - static_cast<float>(lastSoc_)) / 100.0f;
            const float hours = remWh / emaBattW_;
            s.estMinutes = static_cast<int32_t>(lroundf(hours * 60.0f));
            s.estDirection = 1;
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

    char head[112];
    snprintf(head, sizeof(head),
             "{\"tariff_active\":%s,\"tariff_day\":%.2f,\"tariff_night\":%.2f,\"days\":[",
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
