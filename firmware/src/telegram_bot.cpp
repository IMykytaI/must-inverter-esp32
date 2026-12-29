#include "telegram_bot.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <time.h>
#include <stdlib.h>

namespace
{
    constexpr uint32_t MIN_VALID_EPOCH = 1704067200UL;
    constexpr int HTTP_CONNECT_MS = 5000;
    constexpr int HTTP_READ_MS = 13000;
    constexpr uint32_t TLS_TIMEOUT_SEC = 13;
    constexpr size_t MAX_RESPONSE_SIZE = 16384;
    constexpr int16_t OVERHEAT_RAD_C = 65;
    constexpr int16_t OVERHEAT_TR_C = 75;
    constexpr uint8_t SOC_HYSTERESIS = 5;

    constexpr const char *KB_STATUS =
        "{\"inline_keyboard\":["
        "[{\"text\":\"🔄 Оновити\",\"callback_data\":\"st:ref\"},"
        "{\"text\":\"🚪 Керування Away\",\"callback_data\":\"aw:menu\"}]"
        "]}";

    constexpr const char *KB_AWAY =
        "{\"inline_keyboard\":["
        "[{\"text\":\"🚪 Увімк\",\"callback_data\":\"aw:on\"},"
        "{\"text\":\"🏠 Вимк (VPN)\",\"callback_data\":\"aw:off\"},"
        "{\"text\":\"🤖 Авто\",\"callback_data\":\"aw:auto\"}],"
        "[{\"text\":\"300 Вт\",\"callback_data\":\"aw:300\"},"
        "{\"text\":\"450 Вт\",\"callback_data\":\"aw:450\"},"
        "{\"text\":\"700 Вт\",\"callback_data\":\"aw:700\"},"
        "{\"text\":\"1000 Вт\",\"callback_data\":\"aw:1000\"}]"
        "]}";

    constexpr const char *KB_AWAY_QUICK =
        "{\"inline_keyboard\":["
        "[{\"text\":\"💻 Я по VPN — вимкнути\",\"callback_data\":\"aw:off\"},"
        "{\"text\":\"⚡ Поріг 700 Вт\",\"callback_data\":\"aw:700\"}]"
        "]}";
}

TelegramBot::TelegramBot(MustInverter &inverter, SettingsManager &settings)
    : inverter_(inverter), settings_(settings)
{
    statusMutex_ = xSemaphoreCreateMutex();
}

void TelegramBot::begin()
{
    xTaskCreatePinnedToCore(
        taskEntry,
        "TelegramTask",
        10240,
        this,
        1,
        nullptr,
        0);
}

void TelegramBot::setPaused(bool paused)
{
    paused_.store(paused);
}

void TelegramBot::requestTestMessage()
{
    testRequested_.store(true);
}

TelegramStatus TelegramBot::getStatus() const
{
    TelegramStatus copy;
    if (xSemaphoreTake(statusMutex_, pdMS_TO_TICKS(100)) == pdTRUE)
    {
        copy = status_;
        xSemaphoreGive(statusMutex_);
    }
    return copy;
}

void TelegramBot::recordResult(bool ok, const char *errMsg)
{
    if (xSemaphoreTake(statusMutex_, pdMS_TO_TICKS(100)) == pdTRUE)
    {
        status_.lastOk = ok;
        if (ok)
        {
            status_.sentCount++;
            status_.lastError[0] = '\0';
        }
        else
        {
            status_.errCount++;
            strlcpy(status_.lastError, errMsg ? errMsg : "error", sizeof(status_.lastError));
        }
        xSemaphoreGive(statusMutex_);
    }
}

void TelegramBot::taskEntry(void *param)
{
    static_cast<TelegramBot *>(param)->taskLoop();
}

