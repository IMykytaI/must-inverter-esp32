#include "web_server.h"
#include "web_assets.h"
#include <ArduinoJson.h>
#include <Update.h>
#include <WiFi.h>

MonitorWebServer::MonitorWebServer(uint16_t port, MustInverter &inverter, SettingsManager &settings, TelegramBot &tgBot)
    : server_(port), inverter_(inverter), settings_(settings), tgBot_(tgBot) {}

bool MonitorWebServer::requireAdmin()
{
    const AppSettings cfg = settings_.get();
    if (!server_.authenticate("admin", cfg.adminPass))
    {
        server_.requestAuthentication();
        return false;
    }
    return true;
}

void MonitorWebServer::sendGzipAsset(const char *contentType, const uint8_t *data, size_t len, const char *etag)
{
    server_.sendHeader("ETag", etag);
    server_.sendHeader("Cache-Control", "no-cache");
    if (server_.hasHeader("If-None-Match") && server_.header("If-None-Match") == etag)
    {
        server_.send(304, contentType, "");
        return;
    }
    server_.sendHeader("Content-Encoding", "gzip");
    server_.send_P(200, contentType, reinterpret_cast<const char *>(data), len);
}

void MonitorWebServer::begin(bool apMode)
{
    apMode_ = apMode;

    const char *headerKeys[] = {"If-None-Match"};
    server_.collectHeaders(headerKeys, 1);

    server_.on("/common.css", HTTP_GET, [this]()
               { handleCommonCss(); });
    server_.on("/", HTTP_GET, [this]()
               { handleRoot(); });
    server_.on("/dev", HTTP_GET, [this]()
               { handleDevPage(); });
    server_.on("/settings", HTTP_GET, [this]()
               { handleSettingsPage(); });
    server_.on("/stats", HTTP_GET, [this]()
               { handleStatsPage(); });

    server_.on("/api/telemetry", HTTP_GET, [this]()
               { handleTelemetry(); });
    server_.on("/api/raw", HTTP_GET, [this]()
               { handleRaw(); });
    server_.on("/api/history", HTTP_GET, [this]()
               { handleHistory(); });
    server_.on("/api/stats", HTTP_GET, [this]()
               { handleStats(); });
    server_.on("/api/stats.csv", HTTP_GET, [this]()
               { handleStatsCsv(); });

    server_.on("/api/settings", HTTP_GET, [this]()
               { handleSettingsGet(); });
    server_.on("/api/settings", HTTP_POST, [this]()
               { handleSettingsPost(); });
    server_.on("/api/away", HTTP_GET, [this]()
               { handleAwayGet(); });
    server_.on("/api/away", HTTP_POST, [this]()
               { handleAwayPost(); });
    server_.on("/api/presence", HTTP_POST, [this]()
               { handlePresencePost(); });
    server_.on("/api/telegram/test", HTTP_POST, [this]()
               { handleTelegramTest(); });
    server_.on("/api/telegram/users", HTTP_GET, [this]()
               { handleTelegramUsersGet(); });
    server_.on("/api/telegram/invite", HTTP_POST, [this]()
               { handleTelegramInvitePost(); });
    server_.on("/api/telegram/users/delete", HTTP_POST, [this]()
               { handleTelegramUserDeletePost(); });

    server_.on("/api/system/reboot", HTTP_POST, [this]()
               { handleSystemReboot(); });
    server_.on("/api/system/reset-stats", HTTP_POST, [this]()
               { handleSystemResetStats(); });
    server_.on("/api/system/reset-password", HTTP_POST, [this]()
               { handleSystemResetPassword(); });
    server_.on("/api/system/factory-reset", HTTP_POST, [this]()
               { handleSystemFactoryReset(); });

    server_.on("/update", HTTP_GET, [this]()
               { handleOtaPage(); });
    server_.on(
        "/update",
        HTTP_POST,
        [this]()
        { handleOtaComplete(); },
        [this]()
        { handleOtaUpload(); });

    server_.onNotFound([this]()
                       {
        if (apMode_) {
            server_.sendHeader("Location", String("http://") + WiFi.softAPIP().toString() + "/settings", true);
            server_.send(302, "text/plain", "");
            return;
        }
        server_.send(404, "text/plain", "Not Found"); });

    server_.begin();
}

