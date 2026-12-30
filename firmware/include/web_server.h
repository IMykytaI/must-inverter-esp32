#pragma once
#include <WebServer.h>
#include "must_inverter.h"
#include "settings_manager.h"
#include "telegram_bot.h"

class MonitorWebServer
{
public:
    MonitorWebServer(uint16_t port, MustInverter &inverter, SettingsManager &settings, TelegramBot &tgBot);

    void begin(bool apMode);
    void handleClient();

private:
    WebServer server_;
    MustInverter &inverter_;
    SettingsManager &settings_;
    TelegramBot &tgBot_;
    bool apMode_ = false;

    bool otaAuthorized_ = false;
    bool otaSuccess_ = false;
    String otaError_;

    bool requireAdmin();
    void sendGzipAsset(const char *contentType, const uint8_t *data, size_t len, const char *etag);

    void handleCommonCss();
    void handleRoot();
    void handleDevPage();
    void handleSettingsPage();
    void handleStatsPage();
    void handleTelemetry();
    void handleRaw();
    void handleHistory();
    void handleStats();
    void handleStatsCsv();
    void handleSettingsGet();
    void handleSettingsPost();
    void handleAwayGet();
    void handleAwayPost();
    void handlePresencePost();
    void handleTelegramTest();
    void handleTelegramUsersGet();
    void handleTelegramInvitePost();
    void handleTelegramUserDeletePost();
    void handleSystemReboot();
    void handleSystemResetStats();
    void handleSystemResetPassword();
    void handleSystemFactoryReset();
    void handleOtaPage();
    void handleOtaUpload();
    void handleOtaComplete();
};