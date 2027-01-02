#include "outage_schedule.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <time.h>
#include "i18n.h"

namespace
{
    constexpr uint32_t MIN_VALID_EPOCH = 1704067200UL;
}

OutageSchedule::OutageSchedule()
{
    mutex_ = xSemaphoreCreateMutex();
}

void OutageSchedule::forceRefresh()
{
    if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(100)) == pdTRUE)
    {
        forceRefresh_ = true;
        xSemaphoreGive(mutex_);
    }
}

void OutageSchedule::pollIfDue(const AppSettings &cfg)
{
    if (cfg.outageRegion[0] == '\0' || WiFi.status() != WL_CONNECTED)
        return;

    const time_t now = time(nullptr);
    if (now < static_cast<time_t>(MIN_VALID_EPOCH))
        return;

    bool shouldFetch = false;
    const uint32_t nowMs = millis();

    if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(100)) == pdTRUE)
    {
        const bool cfgChanged = (strcmp(fetchedRegion_, cfg.outageRegion) != 0) ||
                                (strcmp(fetchedQueue_, cfg.outageQueue) != 0);
        const uint32_t interval = lastOk_ ? FETCH_INTERVAL_MS : RETRY_INTERVAL_MS;
        if (forceRefresh_ || cfgChanged || lastAttemptMs_ == 0 || (nowMs - lastAttemptMs_) >= interval)
        {
            shouldFetch = true;
            forceRefresh_ = false;
            lastAttemptMs_ = nowMs;
        }
        xSemaphoreGive(mutex_);
    }

    if (shouldFetch)
    {
        fetchFromGithub(cfg.outageRegion, cfg.outageQueue);
    }
}

bool OutageSchedule::fetchFromGithub(const char *region, const char *queue)
{

    WiFiClientSecure client;
    client.setInsecure();
    client.setTimeout(12);

    HTTPClient http;
    http.setConnectTimeout(6000);
    http.setTimeout(12000);
    http.setUserAgent("must-inverter-esp32");

    String url = "https://raw.githubusercontent.com/uapowerguardkit/outage-data-ua/main/data/";
    url += region;
    url += ".json";

    char errBuf[48] = "";
    bool ok = false;
    bool parsedTomorrow = false;
    uint32_t parsedBase = 0;
    uint8_t parsedSlots[TOTAL_SLOTS] = {};

    if (!http.begin(client, url))
    {
        strlcpy(errBuf, "HTTP begin failed", sizeof(errBuf));
    }
    else
    {
        const int code = http.GET();
        if (code != HTTP_CODE_OK)
        {
            snprintf(errBuf, sizeof(errBuf), "HTTP %d", code);
        }
        else
        {
            char gpvKey[12];
            snprintf(gpvKey, sizeof(gpvKey), "GPV%s", queue);

            JsonDocument filter;
            filter["fact"]["today"] = true;
            filter["fact"]["data"]["*"][gpvKey] = true;

            JsonDocument doc;
            const DeserializationError err = deserializeJson(
                doc, *http.getStreamPtr(), DeserializationOption::Filter(filter));

            if (err)
            {
                snprintf(errBuf, sizeof(errBuf), "JSON: %s", err.c_str());
            }
            else
            {
                const uint32_t todayTs = doc["fact"]["today"] | 0UL;
                JsonObject factData = doc["fact"]["data"].as<JsonObject>();
                if (todayTs < MIN_VALID_EPOCH || factData.isNull())
                {
                    strlcpy(errBuf, "No fact.data", sizeof(errBuf));
                }
                else
                {
                    parsedBase = todayTs;
                    bool anyDayParsed = false;

                    for (int dayIdx = 0; dayIdx < 2; ++dayIdx)
                    {
                        char dayKey[16];
                        snprintf(dayKey, sizeof(dayKey), "%lu",
                                 static_cast<unsigned long>(todayTs + static_cast<uint32_t>(dayIdx) * 86400UL));
                        JsonObject qObj = factData[dayKey][gpvKey].as<JsonObject>();
                        if (qObj.isNull())
                            continue;
                        anyDayParsed = true;

                        if (dayIdx == 1)
                            parsedTomorrow = true;

                        for (int h = 1; h <= 24; ++h)
                        {
                            char hKey[4];
                            snprintf(hKey, sizeof(hKey), "%d", h);
                            const char *st = qObj[hKey] | "yes";
                            const size_t baseSlot = static_cast<size_t>(dayIdx) * 48 + static_cast<size_t>(h - 1) * 2;
                            if (strcmp(st, "no") == 0)
                            {
                                parsedSlots[baseSlot] = 1;
                                parsedSlots[baseSlot + 1] = 1;
                            }
                            else if (strcmp(st, "first") == 0)
                            {
                                parsedSlots[baseSlot] = 1;
                            }
                            else if (strcmp(st, "second") == 0)
                            {
                                parsedSlots[baseSlot + 1] = 1;
                            }
                        }
                    }

                    if (anyDayParsed)
                        ok = true;
                    else
                        strlcpy(errBuf, "Queue not found", sizeof(errBuf));
                }
            }
        }
        http.end();
    }
    client.stop();

    if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(150)) == pdTRUE)
    {
        lastOk_ = ok;
        strlcpy(fetchedRegion_, region, sizeof(fetchedRegion_));
        strlcpy(fetchedQueue_, queue, sizeof(fetchedQueue_));
        if (ok)
        {
            baseEpoch_ = parsedBase;
            memcpy(offSlots_, parsedSlots, sizeof(offSlots_));
            hasData_ = true;
            hasTomorrow_ = parsedTomorrow;
            lastFetchEpoch_ = static_cast<uint32_t>(time(nullptr));
            lastError_[0] = '\0';
        }
        else
        {
            strlcpy(lastError_, errBuf, sizeof(lastError_));
        }
        xSemaphoreGive(mutex_);
    }
    return ok;
}

