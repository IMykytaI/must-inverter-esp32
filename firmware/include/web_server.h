#pragma once
#include <WebServer.h>
#include <atomic>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include "must_inverter.h"
#include "settings_manager.h"
#include "telegram_bot.h"
#include "outage_schedule.h"
#include "i18n.h"

class MonitorWebServer
{
public:
    MonitorWebServer(uint16_t port, MustInverter &inverter, SettingsManager &settings, TelegramBot &tgBot, OutageSchedule &outage);

    void begin(bool apMode);
    void handleClient();

private:
    WebServer server_;
    MustInverter &inverter_;
    SettingsManager &settings_;
    TelegramBot &tgBot_;
    OutageSchedule &outage_;
    bool apMode_ = false;

    bool otaAuthorized_ = false;
    bool otaSuccess_ = false;
    String otaError_;

    enum class GhOtaPhase : uint8_t
    {
        Idle = 0,
        Waiting = 1,
        Downloading = 2,
        Rebooting = 3,
        Error = 4
    };

    struct GhOtaStatus
    {
        GhOtaPhase phase = GhOtaPhase::Idle;
        uint32_t written = 0;
        uint32_t total = 0;
        char tag[24] = "";
        char message[96] = "";
    };

    mutable SemaphoreHandle_t otaMutex_;
    std::atomic<bool> ghOtaRunning_{false};
    GhOtaStatus ghOtaStatus_;

    bool requireAdmin();
    void sendGzipAsset(const char *contentType, const uint8_t *data, size_t len, const char *etag);
    void sendJsonError(int code, I18n::StrId msgId);
    void handleI18nJs();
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
    void handleOtaInfo();
    void handleOtaStatus();
    void handleOtaGithubPost();
    void handleOtaRollbackPost();

    void setGhOtaStatus(GhOtaPhase phase, uint32_t written, uint32_t total, const char *msg, const char *tag = nullptr);
    static bool isValidGithubAssetUrl(const char *url);
    static bool isValidMd5Hex(const char *md5);
    static const char *ghOtaPhaseToStr(GhOtaPhase phase);
    static void ghOtaTaskEntry(void *param);
    void runGithubOta(const char *url, const char *tag, const char *md5);
};