void TelegramBot::taskLoop()
{
    vTaskDelay(pdMS_TO_TICKS(3000));

    for (;;)
    {
        if (paused_.load())
        {
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }

        const AppSettings cfg = settings_.get();
        const bool configured = (cfg.tgToken[0] != '\0' && cfg.tgChatIds[0] != '\0');

        if (xSemaphoreTake(statusMutex_, pdMS_TO_TICKS(50)) == pdTRUE)
        {
            status_.configured = configured;
            status_.enabled = cfg.tgEnabled;
            xSemaphoreGive(statusMutex_);
        }

        if (!configured || WiFi.status() != WL_CONNECTED)
        {
            testRequested_.store(false);
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }

        if (testRequested_.exchange(false))
        {
            broadcast(cfg, "✅ Тестове повідомлення від MUST Inverter Monitor!\n\n" + buildStatusMessage(cfg), false, KB_STATUS);
        }

        if (!cfg.tgEnabled)
        {
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }

        if (!commandsRegistered_)
        {
            registerCommands(cfg);
        }

        checkAlerts(cfg);

        const uint32_t nowMs = millis();
        if ((nowMs - lastPollMs_) >= POLL_UPDATES_MS)
        {
            pollUpdates(cfg);
            lastPollMs_ = millis();
        }

        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

size_t TelegramBot::parseChatIds(const char *csv, int64_t *out, size_t maxCount)
{
    if (!csv || !out || maxCount == 0)
        return 0;
    size_t count = 0;
    const char *p = csv;
    while (*p != '\0' && count < maxCount)
    {
        while (*p == ' ' || *p == ',' || *p == ';' || *p == '\t')
            ++p;
        if (*p == '\0')
            break;
        char *endPtr = nullptr;
        const long long id = strtoll(p, &endPtr, 10);
        if (endPtr != p && id != 0)
            out[count++] = static_cast<int64_t>(id);
        if (endPtr == p)
        {
            while (*p != '\0' && *p != ',' && *p != ';' && *p != ' ')
                ++p;
        }
        else
        {
            p = endPtr;
        }
    }
    return count;
}

bool TelegramBot::isChatAllowed(const char *csv, int64_t chatId)
{
    int64_t ids[MAX_CHAT_IDS];
    const size_t n = parseChatIds(csv, ids, MAX_CHAT_IDS);
    for (size_t i = 0; i < n; ++i)
    {
        if (ids[i] == chatId)
            return true;
    }
    return false;
}

bool TelegramBot::isQuietHour(const AppSettings &cfg)
{
    if (cfg.tgQuietStart == cfg.tgQuietEnd)
        return false;
    time_t now = time(nullptr);
    if (now < static_cast<time_t>(MIN_VALID_EPOCH))
        return false;
    struct tm tmLocal{};
    localtime_r(&now, &tmLocal);
    const uint8_t h = static_cast<uint8_t>(tmLocal.tm_hour);
    if (cfg.tgQuietStart < cfg.tgQuietEnd)
        return (h >= cfg.tgQuietStart && h < cfg.tgQuietEnd);
    return (h >= cfg.tgQuietStart || h < cfg.tgQuietEnd);
}

String TelegramBot::fmtDuration(uint32_t sec)
{
    const uint32_t mins = sec / 60;
    if (mins < 1)
        return "<1 хв";
    const uint32_t h = mins / 60;
    const uint32_t m = mins % 60;
    char buf[32];
    if (h > 0)
        snprintf(buf, sizeof(buf), "%lu год %lu хв", static_cast<unsigned long>(h), static_cast<unsigned long>(m));
    else
        snprintf(buf, sizeof(buf), "%lu хв", static_cast<unsigned long>(m));
    return String(buf);
}

String TelegramBot::fmtEtaClock(uint32_t etaEpoch)
{
    if (etaEpoch < MIN_VALID_EPOCH)
        return "";
    time_t ts = static_cast<time_t>(etaEpoch);
    struct tm tmLocal{};
    localtime_r(&ts, &tmLocal);
    char buf[20];
    snprintf(buf, sizeof(buf), " (до %02d:%02d)", tmLocal.tm_hour, tmLocal.tm_min);
    return String(buf);
}

bool TelegramBot::sendMessage(const AppSettings &cfg, int64_t chatId, const String &text, bool silent, const char *replyMarkupJson)
{
    if (paused_.load() || WiFi.status() != WL_CONNECTED)
        return false;

    WiFiClientSecure client;
    client.setInsecure();
    client.setTimeout(TLS_TIMEOUT_SEC);

    HTTPClient http;
    http.setConnectTimeout(HTTP_CONNECT_MS);
    http.setTimeout(HTTP_READ_MS);

    String url = "https://api.telegram.org/bot";
    url += cfg.tgToken;
    url += "/sendMessage";

    if (!http.begin(client, url))
    {
        recordResult(false, "HTTP begin failed");
        return false;
    }
    http.addHeader("Content-Type", "application/json");

    JsonDocument body;
    body["chat_id"] = chatId;
    body["text"] = text;
    body["disable_notification"] = silent;
    if (replyMarkupJson && replyMarkupJson[0] != '\0')
        body["reply_markup"] = serialized(replyMarkupJson);

    String payload;
    serializeJson(body, payload);

    const int code = http.POST(payload);
    http.end();
    client.stop();

    if (code == 200)
    {
        recordResult(true, "");
        return true;
    }

    char errBuf[48];
    snprintf(errBuf, sizeof(errBuf), "sendMessage HTTP %d", code);
    recordResult(false, errBuf);
    return false;
}

bool TelegramBot::editMessageText(const AppSettings &cfg, int64_t chatId, int64_t msgId, const String &text, const char *replyMarkupJson)
{
    if (paused_.load() || WiFi.status() != WL_CONNECTED || msgId <= 0)
        return false;

    WiFiClientSecure client;
    client.setInsecure();
    client.setTimeout(TLS_TIMEOUT_SEC);

    HTTPClient http;
    http.setConnectTimeout(HTTP_CONNECT_MS);
    http.setTimeout(HTTP_READ_MS);

    String url = "https://api.telegram.org/bot";
    url += cfg.tgToken;
    url += "/editMessageText";

    if (!http.begin(client, url))
        return false;
    http.addHeader("Content-Type", "application/json");

    JsonDocument body;
    body["chat_id"] = chatId;
    body["message_id"] = msgId;
    body["text"] = text;
    if (replyMarkupJson && replyMarkupJson[0] != '\0')
        body["reply_markup"] = serialized(replyMarkupJson);

    String payload;
    serializeJson(body, payload);

    const int code = http.POST(payload);
    http.end();
    client.stop();

    // HTTP 400 on editMessageText usually means "message is not modified" (same text) — ignore gracefully
    return (code == 200 || code == 400);
}

void TelegramBot::answerCallbackQuery(const AppSettings &cfg, const char *cbId, const char *toastText)
{
    if (paused_.load() || WiFi.status() != WL_CONNECTED || !cbId || cbId[0] == '\0')
        return;

    WiFiClientSecure client;
    client.setInsecure();
    client.setTimeout(TLS_TIMEOUT_SEC);

    HTTPClient http;
    http.setConnectTimeout(HTTP_CONNECT_MS);
    http.setTimeout(HTTP_READ_MS);

    String url = "https://api.telegram.org/bot";
    url += cfg.tgToken;
    url += "/answerCallbackQuery";

    if (!http.begin(client, url))
        return;
    http.addHeader("Content-Type", "application/json");

    JsonDocument body;
    body["callback_query_id"] = cbId;
    if (toastText && toastText[0] != '\0')
        body["text"] = toastText;

    String payload;
    serializeJson(body, payload);

    http.POST(payload);
    http.end();
    client.stop();
}

void TelegramBot::broadcast(const AppSettings &cfg, const String &text, bool silent, const char *replyMarkupJson)
{
    int64_t ids[MAX_CHAT_IDS];
    const size_t n = parseChatIds(cfg.tgChatIds, ids, MAX_CHAT_IDS);
    for (size_t i = 0; i < n; ++i)
    {
        if (paused_.load())
            break;
        sendMessage(cfg, ids[i], text, silent, replyMarkupJson);
    }
}

void TelegramBot::registerCommands(const AppSettings &cfg)
{
    if (paused_.load() || WiFi.status() != WL_CONNECTED)
        return;

    WiFiClientSecure client;
    client.setInsecure();
    client.setTimeout(TLS_TIMEOUT_SEC);

    HTTPClient http;
    http.setConnectTimeout(HTTP_CONNECT_MS);
    http.setTimeout(HTTP_READ_MS);

    String url = "https://api.telegram.org/bot";
    url += cfg.tgToken;
    url += "/setMyCommands";

    if (!http.begin(client, url))
        return;
    http.addHeader("Content-Type", "application/json");

    const char *body =
        "{\"commands\":["
        "{\"command\":\"status\",\"description\":\"Поточний стан інвертора та АКБ\"},"
        "{\"command\":\"today\",\"description\":\"Статистика та вартість за сьогодні\"},"
        "{\"command\":\"away\",\"description\":\"Меню керування режимом Away\"},"
        "{\"command\":\"help\",\"description\":\"Довідка по командах\"}"
        "]}";

    const int code = http.POST(body);
    http.end();
    client.stop();

    if (code == 200)
        commandsRegistered_ = true;
}

void TelegramBot::pollUpdates(const AppSettings &cfg)
{
    if (paused_.load() || WiFi.status() != WL_CONNECTED)
        return;

    WiFiClientSecure client;
    client.setInsecure();
    client.setTimeout(TLS_TIMEOUT_SEC);

    HTTPClient http;
    http.setConnectTimeout(HTTP_CONNECT_MS);
    http.setTimeout(HTTP_READ_MS);

    String url = "https://api.telegram.org/bot";
    url += cfg.tgToken;
    if (!offsetSynced_)
    {
        url += "/getUpdates?timeout=0&allowed_updates=%5B%22message%22%2C%22callback_query%22%5D&offset=-1&limit=1";
    }
    else
    {
        char offBuf[144];
        snprintf(offBuf, sizeof(offBuf),
                 "/getUpdates?timeout=8&allowed_updates=%%5B%%22message%%22%%2C%%22callback_query%%22%%5D&offset=%lld&limit=5",
                 static_cast<long long>(nextUpdateId_));
        url += offBuf;
    }

    if (!http.begin(client, url))
        return;
    const int code = http.GET();
    if (code != 200)
    {
        http.end();
        client.stop();
        return;
    }

    const int len = http.getSize();
    if (len > static_cast<int>(MAX_RESPONSE_SIZE))
    {
        http.end();
        client.stop();
        return;
    }

    String resp = http.getString();
    http.end();
    client.stop();

    JsonDocument filter;
    filter["ok"] = true;
    filter["result"][0]["update_id"] = true;
    filter["result"][0]["message"]["chat"]["id"] = true;
    filter["result"][0]["message"]["text"] = true;
    filter["result"][0]["callback_query"]["id"] = true;
    filter["result"][0]["callback_query"]["data"] = true;
    filter["result"][0]["callback_query"]["message"]["chat"]["id"] = true;
    filter["result"][0]["callback_query"]["message"]["message_id"] = true;

    JsonDocument doc;
    if (deserializeJson(doc, resp, DeserializationOption::Filter(filter)) != DeserializationError::Ok)
        return;
    if (!(doc["ok"] | false))
        return;

    JsonArray arr = doc["result"].as<JsonArray>();
    if (!offsetSynced_)
    {
        for (JsonObject upd : arr)
        {
            const int64_t uid = upd["update_id"].as<int64_t>();
            if (uid >= nextUpdateId_)
                nextUpdateId_ = uid + 1;
        }
        offsetSynced_ = true;
        return;
    }

    for (JsonObject upd : arr)
    {
        const int64_t uid = upd["update_id"].as<int64_t>();
        if (uid >= nextUpdateId_)
            nextUpdateId_ = uid + 1;

        JsonObject cb = upd["callback_query"];
        if (!cb.isNull())
        {
            const int64_t chatId = cb["message"]["chat"]["id"].as<int64_t>();
            const int64_t msgId = cb["message"]["message_id"].as<int64_t>();
            const char *cbId = cb["id"] | "";
            const char *cbData = cb["data"] | "";
            if (isChatAllowed(cfg.tgChatIds, chatId) && cbData[0] != '\0')
                handleCallback(cfg, chatId, msgId, cbId, String(cbData));
            continue;
        }

        JsonObject msg = upd["message"];
        if (msg.isNull())
            continue;

        const int64_t chatId = msg["chat"]["id"].as<int64_t>();
        const char *txt = msg["text"] | "";
        if (txt[0] == '\0' || !isChatAllowed(cfg.tgChatIds, chatId))
            continue;

        handleCommand(cfg, chatId, String(txt));
    }
}

void TelegramBot::handleCallback(const AppSettings &cfg, int64_t chatId, int64_t msgId, const char *cbId, const String &data)
{
    if (data == "st:ref")
    {
        answerCallbackQuery(cfg, cbId, "Оновлено");
        editMessageText(cfg, chatId, msgId, buildStatusMessage(cfg), KB_STATUS);
        return;
    }

    if (data == "aw:menu")
    {
        answerCallbackQuery(cfg, cbId, nullptr);
        sendMessage(cfg, chatId, buildAwayMenuMessage(), false, KB_AWAY);
        return;
    }

    if (data == "aw:on")
    {
        settings_.setAway(true, 0);
        awayHighSinceMs_ = 0;
        lastAwayAlertMs_ = 0;
        lastEffectiveAway_ = settings_.getAwayState().effectiveAway;
        answerCallbackQuery(cfg, cbId, "Away УВІМКНЕНО");
        editMessageText(cfg, chatId, msgId, buildAwayMenuMessage(), KB_AWAY);
    }
    else if (data == "aw:off")
    {
        settings_.setAway(false, 0);
        awayHighSinceMs_ = 0;
        lastAwayAlertMs_ = 0;
        lastEffectiveAway_ = settings_.getAwayState().effectiveAway;
        answerCallbackQuery(cfg, cbId, "Away ВИМКНЕНО");
        editMessageText(cfg, chatId, msgId, buildAwayMenuMessage(), KB_AWAY);
    }
    else if (data == "aw:auto")
    {
        settings_.clearAwayOverride();
        awayHighSinceMs_ = 0;
        lastAwayAlertMs_ = 0;
        const AwayRuntimeState st = settings_.getAwayState();
        lastEffectiveAway_ = st.effectiveAway;
        answerCallbackQuery(cfg, cbId, st.autoEnabled ? "Повернуто в Авто" : "Авто вимкнено в /settings");
        editMessageText(cfg, chatId, msgId, buildAwayMenuMessage(), KB_AWAY);
    }
    else if (data.startsWith("aw:"))
    {
        const long parsedW = data.substring(3).toInt();
        if (parsedW >= 50 && parsedW <= 10000)
        {
            settings_.setAway(true, static_cast<uint16_t>(parsedW));
            awayHighSinceMs_ = 0;
            lastAwayAlertMs_ = 0;
            lastEffectiveAway_ = settings_.getAwayState().effectiveAway;
            char toast[40];
            snprintf(toast, sizeof(toast), "Away УВІМК (>%ld Вт)", parsedW);
            answerCallbackQuery(cfg, cbId, toast);
            editMessageText(cfg, chatId, msgId, buildAwayMenuMessage(), KB_AWAY);
        }
        else
        {
            answerCallbackQuery(cfg, cbId, nullptr);
        }
    }
}

void TelegramBot::handleCommand(const AppSettings &cfg, int64_t chatId, const String &rawText)
{
    String text = rawText;
    text.trim();
    if (!text.startsWith("/"))
        return;

    String cmd = text;
    String arg = "";
    const int sp = text.indexOf(' ');
    if (sp > 0)
    {
        cmd = text.substring(0, sp);
        arg = text.substring(sp + 1);
        arg.trim();
    }
    const int at = cmd.indexOf('@');
    if (at > 0)
        cmd = cmd.substring(0, at);
    cmd.toLowerCase();

    if (cmd == "/status")
    {
        sendMessage(cfg, chatId, buildStatusMessage(cfg), false, KB_STATUS);
    }
    else if (cmd == "/today")
    {
        sendMessage(cfg, chatId, buildTodayMessage(cfg), false);
    }
    else if (cmd == "/away")
    {
        // No arguments -> show interactive inline menu
        if (arg.length() == 0)
        {
            sendMessage(cfg, chatId, buildAwayMenuMessage(), false, KB_AWAY);
            return;
        }

        String argLow = arg;
        argLow.toLowerCase();

        if (argLow == "auto")
        {
            settings_.clearAwayOverride();
        }
        else if (argLow == "on" || argLow == "1")
        {
            settings_.setAway(true, 0);
        }
        else if (argLow == "off" || argLow == "0")
        {
            settings_.setAway(false, 0);
        }
        else
        {
            const long parsedW = arg.toInt();
            if (parsedW >= 50 && parsedW <= 10000)
            {
                settings_.setAway(true, static_cast<uint16_t>(parsedW));
            }
            else
            {
                sendMessage(cfg, chatId, "⚠️ Вкажи поріг 50–10000 Вт або натисни кнопку нижче:", false, KB_AWAY);
                return;
            }
        }

        awayHighSinceMs_ = 0;
        lastAwayAlertMs_ = 0;
        lastEffectiveAway_ = settings_.getAwayState().effectiveAway;
        sendMessage(cfg, chatId, buildAwayMenuMessage(), false, KB_AWAY);
    }
    else if (cmd == "/start" || cmd == "/help")
    {
        sendMessage(cfg, chatId, buildHelpMessage(cfg), false, KB_STATUS);
    }
}

void TelegramBot::checkAlerts(const AppSettings &cfg)
{
    const InverterTelemetry t = inverter_.getSnapshot();
    const TrackerSnapshot s = inverter_.getTrackerSnapshot();
    const AwayRuntimeState away = settings_.getAwayState();
    const uint32_t nowMs = millis();
    const bool silent = isQuietHour(cfg);

    if (!t.valid)
    {
        if (baselineReady_)
        {
            if (rs485LostSinceMs_ == 0)
            {
                rs485LostSinceMs_ = nowMs;
            }
            else if (!rs485OfflineSent_ && (nowMs - rs485LostSinceMs_) >= RS485_OFFLINE_MS)
            {
                rs485OfflineSent_ = true;
                broadcast(cfg, "⚠️ Втрачено звʼязок RS485 з інвертором (>2 хв)!", false);
            }
        }
        return;
    }

    if (rs485OfflineSent_)
    {
        rs485OfflineSent_ = false;
        broadcast(cfg, "✅ Звʼязок RS485 з інвертором відновлено.", silent);
    }
    rs485LostSinceMs_ = 0;

    if (!baselineReady_)
    {
        baselineReady_ = true;
        confirmedOnBatt_ = s.onBattery;
        lastEffectiveAway_ = away.effectiveAway;
        if (t.bmsValid && t.bmsSoc >= 0)
        {
            if (cfg.tgLowSoc1 > 0 && t.bmsSoc <= cfg.tgLowSoc1)
                lowSoc1Sent_ = true;
            if (cfg.tgLowSoc2 > 0 && t.bmsSoc <= cfg.tgLowSoc2)
                lowSoc2Sent_ = true;
            if (t.bmsSoc <= 85)
                wasDischarged_ = true;
        }
        if (t.faultValid)
        {
            memcpy(lastErrMask_, t.errorMask, sizeof(lastErrMask_));
            faultActive_ = (t.errorMask[0] || t.errorMask[1] || t.errorMask[2]);
        }
        return;
    }

    if (s.onBattery != confirmedOnBatt_)
    {
        confirmedOnBatt_ = s.onBattery;
        if (s.onBattery)
        {
            String msg = "⚡ Зникло світло (перехід на АКБ)\n";
            char buf[160];
            if (t.bmsValid && t.bmsSoc >= 0)
                snprintf(buf, sizeof(buf), "🔋 Заряд: %d%% (%.1f В)\n", t.bmsSoc, t.batteryVoltage);
            else
                snprintf(buf, sizeof(buf), "🔋 Напруга АКБ: %.1f В\n", t.batteryVoltage);
            msg += buf;
            snprintf(buf, sizeof(buf), "🏠 Навантаження: %d Вт (%u%%)", t.loadPowerW, t.loadPercent);
            msg += buf;
            if (s.estDirection < 0 && s.estMinutes > 0)
            {
                msg += "\n⏳ Прогноз: ~" + fmtDuration(static_cast<uint32_t>(s.estMinutes) * 60) +
                       fmtEtaClock(s.estEtaEpoch);
            }
            broadcast(cfg, msg, silent);
        }
        else
        {
            String msg = "✅ Світло зʼявилося!\n";
            msg += "⏱ Без світла: " + fmtDuration(s.lastOutageSec) + "\n";
            char buf[160];
            if (t.bmsValid && t.bmsSoc >= 0)
                snprintf(buf, sizeof(buf), "🔋 Заряд: %d%% (%.1f В)", t.bmsSoc, t.batteryVoltage);
            else
                snprintf(buf, sizeof(buf), "🔋 Напруга АКБ: %.1f В", t.batteryVoltage);
            msg += buf;
            if (s.lastOutageDisWh > 5.0f)
            {
                snprintf(buf, sizeof(buf), "\n📉 Витрачено з АКБ: ~%.2f кВт·год", s.lastOutageDisWh / 1000.0f);
                msg += buf;
            }
            broadcast(cfg, msg, silent);
        }
    }

    if (t.bmsValid && t.bmsSoc >= 0)
    {
        const uint8_t soc = static_cast<uint8_t>(t.bmsSoc);

        if (soc <= 85)
        {
            wasDischarged_ = true;
        }
        else if (wasDischarged_ && soc >= 100 && !confirmedOnBatt_)
        {
            wasDischarged_ = false;
            broadcast(cfg, "🔋 Батарея повністю заряджена (100%)", silent);
        }

        if (cfg.tgLowSoc2 > 0)
        {
            if (!lowSoc2Sent_ && soc <= cfg.tgLowSoc2)
            {
                lowSoc2Sent_ = true;
                lowSoc1Sent_ = true;
                char buf[160];
                snprintf(buf, sizeof(buf),
                         "🚨 КРИТИЧНИЙ ЗАРЯД АКБ: %u%% (%.1f В)\n🏠 Навантаження: %d Вт",
                         soc, t.batteryVoltage, t.loadPowerW);
                broadcast(cfg, String(buf), false);
            }
            else if (lowSoc2Sent_ && soc >= cfg.tgLowSoc2 + SOC_HYSTERESIS)
            {
                lowSoc2Sent_ = false;
            }
        }

        if (cfg.tgLowSoc1 > 0)
        {
            if (!lowSoc1Sent_ && soc <= cfg.tgLowSoc1)
            {
                lowSoc1Sent_ = true;
                char buf[160];
                snprintf(buf, sizeof(buf),
                         "🪫 Низький заряд АКБ: %u%% (%.1f В)\n🏠 Навантаження: %d Вт",
                         soc, t.batteryVoltage, t.loadPowerW);
                String msg(buf);
                if (s.estDirection < 0 && s.estMinutes > 0)
                {
                    msg += "\n⏳ Прогноз: ~" + fmtDuration(static_cast<uint32_t>(s.estMinutes) * 60) +
                           fmtEtaClock(s.estEtaEpoch);
                }
                broadcast(cfg, msg, silent);
            }
            else if (lowSoc1Sent_ && soc >= cfg.tgLowSoc1 + SOC_HYSTERESIS)
            {
                lowSoc1Sent_ = false;
            }
        }
    }

    if (t.faultValid)
    {
        const bool hasErr = (t.errorMask[0] || t.errorMask[1] || t.errorMask[2]);
        if (hasErr && memcmp(lastErrMask_, t.errorMask, sizeof(lastErrMask_)) != 0)
        {
            memcpy(lastErrMask_, t.errorMask, sizeof(lastErrMask_));
            faultActive_ = true;
            char buf[128];
            snprintf(buf, sizeof(buf),
                     "🚨 АВАРІЯ ІНВЕРТОРА!\nКоди: 0x%04X 0x%04X 0x%04X",
                     t.errorMask[0], t.errorMask[1], t.errorMask[2]);
            broadcast(cfg, String(buf), false);
        }
        else if (!hasErr && faultActive_)
        {
            memset(lastErrMask_, 0, sizeof(lastErrMask_));
            faultActive_ = false;
            broadcast(cfg, "✅ Аварії інвертора знято.", silent);
        }
    }

    const int16_t maxRadC = (t.acRadiatorTempC > t.dcRadiatorTempC) ? t.acRadiatorTempC : t.dcRadiatorTempC;
    if (!overheatSent_ && (maxRadC >= OVERHEAT_RAD_C || t.transformerTempC >= OVERHEAT_TR_C))
    {
        overheatSent_ = true;
        char buf[144];
        snprintf(buf, sizeof(buf),
                 "🔥 Перегрів інвертора!\nРадіатор: %d°C | Трансформатор: %d°C\n🏠 Навантаження: %d Вт",
                 maxRadC, t.transformerTempC, t.loadPowerW);
        broadcast(cfg, String(buf), false);
    }
    else if (overheatSent_ && maxRadC <= (OVERHEAT_RAD_C - 5) && t.transformerTempC <= (OVERHEAT_TR_C - 5))
    {
        overheatSent_ = false;
    }

    if (t.loadPercent >= 85)
    {
        if (overloadSinceMs_ == 0)
        {
            overloadSinceMs_ = nowMs;
        }
        else if ((nowMs - overloadSinceMs_) >= OVERLOAD_DELAY_MS &&
                 (lastOverloadMsgMs_ == 0 || (nowMs - lastOverloadMsgMs_) >= OVERLOAD_COOLDOWN_MS))
        {
            lastOverloadMsgMs_ = nowMs;
            char buf[144];
            snprintf(buf, sizeof(buf),
                     "⚠️ Високе навантаження інвертора: %u%% (%d Вт)!",
                     t.loadPercent, t.loadPowerW);
            broadcast(cfg, String(buf), false);
        }
    }
    else if (t.loadPercent < 75)
    {
        overloadSinceMs_ = 0;
    }

    if (away.effectiveAway != lastEffectiveAway_)
    {
        lastEffectiveAway_ = away.effectiveAway;
        awayHighSinceMs_ = 0;
        lastAwayAlertMs_ = 0;
        if (away.autoEnabled && away.overrideMode == AwayOverride::None)
        {
            char buf[200];
            if (away.effectiveAway)
            {
                snprintf(buf, sizeof(buf),
                         "🚪 Auto-Away УВІМК (телефон поза Wi-Fi)\nПоріг: >%u Вт / %u хв",
                         static_cast<unsigned>(away.maxLoadW),
                         static_cast<unsigned>(away.delayMin));
                broadcast(cfg, String(buf), true, KB_AWAY_QUICK);
            }
            else
            {
                broadcast(cfg, "🏠 Auto-Away ВИМК (повернення додому)", true);
            }
        }
    }

    if (away.effectiveAway)
    {
        if (t.loadPowerW >= static_cast<int16_t>(away.maxLoadW))
        {
            if (awayHighSinceMs_ == 0)
            {
                awayHighSinceMs_ = nowMs;
            }
            else
            {
                const uint32_t delayMs = static_cast<uint32_t>(away.delayMin) * 60000UL;
                if ((nowMs - awayHighSinceMs_) >= delayMs &&
                    (lastAwayAlertMs_ == 0 || (nowMs - lastAwayAlertMs_) >= AWAY_COOLDOWN_MS))
                {
                    lastAwayAlertMs_ = nowMs;
                    const uint32_t heldSec = (nowMs - awayHighSinceMs_) / 1000;
                    char buf[220];
                    snprintf(buf, sizeof(buf),
                             "🚪 Away-тривога: щось залишилось увімкненим?\n"
                             "🏠 Навантаження: %d Вт (поріг: %u Вт)\n"
                             "⏱ Тримається: %s\n"
                             "🔋 АКБ: %d%% | %s",
                             t.loadPowerW,
                             static_cast<unsigned>(away.maxLoadW),
                             fmtDuration(heldSec).c_str(),
                             t.bmsValid ? t.bmsSoc : -1,
                             confirmedOnBatt_ ? "Від батареї" : "Від мережі");
                    broadcast(cfg, String(buf), false, KB_AWAY_QUICK);
                }
            }
        }
        else if (t.loadPowerW + 30 < static_cast<int16_t>(away.maxLoadW))
        {
            awayHighSinceMs_ = 0;
        }
    }
    else
    {
        awayHighSinceMs_ = 0;
        lastAwayAlertMs_ = 0;
    }
}

String TelegramBot::buildAwayMenuMessage() const
{
    const AwayRuntimeState st = settings_.getAwayState();
    const char *srcStr = "ручний";
    if (st.autoEnabled)
    {
        if (st.overrideMode == AwayOverride::ForceOn)
            srcStr = "авто (ручн. УВІМК до повернення)";
        else if (st.overrideMode == AwayOverride::ForceOff)
            srcStr = "авто (VPN override — ВИМК до повернення)";
        else
            srcStr = st.presenceKnown ? (st.presenceHome ? "авто (телефон вдома)" : "авто (телефон поза Wi-Fi)")
                                      : "авто (очікування сигналу роутера)";
    }

    char buf[340];
    snprintf(buf, sizeof(buf),
             "%s Режим «Пішов з дому»: %s\n"
             "📡 Джерело: %s\n"
             "⚡ Поріг тривоги: >%u Вт довше %u хв",
             st.effectiveAway ? "🚪" : "🏠",
             st.effectiveAway ? "УВІМКНЕНО" : "ВИМКНЕНО",
             srcStr,
             static_cast<unsigned>(st.maxLoadW),
             static_cast<unsigned>(st.delayMin));
    return String(buf);
}

String TelegramBot::buildStatusMessage(const AppSettings &cfg) const
{
    const InverterTelemetry t = inverter_.getSnapshot();
    const TrackerSnapshot s = inverter_.getTrackerSnapshot();

    if (!t.valid)
        return "⚠️ Немає звʼязку з інвертором по RS485.";

    String out;
    out.reserve(400);
    char buf[160];

    const char *modeIcon = s.onBattery ? "🟡 Від батареї" : "🟢 Від мережі";
    snprintf(buf, sizeof(buf), "%s (%s)\n", modeIcon, fmtDuration(s.modeDurationSec).c_str());
    out += buf;

    const char *battDir = (t.batteryPowerW > 15) ? "заряд" : (t.batteryPowerW < -15 ? "розряд" : "очік.");
    const int absBattW = (t.batteryPowerW < 0) ? -t.batteryPowerW : t.batteryPowerW;
    if (t.bmsValid && t.bmsSoc >= 0)
        snprintf(buf, sizeof(buf), "🔋 АКБ: %d%% | %.1f В | %s %d Вт\n", t.bmsSoc, t.batteryVoltage, battDir, absBattW);
    else
        snprintf(buf, sizeof(buf), "🔋 АКБ: %.1f В | %s %d Вт\n", t.batteryVoltage, battDir, absBattW);
    out += buf;

    if (s.estDirection < 0 && s.estMinutes > 0)
    {
        out += "⏳ Залишилось: ~" + fmtDuration(static_cast<uint32_t>(s.estMinutes) * 60) +
               fmtEtaClock(s.estEtaEpoch) + "\n";
    }
    else if (s.estDirection > 0 && s.estMinutes > 0)
    {
        out += "⏳ До 100%: ~" + fmtDuration(static_cast<uint32_t>(s.estMinutes) * 60) +
               fmtEtaClock(s.estEtaEpoch) + "\n";
    }

    snprintf(buf, sizeof(buf), "🏠 Навантаження: %d Вт (%u%%)\n", t.loadPowerW, t.loadPercent);
    out += buf;

    const int gridDrawW = (t.gridPowerW < 0) ? -t.gridPowerW : 0;
    snprintf(buf, sizeof(buf), "🔌 Мережа: %.1f В | %d Вт\n", t.gridVoltage, gridDrawW);
    out += buf;

    const int16_t maxRadC = (t.acRadiatorTempC > t.dcRadiatorTempC) ? t.acRadiatorTempC : t.dcRadiatorTempC;
    snprintf(buf, sizeof(buf), "🌡 Температура: %d°C (Тр: %d°C)\n", maxRadC, t.transformerTempC);
    out += buf;

    const AwayRuntimeState away = settings_.getAwayState();
    if (away.effectiveAway)
    {
        snprintf(buf, sizeof(buf), "🚪 Away: УВІМК%s (>%u Вт / %u хв)",
                 away.autoEnabled ? (away.overrideMode == AwayOverride::ForceOn ? " [ручн.]" : " [авто]") : "",
                 away.maxLoadW, away.delayMin);
    }
    else
    {
        snprintf(buf, sizeof(buf), "🏠 Away: вимкнено%s",
                 away.autoEnabled ? (away.overrideMode == AwayOverride::ForceOff ? " [VPN override]" : " [авто]") : "");
    }
    out += buf;
    return out;
}

String TelegramBot::buildTodayMessage(const AppSettings &cfg) const
{
    const TrackerSnapshot s = inverter_.getTrackerSnapshot();
    const DailyRecord &r = s.today;

    String out = "📊 Статистика за сьогодні:\n";
    char buf[160];

    snprintf(buf, sizeof(buf), "🏠 Всього (дім): %.2f кВт·год\n", r.loadWh / 1000.0f);
    out += buf;

    if (r.gridNightWh > 5.0f)
    {
        snprintf(buf, sizeof(buf), "🔌 З мережі: %.2f кВт·год (ніч: %.2f)\n",
                 r.gridImportWh / 1000.0f, r.gridNightWh / 1000.0f);
    }
    else
    {
        snprintf(buf, sizeof(buf), "🔌 З мережі: %.2f кВт·год\n", r.gridImportWh / 1000.0f);
    }
    out += buf;

    snprintf(buf, sizeof(buf), "🔋 Від АКБ: %.2f кВт·год (заряд: %.2f)\n",
             r.battDischargeWh / 1000.0f, r.battChargeWh / 1000.0f);
    out += buf;

    out += "⏱ Без світла: " + (r.onBatterySec >= 60 ? fmtDuration(r.onBatterySec) : String("0 хв"));

    if (s.tariffActive)
    {
        snprintf(buf, sizeof(buf), "\n💰 Вартість: ~%.2f", s.todayCost);
        out += buf;
    }
    return out;
}

String TelegramBot::buildHelpMessage(const AppSettings &cfg) const
{
    const AwayRuntimeState away = settings_.getAwayState();
    char buf[640];
    snprintf(buf, sizeof(buf),
             "🤖 MUST Inverter Bot\n\n"
             "/status — стан інвертора (з кнопками)\n"
             "/today — підсумок енергії та вартості\n"
             "/away — меню керування режимом Away\n\n"
             "Поточні налаштування:\n"
             "• Поріг АКБ: %u%% / %u%%\n"
             "• Тихі години: %02u:00–%02u:00\n"
             "• Away: %s (>%u Вт, %u хв)",
             cfg.tgLowSoc1, cfg.tgLowSoc2,
             cfg.tgQuietStart, cfg.tgQuietEnd,
             away.effectiveAway ? "УВІМК" : "вимк",
             away.maxLoadW, away.delayMin);
    return String(buf);
}