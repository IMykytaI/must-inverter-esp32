#pragma once
#include <Arduino.h>
#include <atomic>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include "must_inverter.h"
#include "settings_manager.h"
#include "outage_schedule.h"
#include "i18n.h"

enum class TgRole : uint8_t
{
    None = 0,
    User = 1,
    Admin = 2,
    Owner = 3 // Primary admin — protected from removal by other admins
};

struct TgInviteResult
{
    bool ok = false;
    TgRole role = TgRole::User;
    uint32_t ttlSec = 0;
    char botUsername[36] = "";
    char token[33] = "";
    char url[96] = "";
};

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
    TelegramBot(MustInverter &inverter, SettingsManager &settings, OutageSchedule &outage);

    void begin();
    void setPaused(bool paused);
    bool isBusy() const;
    void requestTestMessage();
    TelegramStatus getStatus() const;

    // Helpers for WebServer (/settings and /api/telegram/*)
    bool hasUsers() const;
    bool hasOwner() const;
    size_t getUserCount() const;
    String getBotUsername() const;
    TgInviteResult createInvite(TgRole role);
    String buildUsersJson() const;
    bool removeUserFromWeb(int64_t targetChatId);
    void resetAllUsers(); // Writes count=0 to NVS to prevent legacy CSV re-migration
    void clearUsers();    // Full wipe of NVS namespace "must_tg" (for Factory Reset)