void MonitorWebServer::handleClient()
{
    server_.handleClient();
}

void MonitorWebServer::handleCommonCss()
{
    sendGzipAsset("text/css; charset=utf-8", ASSET_COMMON_CSS, ASSET_COMMON_CSS_LEN, ASSET_COMMON_CSS_ETAG);
}

void MonitorWebServer::handleRoot()
{
    sendGzipAsset("text/html; charset=utf-8", ASSET_INDEX_HTML, ASSET_INDEX_HTML_LEN, ASSET_INDEX_HTML_ETAG);
}

void MonitorWebServer::handleDevPage()
{
    sendGzipAsset("text/html; charset=utf-8", ASSET_DEV_HTML, ASSET_DEV_HTML_LEN, ASSET_DEV_HTML_ETAG);
}

void MonitorWebServer::handleSettingsPage()
{
    if (!requireAdmin())
        return;
    sendGzipAsset("text/html; charset=utf-8", ASSET_SETTINGS_HTML, ASSET_SETTINGS_HTML_LEN, ASSET_SETTINGS_HTML_ETAG);
}

void MonitorWebServer::handleStatsPage()
{
    sendGzipAsset("text/html; charset=utf-8", ASSET_STATS_HTML, ASSET_STATS_HTML_LEN, ASSET_STATS_HTML_ETAG);
}

void MonitorWebServer::handleSettingsGet()
{
    if (!requireAdmin())
        return;
    const AppSettings cfg = settings_.get();

    JsonDocument doc;
    doc["wifi_ssid"] = cfg.wifiSsid;
    doc["wifi_pass_set"] = (cfg.wifiPass[0] != '\0');
    doc["is_default_pass"] = (strcmp(cfg.adminPass, "admin") == 0);
    doc["ntp_server"] = cfg.ntpServer;
    doc["hostname"] = cfg.hostname;
    doc["slave_id"] = cfg.slaveId;
    doc["baud_rate"] = cfg.baudRate;
    doc["batt_wh"] = cfg.batteryCapacityWh;
    doc["reserve_soc"] = cfg.reserveSocPct;
    doc["tariff_day"] = cfg.tariffDay;
    doc["tariff_night"] = cfg.tariffNight;
    doc["tg_enabled"] = cfg.tgEnabled;
    doc["tg_token_set"] = (cfg.tgToken[0] != '\0');
    doc["tg_chat_ids"] = cfg.tgChatIds;
    doc["tg_bot_username"] = tgBot_.getBotUsername();
    doc["tg_user_count"] = tgBot_.getUserCount();
    doc["tg_has_owner"] = tgBot_.hasOwner();
    doc["tg_bootstrap_needed"] = !tgBot_.hasUsers();
    doc["tg_low_soc1"] = cfg.tgLowSoc1;
    doc["tg_low_soc2"] = cfg.tgLowSoc2;
    doc["tg_quiet_start"] = cfg.tgQuietStart;
    doc["tg_quiet_end"] = cfg.tgQuietEnd;
    doc["away_enabled"] = cfg.awayEnabled;
    doc["away_auto"] = cfg.awayAuto;
    doc["away_max_load_w"] = cfg.awayMaxLoadW;
    doc["away_delay_min"] = cfg.awayDelayMin;
    doc["away_fast_load_w"] = cfg.awayFastLoadW;
    doc["away_fast_delay_min"] = cfg.awayFastDelayMin;
    JsonArray prArr = doc["away_presets"].to<JsonArray>();
    for (size_t i = 0; i < AppSettings::AWAY_PRESET_COUNT; ++i)
    {
        JsonObject p = prArr.add<JsonObject>();
        p["w"] = cfg.awayPresets[i].loadW;
        p["m"] = cfg.awayPresets[i].delayMin;
    }

    String out;
    serializeJson(doc, out);
    server_.send(200, "application/json", out);
}