OutageSummary OutageSchedule::getSummary(const AppSettings &cfg) const
{
    OutageSummary s;
    s.enabled = (cfg.outageRegion[0] != '\0');
    strlcpy(s.region, cfg.outageRegion, sizeof(s.region));
    strlcpy(s.queue, cfg.outageQueue, sizeof(s.queue));

    if (!s.enabled)
        return s;

    const time_t nowT = time(nullptr);
    if (nowT < static_cast<time_t>(MIN_VALID_EPOCH))
        return s;
    const uint32_t now = static_cast<uint32_t>(nowT);

    if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(100)) == pdTRUE)
    {
        s.lastFetchEpoch = lastFetchEpoch_;
        strlcpy(s.lastError, lastError_, sizeof(s.lastError));

        const bool match = hasData_ &&
                           strcmp(fetchedRegion_, cfg.outageRegion) == 0 &&
                           strcmp(fetchedQueue_, cfg.outageQueue) == 0;
        if (match && now >= baseEpoch_ && now < baseEpoch_ + TOTAL_SLOTS * 1800UL)
        {
            s.valid = true;
            const size_t curSlot = static_cast<size_t>((now - baseEpoch_) / 1800UL);
            s.scheduledOffNow = (offSlots_[curSlot] != 0);

            if (s.scheduledOffNow)
            {
                // Find next power-ON slot
                for (size_t i = curSlot + 1; i < TOTAL_SLOTS; ++i)
                {
                    if (offSlots_[i] == 0)
                    {
                        s.nextEventEpoch = baseEpoch_ + static_cast<uint32_t>(i) * 1800UL;
                        break;
                    }
                }
            }
            else
            {
                // Find next outage START and END
                size_t startIdx = TOTAL_SLOTS;
                for (size_t i = curSlot + 1; i < TOTAL_SLOTS; ++i)
                {
                    if (offSlots_[i] != 0)
                    {
                        startIdx = i;
                        break;
                    }
                }
                if (startIdx < TOTAL_SLOTS)
                {
                    s.nextEventEpoch = baseEpoch_ + static_cast<uint32_t>(startIdx) * 1800UL;
                    size_t endIdx = TOTAL_SLOTS;
                    for (size_t i = startIdx + 1; i < TOTAL_SLOTS; ++i)
                    {
                        if (offSlots_[i] == 0)
                        {
                            endIdx = i;
                            break;
                        }
                    }
                    if (endIdx < TOTAL_SLOTS)
                        s.nextEventEndEpoch = baseEpoch_ + static_cast<uint32_t>(endIdx) * 1800UL;
                }
            }
        }
        xSemaphoreGive(mutex_);
    }
    return s;
}