private:
    static constexpr size_t MAX_USERS = 10;
    static constexpr size_t INVITE_TOKEN_BYTES = 16;
    static constexpr size_t INVITE_TOKEN_LEN = INVITE_TOKEN_BYTES * 2;
    static constexpr uint32_t INVITE_TTL_MS = 900000UL; // 15 min
    static constexpr uint32_t GET_ME_RETRY_MS = 30000UL;
    static constexpr uint32_t DENIED_REPLY_COOLDOWN_MS = 5000UL;

    static constexpr uint32_t POLL_UPDATES_MS = 3000;
    static constexpr uint32_t OVERLOAD_DELAY_MS = 30000;
    static constexpr uint32_t OVERLOAD_COOLDOWN_MS = 900000;
    static constexpr uint32_t RS485_OFFLINE_MS = 120000;
    static constexpr uint32_t AWAY_COOLDOWN_MS = 1800000;
    static constexpr uint32_t AWAY_FAST_COOLDOWN_MS = 600000;

    // Legacy V1 NVS layout for seamless migration
    struct __attribute__((packed)) TgUserEntryV1
    {
        int64_t chatId;
        uint8_t role;
        char label[24];
    };

    struct __attribute__((packed)) TgUserStoreV1
    {
        uint8_t version;
        uint8_t count;
        TgUserEntryV1 entries[MAX_USERS];
    };

    // Current V2 NVS layout (stores per-user ISO language code; "" = Auto)
    struct __attribute__((packed)) TgUserEntry
    {
        int64_t chatId;
        uint8_t role;
        char label[24];
        char lang[4]; // "" = Auto (device language), or ISO code like "uk", "en"
    };

    struct __attribute__((packed)) TgUserStore
    {
        uint8_t version;
        uint8_t count;
        TgUserEntry entries[MAX_USERS];
    };

    struct InviteSlot
    {
        bool active = false;
        TgRole role = TgRole::User;
        uint32_t createdAtMs = 0;
        char token[INVITE_TOKEN_LEN + 1] = "";
    };

    enum class InviteResult : uint8_t
    {
        Invalid = 0,
        Added = 1,
        Upgraded = 2,
        AlreadyHigher = 3,
        ListFull = 4
    };

    MustInverter &inverter_;
    SettingsManager &settings_;
    OutageSchedule &outage_;

    mutable SemaphoreHandle_t statusMutex_;
    mutable SemaphoreHandle_t dataMutex_;
    TelegramStatus status_;

    TgUserEntry users_[MAX_USERS] = {};
    size_t userCount_ = 0;
    InviteSlot invites_[2] = {}; // [0] = User, [1] = Admin
    char botUsername_[36] = "";
    char lastToken_[65] = "";
    char lastLang_[4] = "";

    std::atomic<bool> paused_{false};
    std::atomic<bool> busy_{false};
    std::atomic<bool> testRequested_{false};

    bool offsetSynced_ = false;
    bool commandsRegistered_ = false;
    int64_t nextUpdateId_ = 0;
    uint32_t lastPollMs_ = 0;
    uint32_t lastGetMeAttemptMs_ = 0;
    uint32_t lastDeniedReplyMs_ = 0;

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
    uint32_t awayFastSinceMs_ = 0;
    uint32_t lastAwayFastAlertMs_ = 0;
    uint32_t lastWarnedOutageEpoch_ = 0;

    static void taskEntry(void *param);
    void taskLoop();

    void loadUsers();
    bool saveUsersLocked();
    bool hasOwnerLocked() const;
    int findUserIndexLocked(int64_t chatId) const;
    TgRole getUserRole(int64_t chatId) const;
    void getUserLangCode(int64_t chatId, char *out, size_t outSize) const;
    bool setUserLangCode(int64_t chatId, const char *code);
    uint8_t getUserLangId(const AppSettings &cfg, int64_t chatId) const;

    InviteResult consumeInviteAndAddUser(int64_t chatId, const char *label, const char *token,
                                         TgRole &outGrantedRole, int64_t &outOwnerId);
    bool removeUserByActor(int64_t actorChatId, int64_t targetChatId, char *outLabel, size_t labelSize);
    bool leaveUser(int64_t chatId, char *outLabel, size_t labelSize, int64_t &outOwnerId);

    void checkAlerts(const AppSettings &cfg);
    void fetchBotUsername(const AppSettings &cfg);
    void pollUpdates(const AppSettings &cfg);
    void registerCommands(const AppSettings &cfg);
    void syncChatCommands(const AppSettings &cfg, int64_t chatId, TgRole role, const char *userLangCode);
    void deleteChatCommands(const AppSettings &cfg, int64_t chatId);
    void handleCommand(const AppSettings &cfg, int64_t chatId, bool isPrivate,
                       const char *label, const String &rawText);
    void handleCallback(const AppSettings &cfg, int64_t chatId, int64_t msgId,
                        const char *cbId, const String &data);

    bool sendMessage(const AppSettings &cfg, int64_t chatId, const String &text, bool silent, const char *replyMarkupJson = nullptr);
    bool editMessageText(const AppSettings &cfg, int64_t chatId, int64_t msgId, const String &text, const char *replyMarkupJson = nullptr);
    void answerCallbackQuery(const AppSettings &cfg, const char *cbId, const char *toastText = nullptr);
    void broadcastStr(const AppSettings &cfg, bool silent, I18n::StrId id);

    // Lazily builds localized payload at most once per unique language among subscribers
    template <typename Fn>
    void broadcastByLang(const AppSettings &cfg, bool silent, Fn &&builder)
    {
        struct Target
        {
            int64_t chatId;
            uint8_t langId;
            bool done;
        };
        Target targets[MAX_USERS];
        size_t n = 0;
        const uint8_t defaultLang = I18n::resolveLangId(cfg.lang);

        if (xSemaphoreTake(dataMutex_, pdMS_TO_TICKS(150)) == pdTRUE)
        {
            n = userCount_;
            for (size_t i = 0; i < n; ++i)
            {
                targets[i].chatId = users_[i].chatId;
                targets[i].langId = resolveUserLangId(users_[i].lang, defaultLang);
                targets[i].done = false;
            }
            xSemaphoreGive(dataMutex_);
        }

        bool firstSent = true;
        for (size_t i = 0; i < n; ++i)
        {
            if (paused_.load())
                break;
            if (targets[i].done)
                continue;

            const uint8_t lid = targets[i].langId;
            String text;
            String markup;
            builder(lid, text, markup);
            const char *kb = (markup.length() > 0) ? markup.c_str() : nullptr;

            for (size_t j = i; j < n; ++j)
            {
                if (paused_.load())
                    break;
                if (!targets[j].done && targets[j].langId == lid)
                {
                    targets[j].done = true;
                    if (!firstSent)
                        vTaskDelay(pdMS_TO_TICKS(50));
                    firstSent = false;
                    sendMessage(cfg, targets[j].chatId, text, silent, kb);
                }
            }
        }
    }

    void sendInviteLink(const AppSettings &cfg, int64_t chatId, int64_t msgId, bool editMsg, TgRole role, uint8_t langId);
    void buildUsersMessageAndKeyboard(TgRole actorRole, int64_t actorChatId, uint8_t langId, String &outText, String &outMarkup) const;

    String buildStatusMessage(const AppSettings &cfg, uint8_t langId) const;
    String buildTodayMessage(const AppSettings &cfg, uint8_t langId) const;
    String buildAwayMenuMessage(uint8_t langId) const;
    String buildLangMenuMessage(const AppSettings &cfg, const char *curLangCode, uint8_t langId) const;
    String buildHelpMessage(const AppSettings &cfg, TgRole role, uint8_t langId) const;

    String buildStatusKeyboard(const AppSettings &cfg, TgRole role, uint8_t langId) const;
    String buildAwayKeyboard(const AppSettings &cfg, const AwayRuntimeState &st, uint8_t langId) const;
    String buildAwayQuickKeyboard(const AppSettings &cfg, const AwayRuntimeState &st, bool isEmergency, uint8_t langId) const;
    String buildLangKeyboard(const AppSettings &cfg, const char *curLangCode, uint8_t langId) const;
    static String buildInviteMenuKeyboard(uint8_t langId);
    static String buildScheduleKeyboard(uint8_t langId);

    static bool isAdminRole(TgRole role);
    static uint8_t resolveUserLangId(const char *userLangCode, uint8_t defaultLangId);
    static const char *roleToStr(TgRole role);
    static const char *roleToLabel(TgRole role, uint8_t langId);
    static const char *roleIcon(TgRole role);
    static size_t parseChatIds(const char *csv, int64_t *out, size_t maxCount);
    static void generateHexToken(char *out, size_t byteLen);
    static bool isValidHexToken(const char *s, size_t expectedLen);
    static bool constantTimeEq(const char *a, const char *b, size_t len);
    static void copyUtf8Safe(char *dst, size_t dstSize, const char *src);
    static bool isQuietHour(const AppSettings &cfg);
    static String fmtDuration(uint32_t sec, uint8_t langId);
    static String fmtEtaClock(uint32_t etaEpoch, uint8_t langId);
    static String fmtClockHm(uint32_t epoch);

    void recordResult(bool ok, const char *errMsg);
};