void MonitorWebServer::handleSettingsPost()
{
    if (!requireAdmin())
        return;

    JsonDocument doc;
    DeserializationError err = deserializeJson(doc, server_.arg("plain"));
    if (err)
    {
        server_.send(400, "application/json", "{\"ok\":false,\"error\":\"Invalid JSON\"}");
        return;
    }

    const AppSettings prev = settings_.get();
    AppSettings next = prev;
    bool needReboot = false;
    bool passChanged = false;

    if (doc["wifi_ssid"].is<const char *>())
    {
        const char *v = doc["wifi_ssid"];
        if (strcmp(v, prev.wifiSsid) != 0)
            needReboot = true;
        strlcpy(next.wifiSsid, v, sizeof(next.wifiSsid));
    }
    const char *newWifiPass = doc["wifi_pass"] | "";
    if (newWifiPass[0] != '\0')
    {
        if (strcmp(newWifiPass, prev.wifiPass) != 0)
            needReboot = true;
        strlcpy(next.wifiPass, newWifiPass, sizeof(next.wifiPass));
    }

    const char *curAdminPass = doc["current_admin_pass"] | "";
    const char *newAdminPass = doc["admin_pass"] | "";
    const char *confAdminPass = doc["confirm_admin_pass"] | "";
    if (newAdminPass[0] != '\0' || confAdminPass[0] != '\0')
    {
        if (strcmp(curAdminPass, prev.adminPass) != 0)
        {
            server_.send(403, "application/json", "{\"ok\":false,\"error\":\"Невірний поточний пароль\"}");
            return;
        }
        if (strlen(newAdminPass) < 4)
        {
            server_.send(400, "application/json", "{\"ok\":false,\"error\":\"Новий пароль має містити мінімум 4 символи\"}");
            return;
        }
        if (strcmp(newAdminPass, confAdminPass) != 0)
        {
            server_.send(400, "application/json", "{\"ok\":false,\"error\":\"Нові паролі не збігаються\"}");
            return;
        }
        strlcpy(next.adminPass, newAdminPass, sizeof(next.adminPass));
        passChanged = true;
    }

    if (doc["ntp_server"].is<const char *>())
    {
        const char *v = doc["ntp_server"];
        if (v[0] != '\0' && strcmp(v, prev.ntpServer) != 0)
        {
            strlcpy(next.ntpServer, v, sizeof(next.ntpServer));
            needReboot = true;
        }
    }

    if (doc["hostname"].is<const char *>())
    {
        const char *v = doc["hostname"];
        if (strcmp(v, prev.hostname) != 0)
            needReboot = true;
        strlcpy(next.hostname, v, sizeof(next.hostname));
    }

    if (doc["slave_id"].is<int>())
    {
        const uint8_t v = static_cast<uint8_t>(doc["slave_id"].as<int>());
        if (v != prev.slaveId)
            needReboot = true;
        next.slaveId = v;
    }
    if (doc["baud_rate"].is<uint32_t>())
    {
        const uint32_t v = doc["baud_rate"].as<uint32_t>();
        if (v != prev.baudRate)
            needReboot = true;
        next.baudRate = v;
    }

    if (doc["batt_wh"].is<int>())
        next.batteryCapacityWh = static_cast<uint16_t>(doc["batt_wh"].as<int>());
    if (doc["reserve_soc"].is<int>())
        next.reserveSocPct = static_cast<uint8_t>(doc["reserve_soc"].as<int>());
    if (doc["tariff_day"].is<float>() || doc["tariff_day"].is<int>())
        next.tariffDay = doc["tariff_day"].as<float>();
    if (doc["tariff_night"].is<float>() || doc["tariff_night"].is<int>())
        next.tariffNight = doc["tariff_night"].as<float>();

    if (doc["tg_enabled"].is<bool>())
        next.tgEnabled = doc["tg_enabled"].as<bool>();
    if (doc["tg_token_clear"] | false)
    {
        next.tgToken[0] = '\0';
    }
    else
    {
        const char *newTok = doc["tg_token"] | "";
        if (newTok[0] != '\0')
            strlcpy(next.tgToken, newTok, sizeof(next.tgToken));
    }
    if (doc["tg_chat_ids"].is<const char *>())
        strlcpy(next.tgChatIds, doc["tg_chat_ids"].as<const char *>(), sizeof(next.tgChatIds));
    if (doc["tg_low_soc1"].is<int>())
        next.tgLowSoc1 = static_cast<uint8_t>(doc["tg_low_soc1"].as<int>());
    if (doc["tg_low_soc2"].is<int>())
        next.tgLowSoc2 = static_cast<uint8_t>(doc["tg_low_soc2"].as<int>());
    if (doc["tg_quiet_start"].is<int>())
        next.tgQuietStart = static_cast<uint8_t>(doc["tg_quiet_start"].as<int>());
    if (doc["tg_quiet_end"].is<int>())
        next.tgQuietEnd = static_cast<uint8_t>(doc["tg_quiet_end"].as<int>());

    if (doc["away_enabled"].is<bool>())
        next.awayEnabled = doc["away_enabled"].as<bool>();
    if (doc["away_auto"].is<bool>())
        next.awayAuto = doc["away_auto"].as<bool>();
    if (doc["away_max_load_w"].is<int>())
        next.awayMaxLoadW = static_cast<uint16_t>(doc["away_max_load_w"].as<int>());
    if (doc["away_delay_min"].is<int>())
        next.awayDelayMin = static_cast<uint8_t>(doc["away_delay_min"].as<int>());

    if (doc["away_fast_load_w"].is<int>())
        next.awayFastLoadW = static_cast<uint16_t>(doc["away_fast_load_w"].as<int>());
    if (doc["away_fast_delay_min"].is<int>())
        next.awayFastDelayMin = static_cast<uint8_t>(doc["away_fast_delay_min"].as<int>());
    if (doc["away_presets"].is<JsonArray>())
    {
        JsonArray arr = doc["away_presets"].as<JsonArray>();
        for (size_t i = 0; i < AppSettings::AWAY_PRESET_COUNT; ++i)
        {
            if (i < arr.size() && arr[i].is<JsonObject>())
            {
                next.awayPresets[i].loadW = static_cast<uint16_t>(arr[i]["w"] | 0);
                next.awayPresets[i].delayMin = static_cast<uint8_t>(arr[i]["m"] | 10);
            }
        }
    }

    if (!settings_.save(next))
    {
        server_.send(500, "application/json", "{\"ok\":false,\"error\":\"NVS write failed\"}");
        return;
    }

    JsonDocument resp;
    resp["ok"] = true;
    resp["reboot"] = needReboot;
    resp["pass_changed"] = passChanged;
    String out;
    serializeJson(resp, out);
    server_.send(200, "application/json", out);

    if (needReboot)
    {
        delay(400);
        ESP.restart();
    }
}