String OutageSchedule::formatDayIntervals(const uint8_t *slots48, uint8_t langId)
{
    String out;
    bool inOff = false;
    size_t start = 0;
    char buf[16];

    for (size_t i = 0; i <= 48; ++i)
    {
        const bool off = (i < 48) ? (slots48[i] != 0) : false;
        if (off && !inOff)
        {
            inOff = true;
            start = i;
        }
        else if (!off && inOff)
        {
            inOff = false;
            const unsigned sh = static_cast<unsigned>(start / 2);
            const unsigned sm = static_cast<unsigned>((start % 2) * 30);
            const unsigned eh = static_cast<unsigned>(i / 2);
            const unsigned em = static_cast<unsigned>((i % 2) * 30);
            if (out.length() > 0)
                out += ", ";
            snprintf(buf, sizeof(buf), "%02u:%02u–%02u:%02u", sh, sm, eh, em);
            out += buf;
        }
    }
    return out.length() > 0 ? out : String(I18n::str(langId, I18n::StrId::OUTAGE_NONE));
}

String OutageSchedule::buildScheduleText(const AppSettings &cfg) const
{
    return buildScheduleText(cfg, I18n::resolveLangId(cfg.lang));
}

String OutageSchedule::buildScheduleText(const AppSettings &cfg, uint8_t langId) const
{
    using S = I18n::StrId;
    if (cfg.outageRegion[0] == '\0')
        return I18n::str(langId, S::OUTAGE_DISABLED);

    String out;
    if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(150)) == pdTRUE)
    {
        const bool match = hasData_ &&
                           strcmp(fetchedRegion_, cfg.outageRegion) == 0 &&
                           strcmp(fetchedQueue_, cfg.outageQueue) == 0;
        if (!match)
        {
            out = I18n::str(langId, S::OUTAGE_NOT_LOADED);
            if (lastError_[0] != '\0')
            {
                out += " (";
                out += lastError_;
                out += ")";
            }
            out += ".";
        }
        else
        {
            const String todayStr = formatDayIntervals(&offSlots_[0], langId);
            const String tomorrowStr = hasTomorrow_
                                           ? formatDayIntervals(&offSlots_[48], langId)
                                           : String(I18n::str(langId, S::OUTAGE_TOMORROW_NA));
            char buf[640];
            snprintf(buf, sizeof(buf), I18n::str(langId, S::OUTAGE_HDR),
                     cfg.outageQueue, todayStr.c_str(), tomorrowStr.c_str());
            out = buf;
        }
        xSemaphoreGive(mutex_);
    }
    return out;
}

String OutageSchedule::buildScheduleJson(const AppSettings &cfg) const
{
    const uint8_t langId = I18n::resolveLangId(cfg.lang);
    JsonDocument doc;
    doc["enabled"] = (cfg.outageRegion[0] != '\0');
    doc["queue"] = cfg.outageQueue;
    doc["valid"] = false;

    if (cfg.outageRegion[0] != '\0' && xSemaphoreTake(mutex_, pdMS_TO_TICKS(150)) == pdTRUE)
    {
        const bool match = hasData_ &&
                           strcmp(fetchedRegion_, cfg.outageRegion) == 0 &&
                           strcmp(fetchedQueue_, cfg.outageQueue) == 0;
        if (match)
        {
            char sToday[49];
            for (size_t i = 0; i < 48; ++i)
                sToday[i] = offSlots_[i] ? '1' : '0';
            sToday[48] = '\0';

            doc["valid"] = true;
            doc["base_epoch"] = baseEpoch_;
            doc["today"] = sToday;
            doc["today_text"] = formatDayIntervals(&offSlots_[0], langId);

            if (hasTomorrow_)
            {
                char sTom[49];
                for (size_t i = 0; i < 48; ++i)
                    sTom[i] = offSlots_[48 + i] ? '1' : '0';
                sTom[48] = '\0';
                doc["tomorrow"] = sTom;
                doc["tomorrow_text"] = formatDayIntervals(&offSlots_[48], langId);
            }
            else
            {
                doc["tomorrow"] = "";
                doc["tomorrow_text"] = "";
            }
        }
        xSemaphoreGive(mutex_);
    }

    String out;
    serializeJson(doc, out);
    return out;
}