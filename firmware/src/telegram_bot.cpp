#include "telegram_bot.h"
#include "config.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <esp_idf_version.h>
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0)
#include <esp_random.h>
#else
#include <esp_system.h>
#endif
#include <time.h>
#include <stdlib.h>
#include <ctype.h>

namespace
{
    using S = I18n::StrId;

    constexpr const char *TG_NVS_NAMESPACE = "must_tg";
    constexpr const char *TG_NVS_USERS_KEY = "users";
    constexpr uint8_t TG_STORE_VERSION_V1 = 1;
    constexpr uint8_t TG_STORE_VERSION = 2;

    constexpr uint32_t MIN_VALID_EPOCH = 1704067200UL;
    constexpr int HTTP_CONNECT_MS = 5000;
    constexpr int HTTP_READ_MS = 13000;
    constexpr uint32_t TLS_TIMEOUT_SEC = 13;
    constexpr size_t MAX_RESPONSE_SIZE = 16384;
    constexpr int16_t OVERHEAT_RAD_C = 65;
    constexpr int16_t OVERHEAT_TR_C = 75;
    constexpr uint8_t SOC_HYSTERESIS = 5;

    void appendCmd(JsonArray &arr, const char *cmd, const char *desc)
    {
        JsonObject o = arr.add<JsonObject>();
        o["command"] = cmd;
        o["description"] = desc;
    }
}

TelegramBot::TelegramBot(MustInverter &inverter, SettingsManager &settings, OutageSchedule &outage)
    : inverter_(inverter), settings_(settings), outage_(outage)
{
    statusMutex_ = xSemaphoreCreateMutex();
    dataMutex_ = xSemaphoreCreateMutex();
}