void MonitorWebServer::handleAwayGet()
{
    const AwayRuntimeState st = settings_.getAwayState();
    JsonDocument doc;
    doc["away_enabled"] = st.effectiveAway;
    doc["away_auto"] = st.autoEnabled;
    doc["presence_known"] = st.presenceKnown;
    doc["presence_home"] = st.presenceHome;
    doc["override"] = static_cast<uint8_t>(st.overrideMode);
    doc["away_max_load_w"] = st.maxLoadW;
    doc["away_delay_min"] = st.delayMin;
    doc["away_fast_load_w"] = st.fastLoadW;
    doc["away_fast_delay_min"] = st.fastDelayMin;
    String out;
    serializeJson(doc, out);
    server_.send(200, "application/json", out);
}

void MonitorWebServer::handleAwayPost()
{
    if (!requireAdmin())
        return;

    if (server_.hasArg("auto"))
    {
        settings_.clearAwayOverride();
        handleAwayGet();
        return;
    }

    const AwayRuntimeState cur = settings_.getAwayState();
    bool targetState = cur.effectiveAway;
    uint16_t targetW = 0;
    uint8_t targetM = 0;

    if (server_.hasArg("toggle"))
    {
        targetState = !cur.effectiveAway;
    }
    else if (server_.hasArg("enabled"))
    {
        const String v = server_.arg("enabled");
        targetState = (v == "1" || v == "true" || v == "on");
    }
    else if (server_.hasArg("plain") && server_.arg("plain").length() > 0)
    {
        JsonDocument doc;
        if (deserializeJson(doc, server_.arg("plain")) == DeserializationError::Ok)
        {
            if (doc["auto"] | false)
            {
                settings_.clearAwayOverride();
                handleAwayGet();
                return;
            }
            if (doc["enabled"].is<bool>())
                targetState = doc["enabled"].as<bool>();
            if (doc["max_load_w"].is<int>())
                targetW = static_cast<uint16_t>(doc["max_load_w"].as<int>());
            if (doc["delay_min"].is<int>())
                targetM = static_cast<uint8_t>(doc["delay_min"].as<int>());
        }
    }

    settings_.setAway(targetState, targetW, targetM);
    handleAwayGet();
}

