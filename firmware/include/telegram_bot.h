#pragma once
#include <Arduino.h>
#include <atomic>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include "must_inverter.h"
#include "settings_manager.h"

struct TelegramStatus
{
    bool configured = false;
    bool enabled = false;
    bool lastOk = false;
    uint32_t sentCount = 0;
    uint32_t errCount = 0;
    char lastError[64] = "";
};

class TelegramBot
{
public:
    TelegramBot(MustInverter &inverter, SettingsManager &settings);

    void begin();
    void setPaused(bool paused);
    void requestTestMessage();
    TelegramStatus getStatus() const;

private:
    static constexpr size_t MAX_CHAT_IDS = 6;
    static constexpr uint32_t POLL_UPDATES_MS = 3000;
    static constexpr uint32_t OVERLOAD_DELAY_MS = 30000;
    static constexpr uint32_t OVERLOAD_COOLDOWN_MS = 900000;
    static constexpr uint32_t RS485_OFFLINE_MS = 120000;
    static constexpr uint32_t AWAY_COOLDOWN_MS = 1800000;

    MustInverter &inverter_;
    SettingsManager &settings_;

    mutable SemaphoreHandle_t statusMutex_;
    TelegramStatus status_;

    std::atomic<bool> paused_{false};
    std::atomic<bool> testRequested_{false};

    bool offsetSynced_ = false;
    bool commandsRegistered_ = false;
    int64_t nextUpdateId_ = 0;
    uint32_t lastPollMs_ = 0;

    bool baselineReady_ = false;
    bool confirmedOnBatt_ = false;
    bool lastEffectiveAway_ = false;

    bool lowSoc1Sent_ = false;
    bool lowSoc2Sent_ = false;
    bool wasDischarged_ = false;

    uint16_t lastErrMask_[3] = {0, 0, 0};
    bool faultActive_ = false;
    bool overheatSent_ = false;
    uint32_t overloadSinceMs_ = 0;
    uint32_t lastOverloadMsgMs_ = 0;

    bool rs485OfflineSent_ = false;
    uint32_t rs485LostSinceMs_ = 0;

    uint32_t awayHighSinceMs_ = 0;
    uint32_t lastAwayAlertMs_ = 0;

    static void taskEntry(void *param);
    void taskLoop();

    void checkAlerts(const AppSettings &cfg);
    void pollUpdates(const AppSettings &cfg);
    void registerCommands(const AppSettings &cfg);
    void handleCommand(const AppSettings &cfg, int64_t chatId, const String &rawText);
    void handleCallback(const AppSettings &cfg, int64_t chatId, int64_t msgId, const char *cbId, const String &data);

    bool sendMessage(const AppSettings &cfg, int64_t chatId, const String &text, bool silent, const char *replyMarkupJson = nullptr);
    bool editMessageText(const AppSettings &cfg, int64_t chatId, int64_t msgId, const String &text, const char *replyMarkupJson = nullptr);
    void answerCallbackQuery(const AppSettings &cfg, const char *cbId, const char *toastText = nullptr);
    void broadcast(const AppSettings &cfg, const String &text, bool silent, const char *replyMarkupJson = nullptr);

    String buildStatusMessage(const AppSettings &cfg) const;
    String buildTodayMessage(const AppSettings &cfg) const;
    String buildAwayMenuMessage() const;
    String buildHelpMessage(const AppSettings &cfg) const;

    static size_t parseChatIds(const char *csv, int64_t *out, size_t maxCount);
    static bool isChatAllowed(const char *csv, int64_t chatId);
    static bool isQuietHour(const AppSettings &cfg);
    static String fmtDuration(uint32_t sec);
    static String fmtEtaClock(uint32_t etaEpoch);

    void recordResult(bool ok, const char *errMsg);
};