void TelegramBot::begin()
{
    loadUsers();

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

bool TelegramBot::isBusy() const
{
    return busy_.load();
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

bool TelegramBot::isAdminRole(TgRole role)
{
    return (role == TgRole::Admin || role == TgRole::Owner);
}

uint8_t TelegramBot::resolveUserLangId(const char *userLangCode, uint8_t defaultLangId)
{
    if (userLangCode && userLangCode[0] != '\0')
    {
        const int idx = I18n::findLangIndex(userLangCode);
        if (idx >= 0)
            return static_cast<uint8_t>(idx);
    }
    return defaultLangId;
}

const char *TelegramBot::roleToStr(TgRole role)
{
    switch (role)
    {
    case TgRole::Owner:
        return "Owner";
    case TgRole::Admin:
        return "Admin";
    case TgRole::User:
        return "User";
    default:
        return "None";
    }
}

const char *TelegramBot::roleToLabel(TgRole role, uint8_t langId)
{
    switch (role)
    {
    case TgRole::Owner:
        return I18n::str(langId, S::ROLE_OWNER);
    case TgRole::Admin:
        return I18n::str(langId, S::ROLE_ADMIN);
    case TgRole::User:
        return I18n::str(langId, S::ROLE_USER);
    default:
        return I18n::str(langId, S::ROLE_NONE);
    }
}

const char *TelegramBot::roleIcon(TgRole role)
{
    switch (role)
    {
    case TgRole::Owner:
        return "👑";
    case TgRole::Admin:
        return "🔑";
    case TgRole::User:
        return "👤";
    default:
        return "❓";
    }
}

String TelegramBot::buildInviteMenuKeyboard(uint8_t langId)
{
    JsonDocument kb;
    JsonArray rows = kb["inline_keyboard"].to<JsonArray>();

    JsonArray r1 = rows.add<JsonArray>();
    JsonObject uBtn = r1.add<JsonObject>();
    uBtn["text"] = I18n::str(langId, S::BTN_INV_USER);
    uBtn["callback_data"] = "inv:u";
    JsonObject aBtn = r1.add<JsonObject>();
    aBtn["text"] = I18n::str(langId, S::BTN_INV_ADMIN);
    aBtn["callback_data"] = "inv:a";

    JsonArray r2 = rows.add<JsonArray>();
    JsonObject usrBtn = r2.add<JsonObject>();
    usrBtn["text"] = I18n::str(langId, S::BTN_ACCESS);
    usrBtn["callback_data"] = "usr:list";
    JsonObject backBtn = r2.add<JsonObject>();
    backBtn["text"] = I18n::str(langId, S::BTN_BACK);
    backBtn["callback_data"] = "st:back";

    String out;
    serializeJson(kb, out);
    return out;
}

String TelegramBot::buildScheduleKeyboard(uint8_t langId)
{
    JsonDocument kb;
    JsonArray rows = kb["inline_keyboard"].to<JsonArray>();
    JsonArray r1 = rows.add<JsonArray>();

    JsonObject refBtn = r1.add<JsonObject>();
    refBtn["text"] = I18n::str(langId, S::BTN_REFRESH);
    refBtn["callback_data"] = "sc:day";

    JsonObject backBtn = r1.add<JsonObject>();
    backBtn["text"] = I18n::str(langId, S::BTN_BACK);
    backBtn["callback_data"] = "st:back";

    String out;
    serializeJson(kb, out);
    return out;
}

String TelegramBot::buildStatusKeyboard(const AppSettings &cfg, TgRole role, uint8_t langId) const
{
    JsonDocument kb;
    JsonArray rows = kb["inline_keyboard"].to<JsonArray>();

    JsonArray row1 = rows.add<JsonArray>();
    JsonObject refBtn = row1.add<JsonObject>();
    refBtn["text"] = I18n::str(langId, S::BTN_REFRESH);
    refBtn["callback_data"] = "st:ref";

    if (WiFi.status() == WL_CONNECTED)
    {
        const IPAddress ip = WiFi.localIP();
        if (ip != INADDR_NONE && static_cast<uint32_t>(ip) != 0)
        {
            char ipBuf[24];
            char urlBuf[40];
            snprintf(ipBuf, sizeof(ipBuf), "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
            if (Config::WEB_PORT == 80)
                snprintf(urlBuf, sizeof(urlBuf), "http://%s/", ipBuf);
            else
                snprintf(urlBuf, sizeof(urlBuf), "http://%s:%u/", ipBuf, static_cast<unsigned>(Config::WEB_PORT));

            String btnText = "🌐 ";
            btnText += ipBuf;

            JsonObject ipBtn = row1.add<JsonObject>();
            ipBtn["text"] = btnText;
            ipBtn["url"] = urlBuf;
        }
    }

    if (cfg.outageRegion[0] != '\0')
    {
        JsonArray schedRow = rows.add<JsonArray>();
        JsonObject scBtn = schedRow.add<JsonObject>();
        scBtn["text"] = I18n::str(langId, S::BTN_SCHEDULE);
        scBtn["callback_data"] = "sc:day";
    }

    if (isAdminRole(role))
    {
        JsonArray row2 = rows.add<JsonArray>();
        JsonObject awBtn = row2.add<JsonObject>();
        awBtn["text"] = I18n::str(langId, S::BTN_AWAY);
        awBtn["callback_data"] = "aw:menu";

        JsonObject usrBtn = row2.add<JsonObject>();
        usrBtn["text"] = I18n::str(langId, S::BTN_ACCESS);
        usrBtn["callback_data"] = "usr:list";
    }

    String out;
    serializeJson(kb, out);
    return out;
}

String TelegramBot::buildAwayKeyboard(const AppSettings &cfg, const AwayRuntimeState &st, uint8_t langId) const
{
    JsonDocument kb;
    JsonArray rows = kb["inline_keyboard"].to<JsonArray>();

    JsonArray ctrlRow = rows.add<JsonArray>();
    JsonObject onBtn = ctrlRow.add<JsonObject>();
    onBtn["text"] = I18n::str(langId, S::BTN_ON);
    onBtn["callback_data"] = "aw:on";

    JsonObject offBtn = ctrlRow.add<JsonObject>();
    offBtn["text"] = I18n::str(langId, S::BTN_OFF);
    offBtn["callback_data"] = "aw:off";

    if (st.autoEnabled)
    {
        JsonObject autoBtn = ctrlRow.add<JsonObject>();
        autoBtn["text"] = I18n::str(langId, S::BTN_AUTO);
        autoBtn["callback_data"] = "aw:auto";
    }

    size_t activeIdx[AppSettings::AWAY_PRESET_COUNT];
    size_t activeCount = 0;
    for (size_t i = 0; i < AppSettings::AWAY_PRESET_COUNT; ++i)
    {
        if (cfg.awayPresets[i].loadW >= 50)
            activeIdx[activeCount++] = i;
    }

    // 2 presets per row so labels never truncate on mobile screens
    for (size_t k = 0; k < activeCount; k += 2)
    {
        JsonArray pRow = rows.add<JsonArray>();
        for (size_t j = k; j < k + 2 && j < activeCount; ++j)
        {
            const size_t idx = activeIdx[j];
            char txt[36];
            char cb[16];
            snprintf(txt, sizeof(txt), I18n::str(langId, S::BTN_PRESET),
                     static_cast<unsigned>(cfg.awayPresets[idx].loadW),
                     static_cast<unsigned>(cfg.awayPresets[idx].delayMin));
            snprintf(cb, sizeof(cb), "aw:p:%u", static_cast<unsigned>(idx));

            JsonObject btn = pRow.add<JsonObject>();
            btn["text"] = txt;
            btn["callback_data"] = cb;
        }
    }

    JsonArray backRow = rows.add<JsonArray>();
    JsonObject backBtn = backRow.add<JsonObject>();
    backBtn["text"] = I18n::str(langId, S::BTN_BACK);
    backBtn["callback_data"] = "st:back";

    String out;
    serializeJson(kb, out);
    return out;
}

String TelegramBot::buildAwayQuickKeyboard(const AppSettings &cfg, const AwayRuntimeState &st, bool isEmergency, uint8_t langId) const
{
    JsonDocument kb;
    JsonArray rows = kb["inline_keyboard"].to<JsonArray>();
    JsonArray row = rows.add<JsonArray>();

    JsonObject offBtn = row.add<JsonObject>();
    offBtn["text"] = I18n::str(langId, S::BTN_AWAY_OFF);
    offBtn["callback_data"] = "aw:off";

    if (!isEmergency)
    {
        int bestIdx = -1;
        uint16_t bestW = 0xFFFF;
        for (size_t i = 0; i < AppSettings::AWAY_PRESET_COUNT; ++i)
        {
            const uint16_t w = cfg.awayPresets[i].loadW;
            if (w > st.maxLoadW && w < bestW)
            {
                bestW = w;
                bestIdx = static_cast<int>(i);
            }
        }
        if (bestIdx >= 0)
        {
            char txt[36];
            char cb[16];
            snprintf(txt, sizeof(txt), I18n::str(langId, S::BTN_AWAY_LIMIT),
                     static_cast<unsigned>(bestW));
            snprintf(cb, sizeof(cb), "aw:p:%d", bestIdx);
            JsonObject upBtn = row.add<JsonObject>();
            upBtn["text"] = txt;
            upBtn["callback_data"] = cb;
        }
    }

    String out;
    serializeJson(kb, out);
    return out;
}

String TelegramBot::buildLangKeyboard(const AppSettings &cfg, const char *curLangCode, uint8_t langId) const
{
    JsonDocument kb;
    JsonArray rows = kb["inline_keyboard"].to<JsonArray>();

    const bool isAuto = (!curLangCode || curLangCode[0] == '\0');
    const I18n::LangMeta &devMeta = I18n::langMeta(I18n::resolveLangId(cfg.lang));
    char codeUp[4] = {};
    for (size_t i = 0; i < 3 && devMeta.code[i] != '\0'; ++i)
        codeUp[i] = static_cast<char>(toupper(static_cast<unsigned char>(devMeta.code[i])));

    char autoTxt[48];
    snprintf(autoTxt, sizeof(autoTxt), "%s%s (%s)",
             isAuto ? "✓ " : "",
             I18n::str(langId, S::BTN_LANG_AUTO),
             codeUp);

    JsonArray r1 = rows.add<JsonArray>();
    JsonObject autoBtn = r1.add<JsonObject>();
    autoBtn["text"] = autoTxt;
    autoBtn["callback_data"] = "lg:auto";

    // Dynamically render all compiled languages (2 per row)
    for (size_t i = 0; i < I18n::LANG_COUNT; i += 2)
    {
        JsonArray row = rows.add<JsonArray>();
        for (size_t j = i; j < i + 2 && j < I18n::LANG_COUNT; ++j)
        {
            const I18n::LangMeta &m = I18n::langMeta(static_cast<uint8_t>(j));
            const bool selected = (!isAuto && strcmp(curLangCode, m.code) == 0);
            char txt[48];
            char cb[12];
            if (m.flag && m.flag[0] != '\0')
                snprintf(txt, sizeof(txt), "%s%s %s", selected ? "✓ " : "", m.flag, m.name);
            else
                snprintf(txt, sizeof(txt), "%s%s", selected ? "✓ " : "", m.name);
            snprintf(cb, sizeof(cb), "lg:%s", m.code);

            JsonObject btn = row.add<JsonObject>();
            btn["text"] = txt;
            btn["callback_data"] = cb;
        }
    }

    JsonArray backRow = rows.add<JsonArray>();
    JsonObject backBtn = backRow.add<JsonObject>();
    backBtn["text"] = I18n::str(langId, S::BTN_BACK);
    backBtn["callback_data"] = "st:back";

    String out;
    serializeJson(kb, out);
    return out;
}

void TelegramBot::copyUtf8Safe(char *dst, size_t dstSize, const char *src)
{
    if (!dst || dstSize == 0)
        return;
    if (!src || src[0] == '\0')
    {
        dst[0] = '\0';
        return;
    }

    size_t len = strlen(src);
    if (len >= dstSize)
    {
        len = dstSize - 1;
        // Avoid splitting multi-byte UTF-8 sequences (e.g., Cyrillic)
        while (len > 0 && (static_cast<uint8_t>(src[len]) & 0xC0) == 0x80)
            --len;
    }
    memcpy(dst, src, len);
    dst[len] = '\0';
}

void TelegramBot::generateHexToken(char *out, size_t byteLen)
{
    static constexpr char HEX_CHARS[] = "0123456789abcdef";
    uint8_t raw[INVITE_TOKEN_BYTES];
    const size_t n = (byteLen > INVITE_TOKEN_BYTES) ? INVITE_TOKEN_BYTES : byteLen;
    esp_fill_random(raw, n);
    for (size_t i = 0; i < n; ++i)
    {
        out[i * 2] = HEX_CHARS[(raw[i] >> 4) & 0x0F];
        out[i * 2 + 1] = HEX_CHARS[raw[i] & 0x0F];
    }
    out[n * 2] = '\0';
}

bool TelegramBot::isValidHexToken(const char *s, size_t expectedLen)
{
    if (!s || strlen(s) != expectedLen)
        return false;
    for (size_t i = 0; i < expectedLen; ++i)
    {
        const char c = s[i];
        const bool isHex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        if (!isHex)
            return false;
    }
    return true;
}

bool TelegramBot::constantTimeEq(const char *a, const char *b, size_t len)
{
    uint8_t diff = 0;
    for (size_t i = 0; i < len; ++i)
        diff |= static_cast<uint8_t>(a[i] ^ b[i]);
    return diff == 0;
}

bool TelegramBot::hasOwnerLocked() const
{
    for (size_t i = 0; i < userCount_; ++i)
    {
        if (static_cast<TgRole>(users_[i].role) == TgRole::Owner)
            return true;
    }
    return false;
}

int TelegramBot::findUserIndexLocked(int64_t chatId) const
{
    for (size_t i = 0; i < userCount_; ++i)
    {
        if (users_[i].chatId == chatId)
            return static_cast<int>(i);
    }
    return -1;
}

bool TelegramBot::saveUsersLocked()
{
    TgUserStore store{};
    store.version = TG_STORE_VERSION;
    store.count = static_cast<uint8_t>(userCount_);
    for (size_t i = 0; i < userCount_; ++i)
        store.entries[i] = users_[i];

    Preferences prefs;
    if (!prefs.begin(TG_NVS_NAMESPACE, false))
        return false;
    const size_t written = prefs.putBytes(TG_NVS_USERS_KEY, &store, sizeof(store));
    prefs.end();
    return (written == sizeof(store));
}

void TelegramBot::loadUsers()
{
    bool loadedFromBlob = false;
    bool needMigrateSave = false;

    if (xSemaphoreTake(dataMutex_, pdMS_TO_TICKS(500)) == pdTRUE)
    {
        userCount_ = 0;
        memset(users_, 0, sizeof(users_));

        Preferences prefs;
        if (prefs.begin(TG_NVS_NAMESPACE, true))
        {
            if (prefs.isKey(TG_NVS_USERS_KEY))
            {
                const size_t blobLen = prefs.getBytesLength(TG_NVS_USERS_KEY);
                if (blobLen == sizeof(TgUserStore))
                {
                    TgUserStore store{};
                    if (prefs.getBytes(TG_NVS_USERS_KEY, &store, sizeof(store)) == sizeof(store) &&
                        store.version == TG_STORE_VERSION &&
                        store.count <= MAX_USERS)
                    {
                        for (size_t i = 0; i < store.count; ++i)
                        {
                            TgUserEntry e = store.entries[i];
                            if (e.chatId == 0)
                                continue;
                            if (e.role < static_cast<uint8_t>(TgRole::User) ||
                                e.role > static_cast<uint8_t>(TgRole::Owner))
                            {
                                e.role = static_cast<uint8_t>(TgRole::User);
                            }
                            e.label[sizeof(e.label) - 1] = '\0';
                            e.lang[sizeof(e.lang) - 1] = '\0';
                            if (e.lang[0] != '\0' && !I18n::isSupported(e.lang))
                                e.lang[0] = '\0';
                            users_[userCount_++] = e;
                        }
                        loadedFromBlob = true;
                    }
                }
                else if (blobLen == sizeof(TgUserStoreV1))
                {
                    TgUserStoreV1 storeV1{};
                    if (prefs.getBytes(TG_NVS_USERS_KEY, &storeV1, sizeof(storeV1)) == sizeof(storeV1) &&
                        storeV1.version == TG_STORE_VERSION_V1 &&
                        storeV1.count <= MAX_USERS)
                    {
                        for (size_t i = 0; i < storeV1.count; ++i)
                        {
                            const TgUserEntryV1 &oldE = storeV1.entries[i];
                            if (oldE.chatId == 0)
                                continue;
                            TgUserEntry e{};
                            e.chatId = oldE.chatId;
                            e.role = (oldE.role >= static_cast<uint8_t>(TgRole::User) &&
                                      oldE.role <= static_cast<uint8_t>(TgRole::Owner))
                                         ? oldE.role
                                         : static_cast<uint8_t>(TgRole::User);
                            strlcpy(e.label, oldE.label, sizeof(e.label));
                            e.lang[0] = '\0';
                            users_[userCount_++] = e;
                        }
                        loadedFromBlob = true;
                        needMigrateSave = true;
                    }
                }
            }
            prefs.end();
        }

        // One-time migration from legacy CSV tg_chat_ids (first becomes Owner, rest Admin)
        if (!loadedFromBlob)
        {
            const AppSettings cfg = settings_.get();
            int64_t ids[MAX_USERS];
            const size_t n = parseChatIds(cfg.tgChatIds, ids, MAX_USERS);
            for (size_t i = 0; i < n && userCount_ < MAX_USERS; ++i)
            {
                if (findUserIndexLocked(ids[i]) >= 0)
                    continue;
                TgUserEntry e{};
                e.chatId = ids[i];
                e.role = static_cast<uint8_t>((userCount_ == 0) ? TgRole::Owner : TgRole::Admin);
                e.lang[0] = '\0';
                snprintf(e.label, sizeof(e.label), "%s %u",
                         (userCount_ == 0) ? "Owner" : "Admin",
                         static_cast<unsigned>(userCount_ + 1));
                users_[userCount_++] = e;
            }
            if (userCount_ > 0)
                needMigrateSave = true;
        }

        if (needMigrateSave)
        {
            saveUsersLocked();
            Serial.printf("[TG] Migrated %u users to V%u NVS store '%s'\n",
                          static_cast<unsigned>(userCount_),
                          static_cast<unsigned>(TG_STORE_VERSION),
                          TG_NVS_NAMESPACE);
        }
        else
        {
            Serial.printf("[TG] Loaded %u users from NVS '%s'\n",
                          static_cast<unsigned>(userCount_), TG_NVS_NAMESPACE);
        }

        xSemaphoreGive(dataMutex_);
    }
}

bool TelegramBot::hasUsers() const
{
    bool res = false;
    if (xSemaphoreTake(dataMutex_, pdMS_TO_TICKS(100)) == pdTRUE)
    {
        res = (userCount_ > 0);
        xSemaphoreGive(dataMutex_);
    }
    return res;
}

bool TelegramBot::hasOwner() const
{
    bool res = false;
    if (xSemaphoreTake(dataMutex_, pdMS_TO_TICKS(100)) == pdTRUE)
    {
        res = hasOwnerLocked();
        xSemaphoreGive(dataMutex_);
    }
    return res;
}

size_t TelegramBot::getUserCount() const
{
    size_t res = 0;
    if (xSemaphoreTake(dataMutex_, pdMS_TO_TICKS(100)) == pdTRUE)
    {
        res = userCount_;
        xSemaphoreGive(dataMutex_);
    }
    return res;
}

String TelegramBot::getBotUsername() const
{
    String out;
    if (xSemaphoreTake(dataMutex_, pdMS_TO_TICKS(100)) == pdTRUE)
    {
        out = botUsername_;
        xSemaphoreGive(dataMutex_);
    }
    return out;
}

TgRole TelegramBot::getUserRole(int64_t chatId) const
{
    TgRole role = TgRole::None;
    if (xSemaphoreTake(dataMutex_, pdMS_TO_TICKS(100)) == pdTRUE)
    {
        const int idx = findUserIndexLocked(chatId);
        if (idx >= 0)
            role = static_cast<TgRole>(users_[idx].role);
        xSemaphoreGive(dataMutex_);
    }
    return role;
}

void TelegramBot::getUserLangCode(int64_t chatId, char *out, size_t outSize) const
{
    if (!out || outSize == 0)
        return;
    out[0] = '\0';
    if (xSemaphoreTake(dataMutex_, pdMS_TO_TICKS(100)) == pdTRUE)
    {
        const int idx = findUserIndexLocked(chatId);
        if (idx >= 0)
            strlcpy(out, users_[idx].lang, outSize);
        xSemaphoreGive(dataMutex_);
    }
}

bool TelegramBot::setUserLangCode(int64_t chatId, const char *code)
{
    char clean[4] = "";
    if (code && code[0] != '\0' && I18n::isSupported(code))
        strlcpy(clean, code, sizeof(clean));

    bool ok = false;
    if (xSemaphoreTake(dataMutex_, pdMS_TO_TICKS(300)) == pdTRUE)
    {
        const int idx = findUserIndexLocked(chatId);
        if (idx >= 0)
        {
            if (strcmp(users_[idx].lang, clean) == 0)
            {
                ok = true;
            }
            else
            {
                strlcpy(users_[idx].lang, clean, sizeof(users_[idx].lang));
                ok = saveUsersLocked();
            }
        }
        xSemaphoreGive(dataMutex_);
    }
    return ok;
}

uint8_t TelegramBot::getUserLangId(const AppSettings &cfg, int64_t chatId) const
{
    char code[4] = "";
    getUserLangCode(chatId, code, sizeof(code));
    return resolveUserLangId(code, I18n::resolveLangId(cfg.lang));
}

TgInviteResult TelegramBot::createInvite(TgRole role)
{
    TgInviteResult res;
    TgRole effectiveRole = (role == TgRole::Admin || role == TgRole::Owner) ? TgRole::Admin : TgRole::User;

    if (xSemaphoreTake(dataMutex_, pdMS_TO_TICKS(200)) == pdTRUE)
    {
        // Bootstrap: first invite on an empty bot always grants Admin (-> Owner)
        if (userCount_ == 0)
            effectiveRole = TgRole::Admin;

        const size_t slotIdx = (effectiveRole == TgRole::Admin) ? 1 : 0;
        InviteSlot &slot = invites_[slotIdx];
        slot.active = true;
        slot.role = effectiveRole;
        slot.createdAtMs = millis();
        generateHexToken(slot.token, INVITE_TOKEN_BYTES);

        res.ok = true;
        res.role = effectiveRole;
        res.ttlSec = INVITE_TTL_MS / 1000;
        strlcpy(res.token, slot.token, sizeof(res.token));
        strlcpy(res.botUsername, botUsername_, sizeof(res.botUsername));
        if (botUsername_[0] != '\0')
        {
            snprintf(res.url, sizeof(res.url), "https://t.me/%s?start=%s",
                     botUsername_, slot.token);
        }
        xSemaphoreGive(dataMutex_);
    }
    return res;
}

TelegramBot::InviteResult TelegramBot::consumeInviteAndAddUser(int64_t chatId,
                                                               const char *label,
                                                               const char *token,
                                                               TgRole &outGrantedRole,
                                                               int64_t &outOwnerId)
{
    outGrantedRole = TgRole::None;
    outOwnerId = 0;

    if (!isValidHexToken(token, INVITE_TOKEN_LEN))
        return InviteResult::Invalid;

    InviteResult res = InviteResult::Invalid;
    const uint32_t nowMs = millis();

    if (xSemaphoreTake(dataMutex_, pdMS_TO_TICKS(300)) == pdTRUE)
    {
        int matchedIdx = -1;
        TgRole targetRole = TgRole::User;

        for (int i = 0; i < 2; ++i)
        {
            if (!invites_[i].active)
                continue;
            if ((nowMs - invites_[i].createdAtMs) >= INVITE_TTL_MS)
            {
                invites_[i].active = false;
                memset(invites_[i].token, 0, sizeof(invites_[i].token));
                continue;
            }
            if (constantTimeEq(token, invites_[i].token, INVITE_TOKEN_LEN))
            {
                matchedIdx = i;
                targetRole = invites_[i].role;
                break;
            }
        }

        if (matchedIdx >= 0)
        {
            // One-time token — burn immediately on match
            invites_[matchedIdx].active = false;
            memset(invites_[matchedIdx].token, 0, sizeof(invites_[matchedIdx].token));

            if (userCount_ == 0 || (targetRole == TgRole::Admin && !hasOwnerLocked()))
                targetRole = TgRole::Owner;

            const int existingIdx = findUserIndexLocked(chatId);
            if (existingIdx >= 0)
            {
                const TgRole curRole = static_cast<TgRole>(users_[existingIdx].role);
                if (curRole >= targetRole)
                {
                    outGrantedRole = curRole;
                    res = InviteResult::AlreadyHigher;
                }
                else
                {
                    users_[existingIdx].role = static_cast<uint8_t>(targetRole);
                    copyUtf8Safe(users_[existingIdx].label, sizeof(users_[existingIdx].label), label);
                    saveUsersLocked();
                    outGrantedRole = targetRole;
                    res = InviteResult::Upgraded;
                }
            }
            else if (userCount_ >= MAX_USERS)
            {
                res = InviteResult::ListFull;
            }
            else
            {
                TgUserEntry e{};
                e.chatId = chatId;
                e.role = static_cast<uint8_t>(targetRole);
                e.lang[0] = '\0';
                copyUtf8Safe(e.label, sizeof(e.label), label);
                users_[userCount_++] = e;
                saveUsersLocked();
                outGrantedRole = targetRole;
                res = InviteResult::Added;
            }

            for (size_t i = 0; i < userCount_; ++i)
            {
                if (static_cast<TgRole>(users_[i].role) == TgRole::Owner)
                {
                    outOwnerId = users_[i].chatId;
                    break;
                }
            }
        }

        xSemaphoreGive(dataMutex_);
    }

    return res;
}

bool TelegramBot::removeUserByActor(int64_t actorChatId, int64_t targetChatId, char *outLabel, size_t labelSize)
{
    if (outLabel && labelSize > 0)
        outLabel[0] = '\0';

    bool ok = false;
    if (xSemaphoreTake(dataMutex_, pdMS_TO_TICKS(300)) == pdTRUE)
    {
        const int actorIdx = findUserIndexLocked(actorChatId);
        const int targetIdx = findUserIndexLocked(targetChatId);
        if (actorIdx >= 0 && targetIdx >= 0 && actorIdx != targetIdx)
        {
            const TgRole actorRole = static_cast<TgRole>(users_[actorIdx].role);
            const TgRole targetRole = static_cast<TgRole>(users_[targetIdx].role);

            const bool allowed =
                (actorRole == TgRole::Owner && targetRole != TgRole::Owner) ||
                (actorRole == TgRole::Admin && targetRole == TgRole::User);

            if (allowed)
            {
                if (outLabel && labelSize > 0)
                    strlcpy(outLabel, users_[targetIdx].label, labelSize);

                for (size_t i = static_cast<size_t>(targetIdx); i + 1 < userCount_; ++i)
                    users_[i] = users_[i + 1];
                --userCount_;
                memset(&users_[userCount_], 0, sizeof(TgUserEntry));
                ok = saveUsersLocked();
            }
        }
        xSemaphoreGive(dataMutex_);
    }
    return ok;
}

bool TelegramBot::leaveUser(int64_t chatId, char *outLabel, size_t labelSize, int64_t &outOwnerId)
{
    if (outLabel && labelSize > 0)
        outLabel[0] = '\0';
    outOwnerId = 0;

    bool ok = false;
    if (xSemaphoreTake(dataMutex_, pdMS_TO_TICKS(300)) == pdTRUE)
    {
        const int idx = findUserIndexLocked(chatId);
        if (idx >= 0 && static_cast<TgRole>(users_[idx].role) != TgRole::Owner)
        {
            if (outLabel && labelSize > 0)
                strlcpy(outLabel, users_[idx].label, labelSize);

            for (size_t i = static_cast<size_t>(idx); i + 1 < userCount_; ++i)
                users_[i] = users_[i + 1];
            --userCount_;
            memset(&users_[userCount_], 0, sizeof(TgUserEntry));
            ok = saveUsersLocked();

            for (size_t i = 0; i < userCount_; ++i)
            {
                if (static_cast<TgRole>(users_[i].role) == TgRole::Owner)
                {
                    outOwnerId = users_[i].chatId;
                    break;
                }
            }
        }
        xSemaphoreGive(dataMutex_);
    }
    return ok;
}

bool TelegramBot::removeUserFromWeb(int64_t targetChatId)
{
    bool ok = false;
    if (xSemaphoreTake(dataMutex_, pdMS_TO_TICKS(300)) == pdTRUE)
    {
        const int idx = findUserIndexLocked(targetChatId);
        if (idx >= 0)
        {
            const bool wasOwner = (static_cast<TgRole>(users_[idx].role) == TgRole::Owner);
            for (size_t i = static_cast<size_t>(idx); i + 1 < userCount_; ++i)
                users_[i] = users_[i + 1];
            --userCount_;
            memset(&users_[userCount_], 0, sizeof(TgUserEntry));

            // Promote first remaining Admin to Owner when Owner is removed via web panel
            if (wasOwner)
            {
                for (size_t i = 0; i < userCount_; ++i)
                {
                    if (static_cast<TgRole>(users_[i].role) == TgRole::Admin)
                    {
                        users_[i].role = static_cast<uint8_t>(TgRole::Owner);
                        break;
                    }
                }
            }
            ok = saveUsersLocked();
        }
        xSemaphoreGive(dataMutex_);
    }
    return ok;
}

void TelegramBot::resetAllUsers()
{
    if (xSemaphoreTake(dataMutex_, pdMS_TO_TICKS(300)) == pdTRUE)
    {
        userCount_ = 0;
        memset(users_, 0, sizeof(users_));
        memset(invites_, 0, sizeof(invites_));
        saveUsersLocked();
        xSemaphoreGive(dataMutex_);
    }
}

void TelegramBot::clearUsers()
{
    if (xSemaphoreTake(dataMutex_, pdMS_TO_TICKS(300)) == pdTRUE)
    {
        userCount_ = 0;
        memset(users_, 0, sizeof(users_));
        memset(invites_, 0, sizeof(invites_));
        xSemaphoreGive(dataMutex_);
    }

    Preferences prefs;
    if (prefs.begin(TG_NVS_NAMESPACE, false))
    {
        prefs.clear();
        prefs.end();
    }
}

String TelegramBot::buildUsersJson() const
{
    JsonDocument doc;
    if (xSemaphoreTake(dataMutex_, pdMS_TO_TICKS(200)) == pdTRUE)
    {
        doc["bot_username"] = botUsername_;
        doc["max_users"] = MAX_USERS;
        doc["count"] = userCount_;
        doc["bootstrap_needed"] = (userCount_ == 0);

        JsonArray arr = doc["users"].to<JsonArray>();
        for (size_t i = 0; i < userCount_; ++i)
        {
            char idBuf[24];
            snprintf(idBuf, sizeof(idBuf), "%lld", static_cast<long long>(users_[i].chatId));
            JsonObject o = arr.add<JsonObject>();
            o["chat_id"] = idBuf;
            o["role"] = roleToStr(static_cast<TgRole>(users_[i].role));
            o["label"] = users_[i].label;
            o["lang"] = (users_[i].lang[0] != '\0') ? users_[i].lang : "auto";
        }
        xSemaphoreGive(dataMutex_);
    }

    String out;
    serializeJson(doc, out);
    return out;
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

        {
            struct BusyGuard
            {
                std::atomic<bool> &flag;
                explicit BusyGuard(std::atomic<bool> &f) : flag(f) { flag.store(true); }
                ~BusyGuard() { flag.store(false); }
            } busyGuard(busy_);

            const AppSettings cfg = settings_.get();
            const bool configured = (cfg.tgToken[0] != '\0');

            // Reset cached getMe, commands, and invite links when bot token changes
            if (strcmp(cfg.tgToken, lastToken_) != 0)
            {
                strlcpy(lastToken_, cfg.tgToken, sizeof(lastToken_));
                commandsRegistered_ = false;
                offsetSynced_ = false;
                nextUpdateId_ = 0;
                lastGetMeAttemptMs_ = 0;
                if (xSemaphoreTake(dataMutex_, pdMS_TO_TICKS(100)) == pdTRUE)
                {
                    botUsername_[0] = '\0';
                    memset(invites_, 0, sizeof(invites_));
                    xSemaphoreGive(dataMutex_);
                }
            }

            // Re-register global and Auto-language slash commands when device language changes
            if (strcmp(cfg.lang, lastLang_) != 0)
            {
                strlcpy(lastLang_, cfg.lang, sizeof(lastLang_));
                commandsRegistered_ = false;
            }

            if (xSemaphoreTake(statusMutex_, pdMS_TO_TICKS(50)) == pdTRUE)
            {
                status_.configured = configured;
                status_.enabled = cfg.tgEnabled;
                xSemaphoreGive(statusMutex_);
            }

            if (WiFi.status() == WL_CONNECTED)
            {
                outage_.pollIfDue(cfg);
            }

            if (!configured || WiFi.status() != WL_CONNECTED)
            {
                testRequested_.store(false);
                vTaskDelay(pdMS_TO_TICKS(1000));
                continue;
            }

            // Resolve bot @username via /getMe for invite deep links
            const bool needUsername = (getBotUsername().length() == 0);
            if (needUsername && (lastGetMeAttemptMs_ == 0 || (millis() - lastGetMeAttemptMs_) >= GET_ME_RETRY_MS))
            {
                fetchBotUsername(cfg);
                lastGetMeAttemptMs_ = millis();
            }

            if (testRequested_.exchange(false))
            {
                broadcastByLang(cfg, false, [&](uint8_t lid, String &msg, String &)
                                {
                    msg = I18n::str(lid, S::TEST_MSG_HDR);
                    msg += buildStatusMessage(cfg, lid); });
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
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

void TelegramBot::fetchBotUsername(const AppSettings &cfg)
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
    url += "/getMe";

    if (!http.begin(client, url))
        return;

    const int code = http.GET();
    if (code != 200)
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
    filter["result"]["username"] = true;

    JsonDocument doc;
    if (deserializeJson(doc, resp, DeserializationOption::Filter(filter)) != DeserializationError::Ok)
        return;
    if (!(doc["ok"] | false))
        return;

    const char *uname = doc["result"]["username"] | "";
    if (uname[0] != '\0')
    {
        if (xSemaphoreTake(dataMutex_, pdMS_TO_TICKS(100)) == pdTRUE)
        {
            strlcpy(botUsername_, uname, sizeof(botUsername_));
            xSemaphoreGive(dataMutex_);
        }
        Serial.printf("[TG] Bot username resolved: @%s\n", uname);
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

String TelegramBot::fmtDuration(uint32_t sec, uint8_t langId)
{
    const uint32_t mins = sec / 60;
    if (mins < 1)
        return I18n::str(langId, S::DUR_LT1);
    const uint32_t h = mins / 60;
    const uint32_t m = mins % 60;
    char buf[32];
    if (h > 0)
        snprintf(buf, sizeof(buf), I18n::str(langId, S::DUR_HM),
                 static_cast<unsigned long>(h), static_cast<unsigned long>(m));
    else
        snprintf(buf, sizeof(buf), I18n::str(langId, S::DUR_M),
                 static_cast<unsigned long>(m));
    return String(buf);
}

String TelegramBot::fmtEtaClock(uint32_t etaEpoch, uint8_t langId)
{
    if (etaEpoch < MIN_VALID_EPOCH)
        return "";
    time_t ts = static_cast<time_t>(etaEpoch);
    struct tm tmLocal{};
    localtime_r(&ts, &tmLocal);
    char buf[28];
    snprintf(buf, sizeof(buf), I18n::str(langId, S::ETA_UNTIL),
             tmLocal.tm_hour, tmLocal.tm_min);
    return String(buf);
}

String TelegramBot::fmtClockHm(uint32_t epoch)
{
    if (epoch < MIN_VALID_EPOCH)
        return "";
    time_t ts = static_cast<time_t>(epoch);
    struct tm tmLocal{};
    localtime_r(&ts, &tmLocal);
    char buf[8];
    snprintf(buf, sizeof(buf), "%02d:%02d", tmLocal.tm_hour, tmLocal.tm_min);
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

void TelegramBot::broadcastStr(const AppSettings &cfg, bool silent, I18n::StrId id)
{
    broadcastByLang(cfg, silent, [id](uint8_t lid, String &msg, String &)
                    { msg = I18n::str(lid, id); });
}

void TelegramBot::syncChatCommands(const AppSettings &cfg, int64_t chatId, TgRole role, const char *userLangCode)
{
    if (paused_.load() || WiFi.status() != WL_CONNECTED || chatId == 0)
        return;

    const bool isAuto = (!userLangCode || userLangCode[0] == '\0');
    // Regular users on Auto inherit the global command menu
    if (!isAdminRole(role) && isAuto)
    {
        deleteChatCommands(cfg, chatId);
        return;
    }

    const uint8_t lid = resolveUserLangId(userLangCode, I18n::resolveLangId(cfg.lang));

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

    JsonDocument doc;
    doc["scope"]["type"] = "chat";
    doc["scope"]["chat_id"] = chatId;
    JsonArray cmds = doc["commands"].to<JsonArray>();

    appendCmd(cmds, "status", I18n::str(lid, S::CMD_STATUS));
    appendCmd(cmds, "schedule", I18n::str(lid, S::CMD_SCHEDULE));
    appendCmd(cmds, "today", I18n::str(lid, S::CMD_TODAY));
    if (isAdminRole(role))
    {
        appendCmd(cmds, "away", I18n::str(lid, S::CMD_AWAY));
        appendCmd(cmds, "invite", I18n::str(lid, S::CMD_INVITE));
        appendCmd(cmds, "users", I18n::str(lid, S::CMD_USERS));
    }
    appendCmd(cmds, "lang", I18n::str(lid, S::CMD_LANG));
    appendCmd(cmds, "leave", I18n::str(lid, S::CMD_LEAVE));
    appendCmd(cmds, "help", I18n::str(lid, S::CMD_HELP));

    String payload;
    serializeJson(doc, payload);

    http.POST(payload);
    http.end();
    client.stop();
}

void TelegramBot::deleteChatCommands(const AppSettings &cfg, int64_t chatId)
{
    if (paused_.load() || WiFi.status() != WL_CONNECTED || chatId == 0)
        return;

    WiFiClientSecure client;
    client.setInsecure();
    client.setTimeout(TLS_TIMEOUT_SEC);

    HTTPClient http;
    http.setConnectTimeout(HTTP_CONNECT_MS);
    http.setTimeout(HTTP_READ_MS);

    String url = "https://api.telegram.org/bot";
    url += cfg.tgToken;
    url += "/deleteMyCommands";

    if (!http.begin(client, url))
        return;
    http.addHeader("Content-Type", "application/json");

    char body[96];
    snprintf(body, sizeof(body),
             "{\"scope\":{\"type\":\"chat\",\"chat_id\":%lld}}",
             static_cast<long long>(chatId));

    http.POST(body);
    http.end();
    client.stop();
}

void TelegramBot::registerCommands(const AppSettings &cfg)
{
    if (paused_.load() || WiFi.status() != WL_CONNECTED)
        return;

    const uint8_t defaultLang = I18n::resolveLangId(cfg.lang);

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

    JsonDocument doc;
    JsonArray cmds = doc["commands"].to<JsonArray>();
    appendCmd(cmds, "status", I18n::str(defaultLang, S::CMD_STATUS));
    appendCmd(cmds, "schedule", I18n::str(defaultLang, S::CMD_SCHEDULE));
    appendCmd(cmds, "today", I18n::str(defaultLang, S::CMD_TODAY));
    appendCmd(cmds, "lang", I18n::str(defaultLang, S::CMD_LANG));
    appendCmd(cmds, "leave", I18n::str(defaultLang, S::CMD_LEAVE));
    appendCmd(cmds, "help", I18n::str(defaultLang, S::CMD_HELP));

    String payload;
    serializeJson(doc, payload);

    const int code = http.POST(payload);
    http.end();
    client.stop();

    if (code != 200)
        return;

    commandsRegistered_ = true;

    struct SyncItem
    {
        int64_t chatId;
        TgRole role;
        char lang[4];
    };
    SyncItem items[MAX_USERS];
    size_t syncCount = 0;

    if (xSemaphoreTake(dataMutex_, pdMS_TO_TICKS(150)) == pdTRUE)
    {
        for (size_t i = 0; i < userCount_; ++i)
        {
            const TgRole r = static_cast<TgRole>(users_[i].role);
            if (isAdminRole(r) || users_[i].lang[0] != '\0')
            {
                items[syncCount].chatId = users_[i].chatId;
                items[syncCount].role = r;
                strlcpy(items[syncCount].lang, users_[i].lang, sizeof(items[syncCount].lang));
                ++syncCount;
            }
        }
        xSemaphoreGive(dataMutex_);
    }

    for (size_t i = 0; i < syncCount; ++i)
    {
        if (paused_.load())
            break;
        syncChatCommands(cfg, items[i].chatId, items[i].role, items[i].lang);
        if (i + 1 < syncCount)
            vTaskDelay(pdMS_TO_TICKS(50));
    }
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
    filter["result"][0]["message"]["chat"]["type"] = true;
    filter["result"][0]["message"]["from"]["first_name"] = true;
    filter["result"][0]["message"]["from"]["username"] = true;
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
            if (cbData[0] != '\0')
                handleCallback(cfg, chatId, msgId, cbId, String(cbData));
            continue;
        }

        JsonObject msg = upd["message"];
        if (msg.isNull())
            continue;

        const int64_t chatId = msg["chat"]["id"].as<int64_t>();
        const char *chatType = msg["chat"]["type"] | "";
        const bool isPrivate = (strcmp(chatType, "private") == 0);
        const char *firstName = msg["from"]["first_name"] | "";
        const char *username = msg["from"]["username"] | "";
        const char *txt = msg["text"] | "";
        if (txt[0] == '\0')
            continue;

        char labelBuf[36];
        if (firstName[0] != '\0')
            copyUtf8Safe(labelBuf, sizeof(labelBuf), firstName);
        else if (username[0] != '\0')
            snprintf(labelBuf, sizeof(labelBuf), "@%s", username);
        else
            snprintf(labelBuf, sizeof(labelBuf), "ID %lld", static_cast<long long>(chatId));

        handleCommand(cfg, chatId, isPrivate, labelBuf, String(txt));
    }
}

void TelegramBot::sendInviteLink(const AppSettings &cfg, int64_t chatId, int64_t msgId, bool editMsg, TgRole role, uint8_t langId)
{
    if (getBotUsername().length() == 0)
        fetchBotUsername(cfg);

    const TgInviteResult inv = createInvite(role);
    const String kb = buildInviteMenuKeyboard(langId);
    if (!inv.ok || inv.url[0] == '\0')
    {
        const String errTxt = I18n::str(langId, S::INV_GETME_ERR);
        if (editMsg)
            editMessageText(cfg, chatId, msgId, errTxt, kb.c_str());
        else
            sendMessage(cfg, chatId, errTxt, false, kb.c_str());
        return;
    }

    char buf[512];
    snprintf(buf, sizeof(buf), I18n::str(langId, S::INV_MSG),
             roleIcon(inv.role),
             roleToLabel(inv.role, langId),
             static_cast<unsigned long>(inv.ttlSec / 60),
             inv.url);

    if (editMsg)
        editMessageText(cfg, chatId, msgId, String(buf), kb.c_str());
    else
        sendMessage(cfg, chatId, String(buf), false, kb.c_str());
}

void TelegramBot::buildUsersMessageAndKeyboard(TgRole actorRole, int64_t actorChatId, uint8_t langId, String &outText, String &outMarkup) const
{
    TgUserEntry snap[MAX_USERS];
    size_t count = 0;

    if (xSemaphoreTake(dataMutex_, pdMS_TO_TICKS(150)) == pdTRUE)
    {
        count = userCount_;
        for (size_t i = 0; i < count; ++i)
            snap[i] = users_[i];
        xSemaphoreGive(dataMutex_);
    }

    char hdr[64];
    snprintf(hdr, sizeof(hdr), I18n::str(langId, S::USERS_HDR),
             static_cast<unsigned>(count), static_cast<unsigned>(MAX_USERS));
    outText = hdr;

    JsonDocument kb;
    JsonArray rows = kb["inline_keyboard"].to<JsonArray>();

    if (count == 0)
    {
        outText += I18n::str(langId, S::USERS_EMPTY);
    }
    else
    {
        for (size_t i = 0; i < count; ++i)
        {
            const TgRole r = static_cast<TgRole>(snap[i].role);
            outText += roleIcon(r);
            outText += " ";
            outText += snap[i].label;
            outText += " — ";
            outText += roleToLabel(r, langId);
            if (snap[i].chatId == actorChatId)
                outText += I18n::str(langId, S::USERS_YOU);
            outText += "\n";

            const bool canDelete =
                (snap[i].chatId != actorChatId) &&
                ((actorRole == TgRole::Owner && r != TgRole::Owner) ||
                 (actorRole == TgRole::Admin && r == TgRole::User));

            if (canDelete)
            {
                char cbData[32];
                char btnText[64];
                snprintf(cbData, sizeof(cbData), "usr:del:%lld", static_cast<long long>(snap[i].chatId));
                snprintf(btnText, sizeof(btnText), I18n::str(langId, S::BTN_REMOVE_USER), snap[i].label);

                JsonArray row = rows.add<JsonArray>();
                JsonObject btn = row.add<JsonObject>();
                btn["text"] = btnText;
                btn["callback_data"] = cbData;
            }
        }
    }

    JsonArray navRow = rows.add<JsonArray>();
    JsonObject invBtn = navRow.add<JsonObject>();
    invBtn["text"] = I18n::str(langId, S::BTN_CREATE_LINK);
    invBtn["callback_data"] = "inv:menu";
    JsonObject refBtn = navRow.add<JsonObject>();
    refBtn["text"] = I18n::str(langId, S::BTN_REFRESH);
    refBtn["callback_data"] = "usr:list";

    JsonArray backRow = rows.add<JsonArray>();
    JsonObject backBtn = backRow.add<JsonObject>();
    backBtn["text"] = I18n::str(langId, S::BTN_BACK);
    backBtn["callback_data"] = "st:back";

    outMarkup = "";
    serializeJson(kb, outMarkup);
}

void TelegramBot::handleCallback(const AppSettings &cfg, int64_t chatId, int64_t msgId, const char *cbId, const String &data)
{
    const TgRole role = getUserRole(chatId);
    const uint8_t defaultLang = I18n::resolveLangId(cfg.lang);
    const uint8_t lid = (role == TgRole::None) ? defaultLang : getUserLangId(cfg, chatId);

    if (role == TgRole::None)
    {
        answerCallbackQuery(cfg, cbId, I18n::str(lid, S::TOAST_DENIED));
        return;
    }

    if (data == "st:ref" || data == "st:back")
    {
        answerCallbackQuery(cfg, cbId, (data == "st:ref") ? I18n::str(lid, S::TOAST_UPDATED) : nullptr);
        editMessageText(cfg, chatId, msgId, buildStatusMessage(cfg, lid), buildStatusKeyboard(cfg, role, lid).c_str());
        return;
    }

    if (data == "sc:day")
    {
        answerCallbackQuery(cfg, cbId, I18n::str(lid, S::TOAST_UPDATED));
        const String kb = buildScheduleKeyboard(lid);
        editMessageText(cfg, chatId, msgId, outage_.buildScheduleText(cfg, lid), kb.c_str());
        return;
    }

    if (data.startsWith("lg:"))
    {
        const String sub = data.substring(3);
        char curCode[4] = "";
        getUserLangCode(chatId, curCode, sizeof(curCode));

        bool changed = false;
        if (sub == "auto")
        {
            setUserLangCode(chatId, "");
            curCode[0] = '\0';
            changed = true;
        }
        else if (sub != "menu" && I18n::isSupported(sub.c_str()))
        {
            setUserLangCode(chatId, sub.c_str());
            strlcpy(curCode, sub.c_str(), sizeof(curCode));
            changed = true;
        }

        if (changed)
            syncChatCommands(cfg, chatId, role, curCode);

        const uint8_t nextLid = resolveUserLangId(curCode, defaultLang);
        answerCallbackQuery(cfg, cbId, changed ? I18n::str(nextLid, S::TOAST_LANG_UPDATED) : nullptr);
        editMessageText(cfg, chatId, msgId,
                        buildLangMenuMessage(cfg, curCode, nextLid),
                        buildLangKeyboard(cfg, curCode, nextLid).c_str());
        return;
    }

    // All actions below require Admin or Owner role
    if (!isAdminRole(role))
    {
        answerCallbackQuery(cfg, cbId, I18n::str(lid, S::TOAST_ADMIN_REQ));
        return;
    }

    if (data == "inv:menu")
    {
        answerCallbackQuery(cfg, cbId, nullptr);
        const String kb = buildInviteMenuKeyboard(lid);
        editMessageText(cfg, chatId, msgId, I18n::str(lid, S::INV_CHOOSE), kb.c_str());
        return;
    }

    if (data == "inv:u")
    {
        answerCallbackQuery(cfg, cbId, I18n::str(lid, S::TOAST_INV_U));
        sendInviteLink(cfg, chatId, msgId, true, TgRole::User, lid);
        return;
    }

    if (data == "inv:a")
    {
        answerCallbackQuery(cfg, cbId, I18n::str(lid, S::TOAST_INV_A));
        sendInviteLink(cfg, chatId, msgId, true, TgRole::Admin, lid);
        return;
    }

    if (data == "usr:list")
    {
        answerCallbackQuery(cfg, cbId, I18n::str(lid, S::TOAST_UPDATED));
        String txt, kb;
        buildUsersMessageAndKeyboard(role, chatId, lid, txt, kb);
        editMessageText(cfg, chatId, msgId, txt, kb.c_str());
        return;
    }

    if (data.startsWith("usr:del:"))
    {
        const int64_t targetId = static_cast<int64_t>(strtoll(data.c_str() + 8, nullptr, 10));
        char removedLabel[24] = "";
        if (removeUserByActor(chatId, targetId, removedLabel, sizeof(removedLabel)))
        {
            char toast[64];
            snprintf(toast, sizeof(toast), I18n::str(lid, S::TOAST_REMOVED), removedLabel);
            answerCallbackQuery(cfg, cbId, toast);
            deleteChatCommands(cfg, targetId);
        }
        else
        {
            answerCallbackQuery(cfg, cbId, I18n::str(lid, S::TOAST_CANNOT_RM));
        }
        String txt, kb;
        buildUsersMessageAndKeyboard(role, chatId, lid, txt, kb);
        editMessageText(cfg, chatId, msgId, txt, kb.c_str());
        return;
    }

    if (data == "aw:menu")
    {
        answerCallbackQuery(cfg, cbId, nullptr);
        const AwayRuntimeState st = settings_.getAwayState();
        editMessageText(cfg, chatId, msgId, buildAwayMenuMessage(lid), buildAwayKeyboard(cfg, st, lid).c_str());
        return;
    }

    if (data == "aw:on")
    {
        settings_.setAway(true, 0, 0);
        awayHighSinceMs_ = 0;
        lastAwayAlertMs_ = 0;
        awayFastSinceMs_ = 0;
        lastAwayFastAlertMs_ = 0;
        const AwayRuntimeState st = settings_.getAwayState();
        lastEffectiveAway_ = st.effectiveAway;
        answerCallbackQuery(cfg, cbId, I18n::str(lid, S::TOAST_AWAY_ON));
        editMessageText(cfg, chatId, msgId, buildAwayMenuMessage(lid), buildAwayKeyboard(settings_.get(), st, lid).c_str());
    }
    else if (data == "aw:off")
    {
        settings_.setAway(false, 0, 0);
        awayHighSinceMs_ = 0;
        lastAwayAlertMs_ = 0;
        awayFastSinceMs_ = 0;
        lastAwayFastAlertMs_ = 0;
        const AwayRuntimeState st = settings_.getAwayState();
        lastEffectiveAway_ = st.effectiveAway;
        answerCallbackQuery(cfg, cbId, I18n::str(lid, S::TOAST_AWAY_OFF));
        editMessageText(cfg, chatId, msgId, buildAwayMenuMessage(lid), buildAwayKeyboard(settings_.get(), st, lid).c_str());
    }
    else if (data == "aw:auto")
    {
        settings_.clearAwayOverride();
        awayHighSinceMs_ = 0;
        lastAwayAlertMs_ = 0;
        awayFastSinceMs_ = 0;
        lastAwayFastAlertMs_ = 0;
        const AwayRuntimeState st = settings_.getAwayState();
        lastEffectiveAway_ = st.effectiveAway;
        answerCallbackQuery(cfg, cbId,
                            I18n::str(lid, st.autoEnabled ? S::TOAST_AWAY_AUTO : S::TOAST_AWAY_AUTO_DIS));
        editMessageText(cfg, chatId, msgId, buildAwayMenuMessage(lid), buildAwayKeyboard(settings_.get(), st, lid).c_str());
    }
    else if (data.startsWith("aw:p:"))
    {
        const int idx = data.substring(5).toInt();
        if (idx >= 0 && idx < static_cast<int>(AppSettings::AWAY_PRESET_COUNT) &&
            cfg.awayPresets[idx].loadW >= 50)
        {
            const uint16_t w = cfg.awayPresets[idx].loadW;
            const uint8_t m = cfg.awayPresets[idx].delayMin;
            settings_.setAway(true, w, m);
            awayHighSinceMs_ = 0;
            lastAwayAlertMs_ = 0;
            awayFastSinceMs_ = 0;
            lastAwayFastAlertMs_ = 0;
            const AwayRuntimeState st = settings_.getAwayState();
            lastEffectiveAway_ = st.effectiveAway;
            char toast[64];
            snprintf(toast, sizeof(toast), I18n::str(lid, S::TOAST_PRESET_ON),
                     static_cast<unsigned>(w), static_cast<unsigned>(m));
            answerCallbackQuery(cfg, cbId, toast);
            editMessageText(cfg, chatId, msgId, buildAwayMenuMessage(lid), buildAwayKeyboard(settings_.get(), st, lid).c_str());
        }
        else
        {
            answerCallbackQuery(cfg, cbId, I18n::str(lid, S::TOAST_PRESET_DIS));
        }
    }
    else if (data.startsWith("aw:"))
    {
        const long parsedW = data.substring(3).toInt();
        if (parsedW >= 50 && parsedW <= 10000)
        {
            settings_.setAway(true, static_cast<uint16_t>(parsedW), 0);
            awayHighSinceMs_ = 0;
            lastAwayAlertMs_ = 0;
            awayFastSinceMs_ = 0;
            lastAwayFastAlertMs_ = 0;
            const AwayRuntimeState st = settings_.getAwayState();
            lastEffectiveAway_ = st.effectiveAway;
            char toast[48];
            snprintf(toast, sizeof(toast), I18n::str(lid, S::TOAST_LIMIT_ON), parsedW);
            answerCallbackQuery(cfg, cbId, toast);
            editMessageText(cfg, chatId, msgId, buildAwayMenuMessage(lid), buildAwayKeyboard(settings_.get(), st, lid).c_str());
        }
        else
        {
            answerCallbackQuery(cfg, cbId, nullptr);
        }
    }
}

void TelegramBot::handleCommand(const AppSettings &cfg, int64_t chatId, bool isPrivate,
                                const char *label, const String &rawText)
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

    const uint8_t defaultLang = I18n::resolveLangId(cfg.lang);

    // Handle deep-link invite: /start <token> (private chat only)
    if (cmd == "/start" && arg.length() > 0 && isPrivate)
    {
        TgRole grantedRole = TgRole::None;
        int64_t ownerId = 0;
        const InviteResult invRes = consumeInviteAndAddUser(chatId, label, arg.c_str(), grantedRole, ownerId);
        const uint8_t userLid = (getUserRole(chatId) != TgRole::None) ? getUserLangId(cfg, chatId) : defaultLang;

        if (invRes == InviteResult::Added || invRes == InviteResult::Upgraded)
        {
            String welcome = I18n::str(userLid, (invRes == InviteResult::Added) ? S::START_ADDED : S::START_UPGRADED);
            welcome += I18n::str(userLid, S::START_ROLE);
            welcome += roleIcon(grantedRole);
            welcome += " ";
            welcome += roleToLabel(grantedRole, userLid);
            welcome += "\n\n";
            welcome += buildHelpMessage(cfg, grantedRole, userLid);
            sendMessage(cfg, chatId, welcome, false, buildStatusKeyboard(cfg, grantedRole, userLid).c_str());

            char uCode[4] = "";
            getUserLangCode(chatId, uCode, sizeof(uCode));
            syncChatCommands(cfg, chatId, grantedRole, uCode);

            if (ownerId != 0 && ownerId != chatId)
            {
                const uint8_t ownerLid = getUserLangId(cfg, ownerId);
                char note[128];
                snprintf(note, sizeof(note), "ℹ️ %s %s (%s)",
                         I18n::str(ownerLid, (invRes == InviteResult::Added) ? S::START_CONNECTED : S::START_PROMOTED),
                         label, roleToLabel(grantedRole, ownerLid));
                sendMessage(cfg, ownerId, String(note), true, nullptr);
            }
            return;
        }

        if (invRes == InviteResult::AlreadyHigher)
        {
            sendMessage(cfg, chatId, I18n::str(userLid, S::START_ALREADY_HIGHER),
                        false, buildStatusKeyboard(cfg, grantedRole, userLid).c_str());
            return;
        }

        if (invRes == InviteResult::ListFull)
        {
            sendMessage(cfg, chatId, I18n::str(userLid, S::START_LIST_FULL), false, nullptr);
            return;
        }

        // Invalid or expired token
        if (getUserRole(chatId) != TgRole::None)
        {
            sendMessage(cfg, chatId, I18n::str(userLid, S::START_INV_INVALID), false, nullptr);
        }
        else if (lastDeniedReplyMs_ == 0 || (millis() - lastDeniedReplyMs_) >= DENIED_REPLY_COOLDOWN_MS)
        {
            lastDeniedReplyMs_ = millis();
            sendMessage(cfg, chatId, I18n::str(defaultLang, S::START_DENIED_VALID), false, nullptr);
        }
        return;
    }

    const TgRole role = getUserRole(chatId);
    if (role == TgRole::None)
    {
        if (cmd == "/start" && isPrivate &&
            (lastDeniedReplyMs_ == 0 || (millis() - lastDeniedReplyMs_) >= DENIED_REPLY_COOLDOWN_MS))
        {
            lastDeniedReplyMs_ = millis();
            sendMessage(cfg, chatId, I18n::str(defaultLang, S::START_DENIED), false, nullptr);
        }
        return;
    }

    const uint8_t lid = getUserLangId(cfg, chatId);

    if (cmd == "/status")
    {
        sendMessage(cfg, chatId, buildStatusMessage(cfg, lid), false, buildStatusKeyboard(cfg, role, lid).c_str());
    }
    else if (cmd == "/today")
    {
        sendMessage(cfg, chatId, buildTodayMessage(cfg, lid), false);
    }
    else if (cmd == "/schedule")
    {
        const String kb = buildScheduleKeyboard(lid);
        sendMessage(cfg, chatId, outage_.buildScheduleText(cfg, lid), false, kb.c_str());
    }
    else if (cmd == "/lang")
    {
        char curCode[4] = "";
        getUserLangCode(chatId, curCode, sizeof(curCode));

        if (arg.length() > 0)
        {
            String argLow = arg;
            argLow.toLowerCase();
            if (argLow == "ua")
                argLow = "uk";

            if (argLow == "auto")
            {
                setUserLangCode(chatId, "");
                curCode[0] = '\0';
                syncChatCommands(cfg, chatId, role, curCode);
            }
            else if (I18n::isSupported(argLow.c_str()))
            {
                setUserLangCode(chatId, argLow.c_str());
                strlcpy(curCode, argLow.c_str(), sizeof(curCode));
                syncChatCommands(cfg, chatId, role, curCode);
            }
        }
        const uint8_t nextLid = resolveUserLangId(curCode, defaultLang);
        sendMessage(cfg, chatId,
                    buildLangMenuMessage(cfg, curCode, nextLid),
                    false,
                    buildLangKeyboard(cfg, curCode, nextLid).c_str());
    }
    else if (cmd == "/leave")
    {
        char leftLabel[24] = "";
        int64_t ownerId = 0;
        if (leaveUser(chatId, leftLabel, sizeof(leftLabel), ownerId))
        {
            sendMessage(cfg, chatId, I18n::str(lid, S::LEAVE_OK), false, nullptr);
            deleteChatCommands(cfg, chatId);
            if (ownerId != 0 && ownerId != chatId)
            {
                const uint8_t ownerLid = getUserLangId(cfg, ownerId);
                char note[128];
                snprintf(note, sizeof(note), I18n::str(ownerLid, S::LEAVE_OWNER_NOTE), leftLabel);
                sendMessage(cfg, ownerId, String(note), true, nullptr);
            }
        }
        else
        {
            sendMessage(cfg, chatId, I18n::str(lid, S::LEAVE_OWNER_ERR), false, nullptr);
        }
    }
    else if (cmd == "/invite")
    {
        if (!isAdminRole(role))
        {
            sendMessage(cfg, chatId, I18n::str(lid, S::ERR_ADMIN_INVITE), false, nullptr);
            return;
        }
        String argLow = arg;
        argLow.toLowerCase();
        if (argLow == "user")
            sendInviteLink(cfg, chatId, 0, false, TgRole::User, lid);
        else if (argLow == "admin")
            sendInviteLink(cfg, chatId, 0, false, TgRole::Admin, lid);
        else
        {
            const String kb = buildInviteMenuKeyboard(lid);
            sendMessage(cfg, chatId, I18n::str(lid, S::INV_CHOOSE), false, kb.c_str());
        }
    }
    else if (cmd == "/users")
    {
        if (!isAdminRole(role))
        {
            sendMessage(cfg, chatId, I18n::str(lid, S::ERR_ADMIN_USERS), false, nullptr);
            return;
        }
        String txt, kb;
        buildUsersMessageAndKeyboard(role, chatId, lid, txt, kb);
        sendMessage(cfg, chatId, txt, false, kb.c_str());
    }
    else if (cmd == "/away")
    {
        if (!isAdminRole(role))
        {
            sendMessage(cfg, chatId, I18n::str(lid, S::ERR_ADMIN_AWAY), false, nullptr);
            return;
        }

        if (arg.length() == 0)
        {
            const AwayRuntimeState st = settings_.getAwayState();
            sendMessage(cfg, chatId, buildAwayMenuMessage(lid), false, buildAwayKeyboard(cfg, st, lid).c_str());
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
            settings_.setAway(true, 0, 0);
        }
        else if (argLow == "off" || argLow == "0")
        {
            settings_.setAway(false, 0, 0);
        }
        else
        {
            const long parsedW = arg.toInt();
            if (parsedW >= 50 && parsedW <= 10000)
            {
                settings_.setAway(true, static_cast<uint16_t>(parsedW), 0);
            }
            else
            {
                const AwayRuntimeState st = settings_.getAwayState();
                sendMessage(cfg, chatId, I18n::str(lid, S::AWAY_RANGE_HINT),
                            false, buildAwayKeyboard(cfg, st, lid).c_str());
                return;
            }
        }

        awayHighSinceMs_ = 0;
        lastAwayAlertMs_ = 0;
        awayFastSinceMs_ = 0;
        lastAwayFastAlertMs_ = 0;
        const AwayRuntimeState st = settings_.getAwayState();
        lastEffectiveAway_ = st.effectiveAway;
        sendMessage(cfg, chatId, buildAwayMenuMessage(lid), false, buildAwayKeyboard(settings_.get(), st, lid).c_str());
    }
    else if (cmd == "/start" || cmd == "/help")
    {
        sendMessage(cfg, chatId, buildHelpMessage(cfg, role, lid), false, buildStatusKeyboard(cfg, role, lid).c_str());
    }
}

void TelegramBot::checkAlerts(const AppSettings &cfg)
{
    const InverterTelemetry t = inverter_.getSnapshot();
    const TrackerSnapshot s = inverter_.getTrackerSnapshot();
    const AwayRuntimeState away = settings_.getAwayState();
    const OutageSummary out = outage_.getSummary(cfg);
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
                broadcastStr(cfg, false, S::AL_RS485_LOST);
            }
        }
        return;
    }

    if (rs485OfflineSent_)
    {
        rs485OfflineSent_ = false;
        broadcastStr(cfg, silent, S::AL_RS485_OK);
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
            broadcastByLang(cfg, silent, [&](uint8_t lid, String &msg, String &)
                            {
                msg = I18n::str(lid, S::AL_PWR_LOST);
                char buf[160];
                if (t.bmsValid && t.bmsSoc >= 0)
                    snprintf(buf, sizeof(buf), I18n::str(lid, S::AL_BATT_SOC),
                             static_cast<int>(t.bmsSoc), t.batteryVoltage);
                else
                    snprintf(buf, sizeof(buf), I18n::str(lid, S::AL_BATT_V), t.batteryVoltage);
                msg += buf;
                msg += '\n';

                snprintf(buf, sizeof(buf), I18n::str(lid, S::AL_LOAD),
                         static_cast<int>(t.loadPowerW), static_cast<unsigned>(t.loadPercent));
                msg += buf;

                if (s.estDirection < 0 && s.estMinutes > 0)
                {
                    msg += I18n::str(lid, S::AL_EST_PREFIX);
                    msg += fmtDuration(static_cast<uint32_t>(s.estMinutes) * 60, lid);
                    msg += fmtEtaClock(s.estEtaEpoch, lid);
                }
                if (out.valid && out.scheduledOffNow && out.nextEventEpoch > 0)
                {
                    snprintf(buf, sizeof(buf), I18n::str(lid, S::AL_SCHED_ON), fmtClockHm(out.nextEventEpoch).c_str());
                    msg += buf;
                    if (s.estDirection < 0 && s.estEtaEpoch > 0 && (s.estEtaEpoch + 900UL) < out.nextEventEpoch)
                    {
                        snprintf(buf, sizeof(buf), I18n::str(lid, S::AL_BATT_SHORT),
                                 fmtDuration(out.nextEventEpoch - s.estEtaEpoch, lid).c_str());
                        msg += buf;
                    }
                } });
        }
        else
        {
            broadcastByLang(cfg, silent, [&](uint8_t lid, String &msg, String &)
                            {
                msg = I18n::str(lid, S::AL_PWR_RESTORED);
                msg += I18n::str(lid, S::AL_OUTAGE_DUR);
                msg += fmtDuration(s.lastOutageSec, lid);
                msg += '\n';

                char buf[160];
                if (t.bmsValid && t.bmsSoc >= 0)
                    snprintf(buf, sizeof(buf), I18n::str(lid, S::AL_BATT_SOC),
                             static_cast<int>(t.bmsSoc), t.batteryVoltage);
                else
                    snprintf(buf, sizeof(buf), I18n::str(lid, S::AL_BATT_V), t.batteryVoltage);
                msg += buf;

                if (s.lastOutageDisWh > 5.0f)
                {
                    snprintf(buf, sizeof(buf), I18n::str(lid, S::AL_USED_BATT), s.lastOutageDisWh / 1000.0f);
                    msg += buf;
                }
                if (out.valid && !out.scheduledOffNow && out.nextEventEpoch > 0)
                {
                    String range = fmtClockHm(out.nextEventEpoch);
                    if (out.nextEventEndEpoch > out.nextEventEpoch)
                        range += "–" + fmtClockHm(out.nextEventEndEpoch);
                    snprintf(buf, sizeof(buf), I18n::str(lid, S::AL_NEXT_OUTAGE), range.c_str());
                    msg += buf;
                } });
        }
    }

    if (!confirmedOnBatt_ && cfg.outageWarnMin > 0 &&
        out.valid && !out.scheduledOffNow && out.nextEventEpoch > 0)
    {
        const time_t nowT = time(nullptr);
        if (nowT >= static_cast<time_t>(MIN_VALID_EPOCH))
        {
            const uint32_t nowEp = static_cast<uint32_t>(nowT);
            if (out.nextEventEpoch > nowEp &&
                (out.nextEventEpoch - nowEp) <= static_cast<uint32_t>(cfg.outageWarnMin) * 60UL &&
                lastWarnedOutageEpoch_ != out.nextEventEpoch)
            {
                lastWarnedOutageEpoch_ = out.nextEventEpoch;
                const uint32_t remMin = (out.nextEventEpoch - nowEp + 59) / 60;
                String range = fmtClockHm(out.nextEventEpoch);
                if (out.nextEventEndEpoch > out.nextEventEpoch)
                    range += "–" + fmtClockHm(out.nextEventEndEpoch);

                broadcastByLang(cfg, silent, [&](uint8_t lid, String &msg, String &)
                                {
                    char buf[200];
                    snprintf(buf, sizeof(buf), I18n::str(lid, S::AL_PRE_OUTAGE),
                             out.queue, static_cast<unsigned long>(remMin), range.c_str());
                    msg = buf;
                    if (t.bmsValid && t.bmsSoc >= 0)
                    {
                        snprintf(buf, sizeof(buf), I18n::str(lid, S::AL_BATT_SOC_SHORT), static_cast<int>(t.bmsSoc));
                        msg += buf;
                    } });
            }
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
            broadcastStr(cfg, silent, S::AL_BATT_FULL);
        }

        if (cfg.tgLowSoc2 > 0)
        {
            if (!lowSoc2Sent_ && soc <= cfg.tgLowSoc2)
            {
                lowSoc2Sent_ = true;
                lowSoc1Sent_ = true;
                broadcastByLang(cfg, false, [&](uint8_t lid, String &msg, String &)
                                {
                    char buf[180];
                    snprintf(buf, sizeof(buf), I18n::str(lid, S::AL_CRIT_SOC),
                             static_cast<unsigned>(soc), t.batteryVoltage, static_cast<int>(t.loadPowerW));
                    msg = buf; });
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
                broadcastByLang(cfg, silent, [&](uint8_t lid, String &msg, String &)
                                {
                    char buf[180];
                    snprintf(buf, sizeof(buf), I18n::str(lid, S::AL_LOW_SOC),
                             static_cast<unsigned>(soc), t.batteryVoltage, static_cast<int>(t.loadPowerW));
                    msg = buf;
                    if (s.estDirection < 0 && s.estMinutes > 0)
                    {
                        msg += I18n::str(lid, S::AL_EST_PREFIX);
                        msg += fmtDuration(static_cast<uint32_t>(s.estMinutes) * 60, lid);
                        msg += fmtEtaClock(s.estEtaEpoch, lid);
                    } });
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
            broadcastByLang(cfg, false, [&](uint8_t lid, String &msg, String &)
                            {
                char buf[160];
                snprintf(buf, sizeof(buf), I18n::str(lid, S::AL_FAULT),
                         static_cast<unsigned>(t.errorMask[0]),
                         static_cast<unsigned>(t.errorMask[1]),
                         static_cast<unsigned>(t.errorMask[2]));
                msg = buf; });
        }
        else if (!hasErr && faultActive_)
        {
            memset(lastErrMask_, 0, sizeof(lastErrMask_));
            faultActive_ = false;
            broadcastStr(cfg, silent, S::AL_FAULT_CLEAR);
        }
    }

    const int16_t maxRadC = (t.acRadiatorTempC > t.dcRadiatorTempC) ? t.acRadiatorTempC : t.dcRadiatorTempC;
    if (!overheatSent_ && (maxRadC >= OVERHEAT_RAD_C || t.transformerTempC >= OVERHEAT_TR_C))
    {
        overheatSent_ = true;
        broadcastByLang(cfg, false, [&](uint8_t lid, String &msg, String &)
                        {
            char buf[180];
            snprintf(buf, sizeof(buf), I18n::str(lid, S::AL_OVERHEAT),
                     static_cast<int>(maxRadC), static_cast<int>(t.transformerTempC), static_cast<int>(t.loadPowerW));
            msg = buf; });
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
            broadcastByLang(cfg, false, [&](uint8_t lid, String &msg, String &)
                            {
                char buf[160];
                snprintf(buf, sizeof(buf), I18n::str(lid, S::AL_OVERLOAD),
                         static_cast<unsigned>(t.loadPercent), static_cast<int>(t.loadPowerW));
                msg = buf; });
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
        awayFastSinceMs_ = 0;
        lastAwayFastAlertMs_ = 0;
        if (away.autoEnabled && away.overrideMode == AwayOverride::None)
        {
            if (away.effectiveAway)
            {
                broadcastByLang(cfg, true, [&](uint8_t lid, String &msg, String &kb)
                                {
                    char buf[220];
                    snprintf(buf, sizeof(buf), I18n::str(lid, S::AL_AWAY_AUTO_ON),
                             static_cast<unsigned>(away.maxLoadW), static_cast<unsigned>(away.delayMin));
                    msg = buf;
                    kb = buildAwayQuickKeyboard(cfg, away, false, lid); });
            }
            else
            {
                broadcastStr(cfg, true, S::AL_AWAY_AUTO_OFF);
            }
        }
    }

    if (away.effectiveAway)
    {
        auto formatBatt = [&](uint8_t lid, char *buf, size_t len)
        {
            if (t.bmsValid && t.bmsSoc >= 0)
                snprintf(buf, len, "%d%%", static_cast<int>(t.bmsSoc));
            else
                snprintf(buf, len, I18n::str(lid, S::UNIT_V_FMT), t.batteryVoltage);
        };

        // Parallel emergency high-load watchdog (e.g., >1500 W for 1 min)
        if (away.fastLoadW > 0 && away.fastLoadW > away.maxLoadW)
        {
            if (t.loadPowerW >= static_cast<int16_t>(away.fastLoadW))
            {
                if (awayFastSinceMs_ == 0)
                {
                    awayFastSinceMs_ = nowMs;
                }
                else
                {
                    const uint32_t fastDelayMs = static_cast<uint32_t>(away.fastDelayMin) * 60000UL;
                    if ((nowMs - awayFastSinceMs_) >= fastDelayMs &&
                        (lastAwayFastAlertMs_ == 0 || (nowMs - lastAwayFastAlertMs_) >= AWAY_FAST_COOLDOWN_MS))
                    {
                        lastAwayFastAlertMs_ = nowMs;
                        lastAwayAlertMs_ = nowMs; // Avoid duplicate normal alert right after emergency
                        const uint32_t heldSec = (nowMs - awayFastSinceMs_) / 1000;
                        broadcastByLang(cfg, false, [&](uint8_t lid, String &msg, String &kb)
                                        {
                            char battBuf[32];
                            formatBatt(lid, battBuf, sizeof(battBuf));
                            char buf[384];
                            snprintf(buf, sizeof(buf), I18n::str(lid, S::AL_AWAY_EMERG),
                                     static_cast<int>(t.loadPowerW),
                                     static_cast<unsigned>(away.fastLoadW),
                                     fmtDuration(heldSec, lid).c_str(),
                                     battBuf,
                                     I18n::str(lid, confirmedOnBatt_ ? S::STATE_ON_BATT : S::STATE_ON_GRID));
                            msg = buf;
                            kb = buildAwayQuickKeyboard(cfg, away, true, lid); });
                    }
                }
            }
            else if (t.loadPowerW + 50 < static_cast<int16_t>(away.fastLoadW))
            {
                awayFastSinceMs_ = 0;
            }
        }
        else
        {
            awayFastSinceMs_ = 0;
        }

        // Standard away watchdog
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
                    broadcastByLang(cfg, false, [&](uint8_t lid, String &msg, String &kb)
                                    {
                        char battBuf[32];
                        formatBatt(lid, battBuf, sizeof(battBuf));
                        char buf[384];
                        snprintf(buf, sizeof(buf), I18n::str(lid, S::AL_AWAY_HIGH),
                                 static_cast<int>(t.loadPowerW),
                                 static_cast<unsigned>(away.maxLoadW),
                                 fmtDuration(heldSec, lid).c_str(),
                                 battBuf,
                                 I18n::str(lid, confirmedOnBatt_ ? S::STATE_ON_BATT : S::STATE_ON_GRID));
                        msg = buf;
                        kb = buildAwayQuickKeyboard(cfg, away, false, lid); });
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
        awayFastSinceMs_ = 0;
        lastAwayFastAlertMs_ = 0;
    }
}

String TelegramBot::buildAwayMenuMessage(uint8_t langId) const
{
    const AwayRuntimeState st = settings_.getAwayState();
    S srcId = S::AWAY_SRC_MANUAL;
    if (st.autoEnabled)
    {
        if (st.overrideMode == AwayOverride::ForceOn)
            srcId = S::AWAY_SRC_FORCE_ON;
        else if (st.overrideMode == AwayOverride::ForceOff)
            srcId = S::AWAY_SRC_FORCE_OFF;
        else if (st.presenceKnown)
            srcId = st.presenceHome ? S::AWAY_SRC_HOME : S::AWAY_SRC_AWAY;
        else
            srcId = S::AWAY_SRC_WAIT;
    }

    char buf[512];
    if (st.fastLoadW > 0 && st.fastLoadW > st.maxLoadW)
    {
        snprintf(buf, sizeof(buf), I18n::str(langId, S::AWAY_MENU_FULL),
                 st.effectiveAway ? "🚪" : "🏠",
                 I18n::str(langId, st.effectiveAway ? S::WORD_ON : S::WORD_OFF),
                 I18n::str(langId, srcId),
                 static_cast<unsigned>(st.maxLoadW),
                 static_cast<unsigned>(st.delayMin),
                 static_cast<unsigned>(st.fastLoadW),
                 static_cast<unsigned>(st.fastDelayMin));
    }
    else
    {
        snprintf(buf, sizeof(buf), I18n::str(langId, S::AWAY_MENU_BASIC),
                 st.effectiveAway ? "🚪" : "🏠",
                 I18n::str(langId, st.effectiveAway ? S::WORD_ON : S::WORD_OFF),
                 I18n::str(langId, srcId),
                 static_cast<unsigned>(st.maxLoadW),
                 static_cast<unsigned>(st.delayMin));
    }
    return String(buf);
}

String TelegramBot::buildLangMenuMessage(const AppSettings &cfg, const char *curLangCode, uint8_t langId) const
{
    char curBuf[64];
    if (!curLangCode || curLangCode[0] == '\0')
    {
        const I18n::LangMeta &devMeta = I18n::langMeta(I18n::resolveLangId(cfg.lang));
        snprintf(curBuf, sizeof(curBuf), I18n::str(langId, S::LANG_AUTO_LABEL), devMeta.name);
    }
    else
    {
        const I18n::LangMeta &m = I18n::langMeta(I18n::resolveLangId(curLangCode));
        if (m.flag && m.flag[0] != '\0')
            snprintf(curBuf, sizeof(curBuf), "%s %s", m.flag, m.name);
        else
            strlcpy(curBuf, m.name, sizeof(curBuf));
    }

    char buf[256];
    snprintf(buf, sizeof(buf), I18n::str(langId, S::LANG_MENU), curBuf);
    return String(buf);
}

String TelegramBot::buildStatusMessage(const AppSettings &cfg, uint8_t langId) const
{
    const InverterTelemetry t = inverter_.getSnapshot();
    const TrackerSnapshot s = inverter_.getTrackerSnapshot();

    if (!t.valid)
        return I18n::str(langId, S::ST_NO_RS485);

    String out;
    out.reserve(512);
    char buf[160];

    snprintf(buf, sizeof(buf), "%s (%s)\n",
             I18n::str(langId, s.onBattery ? S::ST_ON_BATT : S::ST_ON_GRID),
             fmtDuration(s.modeDurationSec, langId).c_str());
    out += buf;

    const S dirId = (t.batteryPowerW > 15) ? S::ST_DIR_CHG
                                           : (t.batteryPowerW < -15 ? S::ST_DIR_DIS : S::ST_DIR_IDLE);
    const int absBattW = (t.batteryPowerW < 0) ? -t.batteryPowerW : t.batteryPowerW;
    if (t.bmsValid && t.bmsSoc >= 0)
        snprintf(buf, sizeof(buf), I18n::str(langId, S::ST_BATT_SOC),
                 static_cast<int>(t.bmsSoc), t.batteryVoltage, I18n::str(langId, dirId), absBattW);
    else
        snprintf(buf, sizeof(buf), I18n::str(langId, S::ST_BATT_V),
                 t.batteryVoltage, I18n::str(langId, dirId), absBattW);
    out += buf;

    if (s.estDirection < 0 && s.estMinutes > 0)
    {
        out += I18n::str(langId, S::ST_REM_PREFIX);
        out += fmtDuration(static_cast<uint32_t>(s.estMinutes) * 60, langId);
        out += fmtEtaClock(s.estEtaEpoch, langId);
        out += '\n';
    }
    else if (s.estDirection > 0 && s.estMinutes > 0)
    {
        out += I18n::str(langId, S::ST_CHG_PREFIX);
        out += fmtDuration(static_cast<uint32_t>(s.estMinutes) * 60, langId);
        out += fmtEtaClock(s.estEtaEpoch, langId);
        out += '\n';
    }

    snprintf(buf, sizeof(buf), I18n::str(langId, S::ST_LOAD),
             static_cast<int>(t.loadPowerW), static_cast<unsigned>(t.loadPercent));
    out += buf;

    const int gridDrawW = (t.gridPowerW < 0) ? -t.gridPowerW : 0;
    snprintf(buf, sizeof(buf), I18n::str(langId, S::ST_GRID), t.gridVoltage, gridDrawW);
    out += buf;

    const int16_t maxRadC = (t.acRadiatorTempC > t.dcRadiatorTempC) ? t.acRadiatorTempC : t.dcRadiatorTempC;
    snprintf(buf, sizeof(buf), I18n::str(langId, S::ST_TEMP),
             static_cast<int>(maxRadC), static_cast<int>(t.transformerTempC));
    out += buf;

    const AwayRuntimeState away = settings_.getAwayState();
    if (away.effectiveAway)
    {
        const char *tag = away.autoEnabled
                              ? I18n::str(langId, (away.overrideMode == AwayOverride::ForceOn) ? S::TAG_MANUAL : S::TAG_AUTO)
                              : "";
        snprintf(buf, sizeof(buf), I18n::str(langId, S::ST_AWAY_ON),
                 tag, static_cast<unsigned>(away.maxLoadW), static_cast<unsigned>(away.delayMin));
    }
    else
    {
        const char *tag = away.autoEnabled
                              ? I18n::str(langId, (away.overrideMode == AwayOverride::ForceOff) ? S::TAG_MANUAL : S::TAG_AUTO)
                              : "";
        snprintf(buf, sizeof(buf), I18n::str(langId, S::ST_HOME), tag);
    }
    out += buf;

    const OutageSummary sched = outage_.getSummary(cfg);
    if (sched.valid && sched.nextEventEpoch > 0)
    {
        if (s.onBattery && sched.scheduledOffNow)
        {
            snprintf(buf, sizeof(buf), I18n::str(langId, S::AL_SCHED_ON), fmtClockHm(sched.nextEventEpoch).c_str());
            out += buf;
            if (s.estDirection < 0 && s.estEtaEpoch > 0 && (s.estEtaEpoch + 900UL) < sched.nextEventEpoch)
            {
                snprintf(buf, sizeof(buf), I18n::str(langId, S::AL_BATT_SHORT),
                         fmtDuration(sched.nextEventEpoch - s.estEtaEpoch, langId).c_str());
                out += buf;
            }
        }
        else if (!s.onBattery && !sched.scheduledOffNow)
        {
            String range = fmtClockHm(sched.nextEventEpoch);
            if (sched.nextEventEndEpoch > sched.nextEventEpoch)
                range += "–" + fmtClockHm(sched.nextEventEndEpoch);
            snprintf(buf, sizeof(buf), I18n::str(langId, S::AL_NEXT_OUTAGE), range.c_str());
            out += buf;
        }
    }
    return out;
}

String TelegramBot::buildTodayMessage(const AppSettings &cfg, uint8_t langId) const
{
    const TrackerSnapshot s = inverter_.getTrackerSnapshot();
    const DailyRecord &r = s.today;

    String out = I18n::str(langId, S::TODAY_HDR);
    char buf[160];

    snprintf(buf, sizeof(buf), I18n::str(langId, S::TODAY_LOAD), r.loadWh / 1000.0f);
    out += buf;

    if (r.gridNightWh > 5.0f)
        snprintf(buf, sizeof(buf), I18n::str(langId, S::TODAY_GRID_NIGHT),
                 r.gridImportWh / 1000.0f, r.gridNightWh / 1000.0f);
    else
        snprintf(buf, sizeof(buf), I18n::str(langId, S::TODAY_GRID), r.gridImportWh / 1000.0f);
    out += buf;

    snprintf(buf, sizeof(buf), I18n::str(langId, S::TODAY_BATT),
             r.battDischargeWh / 1000.0f, r.battChargeWh / 1000.0f);
    out += buf;

    out += I18n::str(langId, S::TODAY_OFF_PREFIX);
    out += (r.onBatterySec >= 60) ? fmtDuration(r.onBatterySec, langId) : String(I18n::str(langId, S::TODAY_ZERO_MIN));

    if (s.tariffActive)
    {
        snprintf(buf, sizeof(buf), I18n::str(langId, S::TODAY_COST), s.todayCost);
        out += buf;
    }
    return out;
}

String TelegramBot::buildHelpMessage(const AppSettings &cfg, TgRole role, uint8_t langId) const
{
    const AwayRuntimeState away = settings_.getAwayState();
    char buf[1024];
    if (isAdminRole(role))
    {
        snprintf(buf, sizeof(buf), I18n::str(langId, S::HELP_ADMIN),
                 roleIcon(role), roleToLabel(role, langId),
                 static_cast<unsigned>(cfg.tgLowSoc1),
                 static_cast<unsigned>(cfg.tgLowSoc2),
                 static_cast<unsigned>(cfg.tgQuietStart),
                 static_cast<unsigned>(cfg.tgQuietEnd),
                 I18n::str(langId, away.effectiveAway ? S::WORD_ON_SHORT : S::WORD_OFF_SHORT),
                 static_cast<unsigned>(away.maxLoadW),
                 static_cast<unsigned>(away.delayMin));
    }
    else
    {
        snprintf(buf, sizeof(buf), I18n::str(langId, S::HELP_USER),
                 roleIcon(role), roleToLabel(role, langId),
                 static_cast<unsigned>(cfg.tgLowSoc1),
                 static_cast<unsigned>(cfg.tgLowSoc2),
                 static_cast<unsigned>(cfg.tgQuietStart),
                 static_cast<unsigned>(cfg.tgQuietEnd));
    }
    return String(buf);
}