void MonitorWebServer::handlePresencePost()
{
    if (!requireAdmin())
        return;

    bool hasHome = false;
    bool isHome = true;

    if (server_.hasArg("home"))
    {
        const String v = server_.arg("home");
        isHome = (v == "1" || v == "true" || v == "yes");
        hasHome = true;
    }
    else if (server_.hasArg("plain") && server_.arg("plain").length() > 0)
    {
        JsonDocument doc;
        if (deserializeJson(doc, server_.arg("plain")) == DeserializationError::Ok &&
            doc["home"].is<bool>())
        {
            isHome = doc["home"].as<bool>();
            hasHome = true;
        }
    }

    if (!hasHome)
    {
        server_.send(400, "application/json", "{\"ok\":false,\"error\":\"Missing home boolean\"}");
        return;
    }

    settings_.updatePresence(isHome);
    handleAwayGet();
}

void MonitorWebServer::handleTelegramTest()
{
    if (!requireAdmin())
        return;

    const AppSettings cfg = settings_.get();
    if (cfg.tgToken[0] == '\0' || !tgBot_.hasUsers())
    {
        server_.send(400, "application/json", "{\"ok\":false,\"error\":\"Спочатку збережіть Bot Token і підключіть хоча б одного користувача\"}");
        return;
    }
    tgBot_.requestTestMessage();
    server_.send(200, "application/json", "{\"ok\":true}");
}

void MonitorWebServer::handleTelegramUsersGet()
{
    if (!requireAdmin())
        return;
    server_.send(200, "application/json", tgBot_.buildUsersJson());
}

void MonitorWebServer::handleTelegramInvitePost()
{
    if (!requireAdmin())
        return;

    const AppSettings cfg = settings_.get();
    if (cfg.tgToken[0] == '\0')
    {
        server_.send(400, "application/json", "{\"ok\":false,\"error\":\"Спочатку збережіть Bot Token\"}");
        return;
    }

    TgRole role = TgRole::User;
    if (server_.hasArg("role"))
    {
        const String r = server_.arg("role");
        if (r == "admin" || r == "Admin")
            role = TgRole::Admin;
    }
    else if (server_.hasArg("plain") && server_.arg("plain").length() > 0)
    {
        JsonDocument doc;
        if (deserializeJson(doc, server_.arg("plain")) == DeserializationError::Ok)
        {
            const char *r = doc["role"] | "user";
            if (strcmp(r, "admin") == 0 || strcmp(r, "Admin") == 0)
                role = TgRole::Admin;
        }
    }

    const bool bootstrap = !tgBot_.hasUsers();
    const TgInviteResult inv = tgBot_.createInvite(role);

    JsonDocument resp;
    resp["ok"] = inv.ok;
    resp["role"] = (inv.role == TgRole::Admin) ? "admin" : "user";
    resp["bootstrap"] = bootstrap;
    resp["ttl_sec"] = inv.ttlSec;
    resp["token"] = inv.token;
    resp["bot_username"] = inv.botUsername;
    resp["url"] = inv.url;
    resp["tg_enabled"] = cfg.tgEnabled;

    String out;
    serializeJson(resp, out);
    server_.send(inv.ok ? 200 : 500, "application/json", out);
}

void MonitorWebServer::handleTelegramUserDeletePost()
{
    if (!requireAdmin())
        return;

    bool resetAll = false;
    int64_t chatId = 0;

    if (server_.hasArg("reset_all"))
    {
        const String v = server_.arg("reset_all");
        resetAll = (v == "1" || v == "true");
    }
    else if (server_.hasArg("chat_id"))
    {
        chatId = static_cast<int64_t>(strtoll(server_.arg("chat_id").c_str(), nullptr, 10));
    }
    else if (server_.hasArg("plain") && server_.arg("plain").length() > 0)
    {
        JsonDocument doc;
        if (deserializeJson(doc, server_.arg("plain")) == DeserializationError::Ok)
        {
            resetAll = (doc["reset_all"] | false);
            if (!resetAll)
            {
                if (doc["chat_id"].is<const char *>())
                    chatId = static_cast<int64_t>(strtoll(doc["chat_id"].as<const char *>(), nullptr, 10));
                else if (doc["chat_id"].is<int64_t>())
                    chatId = doc["chat_id"].as<int64_t>();
            }
        }
    }

    if (resetAll)
    {
        tgBot_.resetAllUsers();
        server_.send(200, "application/json", "{\"ok\":true,\"reset_all\":true}");
        return;
    }

    if (chatId == 0)
    {
        server_.send(400, "application/json", "{\"ok\":false,\"error\":\"Missing chat_id\"}");
        return;
    }

    if (!tgBot_.removeUserFromWeb(chatId))
    {
        server_.send(404, "application/json", "{\"ok\":false,\"error\":\"Користувача не знайдено\"}");
        return;
    }
    server_.send(200, "application/json", "{\"ok\":true}");
}

void MonitorWebServer::handleSystemReboot()
{
    if (!requireAdmin())
        return;
    server_.send(200, "application/json", "{\"ok\":true}");
    delay(300);
    ESP.restart();
}

void MonitorWebServer::handleSystemResetStats()
{
    if (!requireAdmin())
        return;
    inverter_.resetStats();
    server_.send(200, "application/json", "{\"ok\":true}");
}

void MonitorWebServer::handleSystemResetPassword()
{
    if (!requireAdmin())
        return;

    AppSettings next = settings_.get();
    strlcpy(next.adminPass, "admin", sizeof(next.adminPass));
    if (!settings_.save(next))
    {
        server_.send(500, "application/json", "{\"ok\":false,\"error\":\"NVS write failed\"}");
        return;
    }
    server_.send(200, "application/json", "{\"ok\":true}");
}

void MonitorWebServer::handleSystemFactoryReset()
{
    if (!requireAdmin())
        return;
    tgBot_.clearUsers();
    settings_.factoryReset();
    server_.send(200, "application/json", "{\"ok\":true}");
    delay(300);
    ESP.restart();
}

void MonitorWebServer::handleOtaPage()
{
    if (!requireAdmin())
        return;
    sendGzipAsset("text/html; charset=utf-8", ASSET_OTA_HTML, ASSET_OTA_HTML_LEN, ASSET_OTA_HTML_ETAG);
}

void MonitorWebServer::handleOtaUpload()
{
    HTTPUpload &upload = server_.upload();

    if (upload.status == UPLOAD_FILE_START)
    {
        const AppSettings cfg = settings_.get();
        otaAuthorized_ = server_.authenticate("admin", cfg.adminPass);
        otaSuccess_ = false;
        otaError_ = "";

        if (!otaAuthorized_)
            return;

        inverter_.setPaused(true);
        tgBot_.setPaused(true);

        size_t expectedSize = UPDATE_SIZE_UNKNOWN;
        if (server_.hasArg("size"))
        {
            const long parsed = server_.arg("size").toInt();
            if (parsed > 0)
                expectedSize = static_cast<size_t>(parsed);
        }

        yield();
        if (!Update.begin(expectedSize, U_FLASH))
        {
            otaError_ = Update.errorString();
            inverter_.setPaused(false);
            tgBot_.setPaused(false);
        }
    }
    else if (upload.status == UPLOAD_FILE_WRITE)
    {
        if (!otaAuthorized_ || !Update.isRunning())
            return;
        yield();
        if (Update.write(upload.buf, upload.currentSize) != upload.currentSize)
            otaError_ = Update.errorString();
    }
    else if (upload.status == UPLOAD_FILE_END)
    {
        if (!otaAuthorized_)
            return;
        yield();
        if (Update.end(true))
        {
            otaSuccess_ = true;
        }
        else
        {
            otaError_ = Update.errorString();
            inverter_.setPaused(false);
            tgBot_.setPaused(false);
        }
    }
    else if (upload.status == UPLOAD_FILE_ABORTED)
    {
        if (Update.isRunning())
            Update.abort();
        otaSuccess_ = false;
        otaError_ = "Upload aborted";
        inverter_.setPaused(false);
        tgBot_.setPaused(false);
    }
}

void MonitorWebServer::handleOtaComplete()
{
    if (!requireAdmin())
        return;

    const bool ok = otaSuccess_ && !Update.hasError() && otaError_.isEmpty();
    otaSuccess_ = false;

    server_.sendHeader("Connection", "close");
    if (ok)
    {
        server_.send(200, "text/plain", "Update Success! Rebooting...");
        delay(300);
        ESP.restart();
    }
    else
    {
        inverter_.setPaused(false);
        tgBot_.setPaused(false);
        String msg = otaError_.isEmpty() ? "No firmware file received" : otaError_;
        server_.send(500, "text/plain", "Update Failed: " + msg);
    }
}

void MonitorWebServer::handleTelemetry()
{
    const InverterTelemetry t = inverter_.getSnapshot();
    const TrackerSnapshot s = inverter_.getTrackerSnapshot();
    const AwayRuntimeState away = settings_.getAwayState();
    const TelegramStatus tg = tgBot_.getStatus();

    const uint16_t gridVa = (InverterTelemetry::MAIN_COUNT > 17) ? t.rawMain[17] : 0;
    const uint16_t loadVa = (InverterTelemetry::MAIN_COUNT > 18) ? t.rawMain[18] : 0;
    const uint16_t loadVar = (InverterTelemetry::MAIN_COUNT > 22) ? t.rawMain[22] : 0;

    JsonDocument doc;
    doc["valid"] = t.valid;
    doc["work_state"] = t.workState;
    doc["work_state_str"] = workStateToStr(t.workState);
    doc["battery_v"] = t.batteryVoltage;
    doc["inverter_v"] = t.inverterVoltage;
    doc["grid_v"] = t.gridVoltage;
    doc["bus_v"] = t.busVoltage;
    doc["inverter_i"] = t.inverterCurrent;
    doc["grid_i"] = t.gridCurrent;
    doc["inverter_w"] = t.inverterPowerW;
    doc["grid_w"] = t.gridPowerW;
    doc["grid_va"] = gridVa;
    doc["load_w"] = t.loadPowerW;
    doc["load_va"] = loadVa;
    doc["load_var"] = loadVar;
    doc["load_pct"] = t.loadPercent;
    doc["temp_ac"] = t.acRadiatorTempC;
    doc["temp_tr"] = t.transformerTempC;
    doc["temp_dc"] = t.dcRadiatorTempC;
    doc["battery_w"] = t.batteryPowerW;
    doc["battery_i_raw"] = t.batteryCurrentRaw;

    doc["bms_valid"] = t.bmsValid;
    doc["bms_soc"] = t.bmsSoc;
    doc["bms_soh"] = t.bmsSoh;
    doc["chg_temp_valid"] = t.chgTempValid;
    doc["chg_rad_temp"] = t.chgRadiatorTempC;
    doc["chg_ext_temp"] = t.chgExternalTempC;

    doc["fault_valid"] = t.faultValid;
    doc["err1"] = t.errorMask[0];
    doc["err2"] = t.errorMask[1];
    doc["err3"] = t.errorMask[2];
    doc["warn1"] = t.warningMask[0];
    doc["warn2"] = t.warningMask[1];

    doc["today_load_kwh"] = s.today.loadWh / 1000.0f;
    doc["today_grid_kwh"] = s.today.gridImportWh / 1000.0f;
    doc["today_chg_kwh"] = s.today.battChargeWh / 1000.0f;
    doc["today_dis_kwh"] = s.today.battDischargeWh / 1000.0f;
    doc["today_batt_min"] = s.today.onBatterySec / 60;
    doc["today_cost"] = s.todayCost;
    doc["tariff_active"] = s.tariffActive;
    doc["mode_dur_s"] = s.modeDurationSec;
    doc["mode_since"] = s.modeSinceEpoch;
    doc["time_synced"] = s.timeSynced;
    doc["est_min"] = s.estMinutes;
    doc["est_dir"] = s.estDirection;
    doc["est_eta"] = s.estEtaEpoch;

    doc["away_enabled"] = away.effectiveAway;
    doc["away_auto"] = away.autoEnabled;
    doc["presence_known"] = away.presenceKnown;
    doc["presence_home"] = away.presenceHome;
    doc["away_override"] = static_cast<uint8_t>(away.overrideMode);
    doc["presence_age_s"] = away.presenceKnown
                                ? static_cast<int32_t>((millis() - away.lastSeenMs) / 1000)
                                : -1;

    doc["tg_sent"] = tg.sentCount;
    doc["tg_err"] = tg.errCount;
    doc["tg_last_err"] = tg.lastError;

    doc["ok_count"] = t.okCount;
    doc["err_count"] = t.errCount;
    doc["last_error"] = modbusErrorToStr(t.lastError);
    doc["exc_code"] = t.lastExceptionCode;
    doc["last_rx_hex"] = t.lastRxHex;

    doc["rssi"] = (WiFi.status() == WL_CONNECTED) ? WiFi.RSSI() : 0;
    doc["hostname"] = settings_.get().hostname;
    doc["uptime_s"] = millis() / 1000;
    doc["free_heap"] = ESP.getFreeHeap();

    String out;
    serializeJson(doc, out);
    server_.send(200, "application/json", out);
}

void MonitorWebServer::handleRaw()
{
    const InverterTelemetry t = inverter_.getSnapshot();

    JsonDocument doc;
    doc["main_start"] = InverterTelemetry::MAIN_START;
    JsonArray mainArr = doc["main"].to<JsonArray>();
    for (uint16_t i = 0; i < InverterTelemetry::MAIN_COUNT; ++i)
        mainArr.add(t.rawMain[i]);

    doc["batt_start"] = InverterTelemetry::BATT_START;
    JsonArray battArr = doc["batt"].to<JsonArray>();
    for (uint16_t i = 0; i < InverterTelemetry::BATT_COUNT; ++i)
        battArr.add(t.rawBatt[i]);

    doc["bms_start"] = InverterTelemetry::BMS_START;
    doc["bms_valid"] = t.bmsValid;
    JsonArray bmsArr = doc["bms"].to<JsonArray>();
    for (uint16_t i = 0; i < InverterTelemetry::BMS_COUNT; ++i)
        bmsArr.add(t.rawBms[i]);

    doc["chg_start"] = InverterTelemetry::CHG_START;
    doc["chg_valid"] = t.chgTempValid;
    JsonArray chgArr = doc["chg"].to<JsonArray>();
    for (uint16_t i = 0; i < InverterTelemetry::CHG_COUNT; ++i)
        chgArr.add(t.rawChg[i]);

    doc["fault_start"] = InverterTelemetry::FAULT_START;
    doc["fault_valid"] = t.faultValid;
    JsonArray faultArr = doc["fault"].to<JsonArray>();
    for (uint16_t i = 0; i < InverterTelemetry::FAULT_COUNT; ++i)
        faultArr.add(t.rawFault[i]);

    String out;
    serializeJson(doc, out);
    server_.send(200, "application/json", out);
}

void MonitorWebServer::handleHistory()
{
    server_.send(200, "application/json", inverter_.buildHistoryJson());
}

void MonitorWebServer::handleStats()
{
    server_.send(200, "application/json", inverter_.buildStatsJson());
}

void MonitorWebServer::handleStatsCsv()
{
    server_.sendHeader("Content-Disposition", "attachment; filename=\"must-energy-stats.csv\"");
    server_.send(200, "text/csv; charset=utf-8", inverter_.buildStatsCsv());
}