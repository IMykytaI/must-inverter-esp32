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

namespace
{
    constexpr const char *TG_NVS_NAMESPACE = "must_tg";
    constexpr const char *TG_NVS_USERS_KEY = "users";
    constexpr uint8_t TG_STORE_VERSION = 1;

    constexpr uint32_t MIN_VALID_EPOCH = 1704067200UL;
    constexpr int HTTP_CONNECT_MS = 5000;
    constexpr int HTTP_READ_MS = 13000;
    constexpr uint32_t TLS_TIMEOUT_SEC = 13;
    constexpr size_t MAX_RESPONSE_SIZE = 16384;
    constexpr int16_t OVERHEAT_RAD_C = 65;
    constexpr int16_t OVERHEAT_TR_C = 75;
    constexpr uint8_t SOC_HYSTERESIS = 5;

    constexpr const char *KB_STATUS_USER =
        "{\"inline_keyboard\":["
        "[{\"text\":\"🔄 Оновити\",\"callback_data\":\"st:ref\"}]"
        "]}";

    constexpr const char *KB_STATUS_ADMIN =
        "{\"inline_keyboard\":["
        "[{\"text\":\"🔄 Оновити\",\"callback_data\":\"st:ref\"},"
        "{\"text\":\"🚪 Away\",\"callback_data\":\"aw:menu\"}],"
        "[{\"text\":\"➕ Запросити\",\"callback_data\":\"inv:menu\"},"
        "{\"text\":\"👥 Доступ\",\"callback_data\":\"usr:list\"}]"
        "]}";

    constexpr const char *KB_INVITE_MENU =
        "{\"inline_keyboard\":["
        "[{\"text\":\"👤 Для користувача\",\"callback_data\":\"inv:u\"},"
        "{\"text\":\"🔑 Для адміна\",\"callback_data\":\"inv:a\"}],"
        "[{\"text\":\"👥 Доступ\",\"callback_data\":\"usr:list\"},"
        "{\"text\":\"◀️ Назад\",\"callback_data\":\"st:back\"}]"
        "]}";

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

const char *TelegramBot::roleToUk(TgRole role)
{
    switch (role)
    {
    case TgRole::Owner:
        return "Власник";
    case TgRole::Admin:
        return "Адмін";
    case TgRole::User:
        return "Користувач";
    default:
        return "Немає";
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

String TelegramBot::buildStatusKeyboard(TgRole role) const
{
    JsonDocument kb;
    JsonArray rows = kb["inline_keyboard"].to<JsonArray>();

    JsonArray row1 = rows.add<JsonArray>();
    JsonObject refBtn = row1.add<JsonObject>();
    refBtn["text"] = "🔄 Оновити";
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

    if (settings_.get().outageRegion[0] != '\0')
    {
        JsonArray schedRow = rows.add<JsonArray>();
        JsonObject scBtn = schedRow.add<JsonObject>();
        scBtn["text"] = "📅 Графік на день";
        scBtn["callback_data"] = "sc:day";
    }

    if (isAdminRole(role))
    {
        JsonArray row2 = rows.add<JsonArray>();
        JsonObject awBtn = row2.add<JsonObject>();
        awBtn["text"] = "🚪 Поза домом";
        awBtn["callback_data"] = "aw:menu";

        JsonObject usrBtn = row2.add<JsonObject>();
        usrBtn["text"] = "👥 Доступ";
        usrBtn["callback_data"] = "usr:list";
    }

    String out;
    serializeJson(kb, out);
    return out;
}

String TelegramBot::buildAwayKeyboard(const AppSettings &cfg, const AwayRuntimeState &st) const
{
    JsonDocument kb;
    JsonArray rows = kb["inline_keyboard"].to<JsonArray>();

    JsonArray ctrlRow = rows.add<JsonArray>();
    JsonObject onBtn = ctrlRow.add<JsonObject>();
    onBtn["text"] = "🚪 Увімк";
    onBtn["callback_data"] = "aw:on";

    JsonObject offBtn = ctrlRow.add<JsonObject>();
    offBtn["text"] = "🏠 Вимк";
    offBtn["callback_data"] = "aw:off";

    if (st.autoEnabled)
    {
        JsonObject autoBtn = ctrlRow.add<JsonObject>();
        autoBtn["text"] = "🤖 Авто";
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
            char txt[32];
            char cb[16];
            snprintf(txt, sizeof(txt), "%u Вт · %u хв",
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
    backBtn["text"] = "◀️ Назад";
    backBtn["callback_data"] = "st:back";

    String out;
    serializeJson(kb, out);
    return out;
}

String TelegramBot::buildAwayQuickKeyboard(const AppSettings &cfg, const AwayRuntimeState &st, bool isEmergency) const
{
    JsonDocument kb;
    JsonArray rows = kb["inline_keyboard"].to<JsonArray>();
    JsonArray row = rows.add<JsonArray>();

    JsonObject offBtn = row.add<JsonObject>();
    offBtn["text"] = "🏠 Вимкнути режим";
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
            char txt[32];
            char cb[16];
            snprintf(txt, sizeof(txt), "⚡ Поріг %u Вт", static_cast<unsigned>(bestW));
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
        // Не розриваємо багатобайтовий UTF-8 символ (напр. кирилицю)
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
            if (prefs.isKey(TG_NVS_USERS_KEY) &&
                prefs.getBytesLength(TG_NVS_USERS_KEY) == sizeof(TgUserStore))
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
                        users_[userCount_++] = e;
                    }
                    loadedFromBlob = true;
                }
            }
            prefs.end();
        }

        // Одноразова міграція зі старого CSV tg_chat_ids (перший стає Owner, решта Admin)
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
            Serial.printf("[TG] Migrated %u chat IDs into NVS '%s'\n",
                          static_cast<unsigned>(userCount_), TG_NVS_NAMESPACE);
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

TgInviteResult TelegramBot::createInvite(TgRole role)
{
    TgInviteResult res;
    TgRole effectiveRole = (role == TgRole::Admin || role == TgRole::Owner) ? TgRole::Admin : TgRole::User;

    if (xSemaphoreTake(dataMutex_, pdMS_TO_TICKS(200)) == pdTRUE)
    {
        // Bootstrap: найперше запрошення у порожньому боті завжди Admin (-> стане Owner)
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
            // Одноразовий токен — спалюємо одразу після збігу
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

            // Якщо Owner видалено через захищену веб-панель — передаємо статус першому Admin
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

            // Якщо токен змінили або стерли — скидаємо кеш getMe, команди й активні лінки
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

            // Автоматично дістаємо @username бота через /getMe (потрібен для deep links)
            const bool needUsername = (getBotUsername().length() == 0);
            if (needUsername && (lastGetMeAttemptMs_ == 0 || (millis() - lastGetMeAttemptMs_) >= GET_ME_RETRY_MS))
            {
                fetchBotUsername(cfg);
                lastGetMeAttemptMs_ = millis();
            }

            if (testRequested_.exchange(false))
            {
                broadcast(cfg, "✅ Тестове повідомлення від MUST Inverter Monitor!\n\n" + buildStatusMessage(cfg), false, nullptr);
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

void TelegramBot::broadcast(const AppSettings &cfg, const String &text, bool silent, const char *replyMarkupJson)
{
    int64_t ids[MAX_USERS];
    size_t n = 0;

    if (xSemaphoreTake(dataMutex_, pdMS_TO_TICKS(150)) == pdTRUE)
    {
        n = userCount_;
        for (size_t i = 0; i < n; ++i)
            ids[i] = users_[i].chatId;
        xSemaphoreGive(dataMutex_);
    }

    for (size_t i = 0; i < n; ++i)
    {
        if (paused_.load())
            break;
        sendMessage(cfg, ids[i], text, silent, replyMarkupJson);
        if (i + 1 < n)
            vTaskDelay(pdMS_TO_TICKS(50));
    }
}

void TelegramBot::syncChatCommands(const AppSettings &cfg, int64_t chatId, TgRole role)
{
    if (paused_.load() || WiFi.status() != WL_CONNECTED || chatId == 0)
        return;

    if (!isAdminRole(role))
    {
        deleteChatCommands(cfg, chatId);
        return;
    }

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

    char body[896];
    snprintf(body, sizeof(body),
             "{\"scope\":{\"type\":\"chat\",\"chat_id\":%lld},"
             "\"commands\":["
             "{\"command\":\"status\",\"description\":\"Стан інвертора та АКБ\"},"
             "{\"command\":\"schedule\",\"description\":\"Графік відключень на день\"},"
             "{\"command\":\"away\",\"description\":\"Режим «Поза домом»\"},"
             "{\"command\":\"invite\",\"description\":\"Посилання-запрошення\"},"
             "{\"command\":\"users\",\"description\":\"Список доступу\"},"
             "{\"command\":\"today\",\"description\":\"Статистика за сьогодні\"},"
             "{\"command\":\"leave\",\"description\":\"Відписатися від сповіщень\"},"
             "{\"command\":\"help\",\"description\":\"Довідка\"}"
             "]}",
             static_cast<long long>(chatId));

    http.POST(body);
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
        "{\"command\":\"status\",\"description\":\"Стан інвертора та АКБ\"},"
        "{\"command\":\"schedule\",\"description\":\"Графік відключень на день\"},"
        "{\"command\":\"today\",\"description\":\"Статистика за сьогодні\"},"
        "{\"command\":\"leave\",\"description\":\"Відписатися від сповіщень\"},"
        "{\"command\":\"help\",\"description\":\"Довідка\"}"
        "]}";

    const int code = http.POST(body);
    http.end();
    client.stop();

    if (code != 200)
        return;

    commandsRegistered_ = true;

    int64_t adminIds[MAX_USERS];
    TgRole adminRoles[MAX_USERS];
    size_t adminCount = 0;

    if (xSemaphoreTake(dataMutex_, pdMS_TO_TICKS(150)) == pdTRUE)
    {
        for (size_t i = 0; i < userCount_; ++i)
        {
            const TgRole r = static_cast<TgRole>(users_[i].role);
            if (isAdminRole(r))
            {
                adminIds[adminCount] = users_[i].chatId;
                adminRoles[adminCount] = r;
                ++adminCount;
            }
        }
        xSemaphoreGive(dataMutex_);
    }

    for (size_t i = 0; i < adminCount; ++i)
    {
        if (paused_.load())
            break;
        syncChatCommands(cfg, adminIds[i], adminRoles[i]);
        if (i + 1 < adminCount)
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

void TelegramBot::sendInviteLink(const AppSettings &cfg, int64_t chatId, int64_t msgId, bool editMsg, TgRole role)
{
    if (getBotUsername().length() == 0)
        fetchBotUsername(cfg);

    const TgInviteResult inv = createInvite(role);
    if (!inv.ok || inv.url[0] == '\0')
    {
        const String errTxt = "⚠️ Не вдалося отримати @username бота через getMe. Перевір Bot Token та інтернет.";
        if (editMsg)
            editMessageText(cfg, chatId, msgId, errTxt, KB_INVITE_MENU);
        else
            sendMessage(cfg, chatId, errTxt, false, KB_INVITE_MENU);
        return;
    }

    char buf[340];
    snprintf(buf, sizeof(buf),
             "%s Одноразове посилання (%s)\n"
             "⏳ Дійсне: %lu хв\n\n"
             "%s\n\n"
             "Перешли це посилання людині — після натискання Start доступ надається автоматично.",
             roleIcon(inv.role),
             roleToUk(inv.role),
             static_cast<unsigned long>(inv.ttlSec / 60),
             inv.url);

    if (editMsg)
        editMessageText(cfg, chatId, msgId, String(buf), KB_INVITE_MENU);
    else
        sendMessage(cfg, chatId, String(buf), false, KB_INVITE_MENU);
}

void TelegramBot::buildUsersMessageAndKeyboard(TgRole actorRole, int64_t actorChatId, String &outText, String &outMarkup) const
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

    outText = "👥 Список доступу (";
    outText += String(static_cast<unsigned>(count));
    outText += "/";
    outText += String(static_cast<unsigned>(MAX_USERS));
    outText += "):\n\n";

    JsonDocument kb;
    JsonArray rows = kb["inline_keyboard"].to<JsonArray>();

    if (count == 0)
    {
        outText += "Порожньо.";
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
            outText += roleToUk(r);
            if (snap[i].chatId == actorChatId)
                outText += " (ти)";
            outText += "\n";

            const bool canDelete =
                (snap[i].chatId != actorChatId) &&
                ((actorRole == TgRole::Owner && r != TgRole::Owner) ||
                 (actorRole == TgRole::Admin && r == TgRole::User));

            if (canDelete)
            {
                char cbData[32];
                snprintf(cbData, sizeof(cbData), "usr:del:%lld", static_cast<long long>(snap[i].chatId));
                String btnText = "🗑 Видалити ";
                btnText += snap[i].label;

                JsonArray row = rows.add<JsonArray>();
                JsonObject btn = row.add<JsonObject>();
                btn["text"] = btnText;
                btn["callback_data"] = cbData;
            }
        }
    }

    JsonArray navRow = rows.add<JsonArray>();
    JsonObject invBtn = navRow.add<JsonObject>();
    invBtn["text"] = "➕ Створити лінк";
    invBtn["callback_data"] = "inv:menu";
    JsonObject refBtn = navRow.add<JsonObject>();
    refBtn["text"] = "🔄 Оновити";
    refBtn["callback_data"] = "usr:list";

    JsonArray backRow = rows.add<JsonArray>();
    JsonObject backBtn = backRow.add<JsonObject>();
    backBtn["text"] = "◀️ Назад";
    backBtn["callback_data"] = "st:back";

    outMarkup = "";
    serializeJson(kb, outMarkup);
}

void TelegramBot::handleCallback(const AppSettings &cfg, int64_t chatId, int64_t msgId, const char *cbId, const String &data)
{
    const TgRole role = getUserRole(chatId);
    if (role == TgRole::None)
    {
        answerCallbackQuery(cfg, cbId, "⛔ Доступ закрито");
        return;
    }

    if (data == "st:ref" || data == "st:back")
    {
        answerCallbackQuery(cfg, cbId, (data == "st:ref") ? "Оновлено" : nullptr);
        editMessageText(cfg, chatId, msgId, buildStatusMessage(cfg), buildStatusKeyboard(role).c_str());
        return;
    }

    if (data == "sc:day")
    {
        answerCallbackQuery(cfg, cbId, "Оновлено");
        static constexpr const char *KB_SCHED =
            "{\"inline_keyboard\":[["
            "{\"text\":\"🔄 Оновити\",\"callback_data\":\"sc:day\"},"
            "{\"text\":\"◀️ Назад\",\"callback_data\":\"st:back\"}"
            "]]}";
        editMessageText(cfg, chatId, msgId, outage_.buildScheduleText(cfg), KB_SCHED);
        return;
    }

    if (!isAdminRole(role))
    {
        answerCallbackQuery(cfg, cbId, "⛔ Потрібні права Admin");
        return;
    }

    if (data == "inv:menu")
    {
        answerCallbackQuery(cfg, cbId, nullptr);
        editMessageText(cfg, chatId, msgId,
                        "➕ Обери тип одноразового посилання (дійсне 15 хв):",
                        KB_INVITE_MENU);
        return;
    }

    if (data == "inv:u")
    {
        answerCallbackQuery(cfg, cbId, "Створено лінк User");
        sendInviteLink(cfg, chatId, msgId, true, TgRole::User);
        return;
    }

    if (data == "inv:a")
    {
        answerCallbackQuery(cfg, cbId, "Створено лінк Admin");
        sendInviteLink(cfg, chatId, msgId, true, TgRole::Admin);
        return;
    }

    if (data == "usr:list")
    {
        answerCallbackQuery(cfg, cbId, "Оновлено");
        String txt, kb;
        buildUsersMessageAndKeyboard(role, chatId, txt, kb);
        editMessageText(cfg, chatId, msgId, txt, kb.c_str());
        return;
    }

    if (data.startsWith("usr:del:"))
    {
        const int64_t targetId = static_cast<int64_t>(strtoll(data.c_str() + 8, nullptr, 10));
        char removedLabel[24] = "";
        if (removeUserByActor(chatId, targetId, removedLabel, sizeof(removedLabel)))
        {
            char toast[48];
            snprintf(toast, sizeof(toast), "Видалено: %s", removedLabel);
            answerCallbackQuery(cfg, cbId, toast);
            deleteChatCommands(cfg, targetId);
        }
        else
        {
            answerCallbackQuery(cfg, cbId, "⛔ Неможливо видалити");
        }
        String txt, kb;
        buildUsersMessageAndKeyboard(role, chatId, txt, kb);
        editMessageText(cfg, chatId, msgId, txt, kb.c_str());
        return;
    }

    if (data == "aw:menu")
    {
        answerCallbackQuery(cfg, cbId, nullptr);
        const AwayRuntimeState st = settings_.getAwayState();
        editMessageText(cfg, chatId, msgId, buildAwayMenuMessage(), buildAwayKeyboard(cfg, st).c_str());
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
        answerCallbackQuery(cfg, cbId, "Режим «Поза домом» УВІМК");
        editMessageText(cfg, chatId, msgId, buildAwayMenuMessage(), buildAwayKeyboard(settings_.get(), st).c_str());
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
        answerCallbackQuery(cfg, cbId, "Режим «Поза домом» ВИМК");
        editMessageText(cfg, chatId, msgId, buildAwayMenuMessage(), buildAwayKeyboard(settings_.get(), st).c_str());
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
        answerCallbackQuery(cfg, cbId, st.autoEnabled ? "Повернуто в авторежим" : "Авторежим вимкнено в налаштуваннях");
        editMessageText(cfg, chatId, msgId, buildAwayMenuMessage(), buildAwayKeyboard(settings_.get(), st).c_str());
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
            char toast[48];
            snprintf(toast, sizeof(toast), "УВІМК (>%u Вт / %u хв)",
                     static_cast<unsigned>(w), static_cast<unsigned>(m));
            answerCallbackQuery(cfg, cbId, toast);
            editMessageText(cfg, chatId, msgId, buildAwayMenuMessage(), buildAwayKeyboard(settings_.get(), st).c_str());
        }
        else
        {
            answerCallbackQuery(cfg, cbId, "Пресет вимкнено");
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
            char toast[44];
            snprintf(toast, sizeof(toast), "УВІМК (>%ld Вт)", parsedW);
            answerCallbackQuery(cfg, cbId, toast);
            editMessageText(cfg, chatId, msgId, buildAwayMenuMessage(), buildAwayKeyboard(settings_.get(), st).c_str());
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

    // Обробка deep-link запрошення: /start <token> (тільки в приватному чаті)
    if (cmd == "/start" && arg.length() > 0 && isPrivate)
    {
        TgRole grantedRole = TgRole::None;
        int64_t ownerId = 0;
        const InviteResult invRes = consumeInviteAndAddUser(chatId, label, arg.c_str(), grantedRole, ownerId);

        if (invRes == InviteResult::Added || invRes == InviteResult::Upgraded)
        {
            String welcome = (invRes == InviteResult::Added)
                                 ? "✅ Доступ надано!\n"
                                 : "🔼 Роль оновлено!\n";
            welcome += "Твоя роль: ";
            welcome += roleIcon(grantedRole);
            welcome += " ";
            welcome += roleToUk(grantedRole);
            welcome += "\n\n";
            welcome += buildHelpMessage(cfg, grantedRole);
            sendMessage(cfg, chatId, welcome, false, buildStatusKeyboard(grantedRole).c_str());
            syncChatCommands(cfg, chatId, grantedRole);

            if (ownerId != 0 && ownerId != chatId)
            {
                char note[128];
                snprintf(note, sizeof(note), "ℹ️ %s %s (%s)",
                         (invRes == InviteResult::Added) ? "Підключено" : "Підвищено до",
                         label, roleToUk(grantedRole));
                sendMessage(cfg, ownerId, String(note), true, nullptr);
            }
            return;
        }

        if (invRes == InviteResult::AlreadyHigher)
        {
            sendMessage(cfg, chatId, "ℹ️ У тебе вже є рівний або вищий доступ (роль не змінено).",
                        false, buildStatusKeyboard(grantedRole).c_str());
            return;
        }

        if (invRes == InviteResult::ListFull)
        {
            sendMessage(cfg, chatId, "⚠️ Досягнуто ліміт користувачів (10). Звернися до адміністратора.", false, nullptr);
            return;
        }

        // Невірний або протермінований токен
        if (getUserRole(chatId) != TgRole::None)
        {
            sendMessage(cfg, chatId, "⚠️ Це посилання-запрошення вже недійсне або використане.", false, nullptr);
        }
        else if (lastDeniedReplyMs_ == 0 || (millis() - lastDeniedReplyMs_) >= DENIED_REPLY_COOLDOWN_MS)
        {
            lastDeniedReplyMs_ = millis();
            sendMessage(cfg, chatId, "🔒 Доступ закрито. Потрібне актуальне посилання-запрошення від адміністратора.", false, nullptr);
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
            sendMessage(cfg, chatId, "🔒 Доступ закрито. Потрібне посилання-запрошення від адміністратора.", false, nullptr);
        }
        return;
    }

    if (cmd == "/status")
    {
        sendMessage(cfg, chatId, buildStatusMessage(cfg), false, buildStatusKeyboard(role).c_str());
    }
    else if (cmd == "/today")
    {
        sendMessage(cfg, chatId, buildTodayMessage(cfg), false);
    }
    else if (cmd == "/schedule")
    {
        static constexpr const char *KB_SCHED =
            "{\"inline_keyboard\":[["
            "{\"text\":\"🔄 Оновити\",\"callback_data\":\"sc:day\"},"
            "{\"text\":\"◀️ Назад\",\"callback_data\":\"st:back\"}"
            "]]}";
        sendMessage(cfg, chatId, outage_.buildScheduleText(cfg), false, KB_SCHED);
    }
    else if (cmd == "/leave")
    {
        char leftLabel[24] = "";
        int64_t ownerId = 0;
        if (leaveUser(chatId, leftLabel, sizeof(leftLabel), ownerId))
        {
            sendMessage(cfg, chatId, "👋 Тебе відписано від сповіщень MUST Inverter Bot.", false, nullptr);
            deleteChatCommands(cfg, chatId);
            if (ownerId != 0 && ownerId != chatId)
            {
                char note[128];
                snprintf(note, sizeof(note), "ℹ️ Користувач %s відписався (/leave).", leftLabel);
                sendMessage(cfg, ownerId, String(note), true, nullptr);
            }
        }
        else
        {
            sendMessage(cfg, chatId, "⚠️ Основний адмін (Owner) не може відписатися. Для скидання використовуй /settings.", false, nullptr);
        }
    }
    else if (cmd == "/invite")
    {
        if (!isAdminRole(role))
        {
            sendMessage(cfg, chatId, "⛔ Створення запрошень доступне лише Admin.", false, nullptr);
            return;
        }
        String argLow = arg;
        argLow.toLowerCase();
        if (argLow == "user")
            sendInviteLink(cfg, chatId, 0, false, TgRole::User);
        else if (argLow == "admin")
            sendInviteLink(cfg, chatId, 0, false, TgRole::Admin);
        else
            sendMessage(cfg, chatId, "➕ Обери тип одноразового посилання (дійсне 15 хв):", false, KB_INVITE_MENU);
    }
    else if (cmd == "/users")
    {
        if (!isAdminRole(role))
        {
            sendMessage(cfg, chatId, "⛔ Список доступу доступний лише Admin.", false, nullptr);
            return;
        }
        String txt, kb;
        buildUsersMessageAndKeyboard(role, chatId, txt, kb);
        sendMessage(cfg, chatId, txt, false, kb.c_str());
    }
    else if (cmd == "/away")
    {
        if (!isAdminRole(role))
        {
            sendMessage(cfg, chatId, "⛔ Керування режимом «Поза домом» доступне лише адміну.", false, nullptr);
            return;
        }

        if (arg.length() == 0)
        {
            const AwayRuntimeState st = settings_.getAwayState();
            sendMessage(cfg, chatId, buildAwayMenuMessage(), false, buildAwayKeyboard(cfg, st).c_str());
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
                sendMessage(cfg, chatId, "⚠️ Вкажи поріг 50–10000 Вт або обери кнопку нижче:",
                            false, buildAwayKeyboard(cfg, st).c_str());
                return;
            }
        }

        awayHighSinceMs_ = 0;
        lastAwayAlertMs_ = 0;
        awayFastSinceMs_ = 0;
        lastAwayFastAlertMs_ = 0;
        const AwayRuntimeState st = settings_.getAwayState();
        lastEffectiveAway_ = st.effectiveAway;
        sendMessage(cfg, chatId, buildAwayMenuMessage(), false, buildAwayKeyboard(settings_.get(), st).c_str());
    }
    else if (cmd == "/start" || cmd == "/help")
    {
        sendMessage(cfg, chatId, buildHelpMessage(cfg, role), false, buildStatusKeyboard(role).c_str());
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

            if (out.valid && out.scheduledOffNow && out.nextEventEpoch > 0)
            {
                msg += "\n📅 За графіком світло о " + fmtClockHm(out.nextEventEpoch);
                if (s.estDirection < 0 && s.estEtaEpoch > 0 && (s.estEtaEpoch + 900UL) < out.nextEventEpoch)
                {
                    msg += "\n⚠️ АКБ може сісти на ~" + fmtDuration(out.nextEventEpoch - s.estEtaEpoch) + " раніше";
                }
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

            if (out.valid && !out.scheduledOffNow && out.nextEventEpoch > 0)
            {
                msg += "\n📅 Наступне відключення: " + fmtClockHm(out.nextEventEpoch);
                if (out.nextEventEndEpoch > out.nextEventEpoch)
                    msg += "–" + fmtClockHm(out.nextEventEndEpoch);
            }
            
            broadcast(cfg, msg, silent);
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
                String msg = "⏳ За графіком (черга " + String(out.queue) + ") світло вимкнуть через ~" +
                             String(remMin) + " хв (" + fmtClockHm(out.nextEventEpoch);
                if (out.nextEventEndEpoch > out.nextEventEpoch)
                    msg += "–" + fmtClockHm(out.nextEventEndEpoch);
                msg += ")";
                if (t.bmsValid && t.bmsSoc >= 0)
                    msg += "\n🔋 Заряд АКБ: " + String(t.bmsSoc) + "%";
                broadcast(cfg, msg, silent);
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
        awayFastSinceMs_ = 0;
        lastAwayFastAlertMs_ = 0;
        if (away.autoEnabled && away.overrideMode == AwayOverride::None)
        {
            char buf[220];
            if (away.effectiveAway)
            {
                snprintf(buf, sizeof(buf),
                         "🚪 Авторежим «Поза домом» УВІМК\nПоріг: >%u Вт / %u хв",
                         static_cast<unsigned>(away.maxLoadW),
                         static_cast<unsigned>(away.delayMin));
                broadcast(cfg, String(buf), true, buildAwayQuickKeyboard(cfg, away, false).c_str());
            }
            else
            {
                broadcast(cfg, "🏠 Авторежим «Поза домом» ВИМК (повернення додому)", true);
            }
        }
    }

    if (away.effectiveAway)
    {
        char battBuf[32];
        if (t.bmsValid && t.bmsSoc >= 0)
            snprintf(battBuf, sizeof(battBuf), "%d%%", t.bmsSoc);
        else
            snprintf(battBuf, sizeof(battBuf), "%.1f В", t.batteryVoltage);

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
                        char buf[260];
                        snprintf(buf, sizeof(buf),
                                 "🚨 ВИСОКЕ НАВАНТАЖЕННЯ ПОЗА ДОМОМ!\n"
                                 "🏠 Навантаження: %d Вт (екстр. поріг: >%u Вт)\n"
                                 "⏱ Тримається: %s\n"
                                 "🔋 АКБ: %s | %s",
                                 t.loadPowerW,
                                 static_cast<unsigned>(away.fastLoadW),
                                 fmtDuration(heldSec).c_str(),
                                 battBuf,
                                 confirmedOnBatt_ ? "Від батареї" : "Від мережі");
                        broadcast(cfg, String(buf), false, buildAwayQuickKeyboard(cfg, away, true).c_str());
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
                    char buf[240];
                    snprintf(buf, sizeof(buf),
                             "🚪 Поза домом: підвищене навантаження\n"
                             "🏠 Навантаження: %d Вт (поріг: >%u Вт)\n"
                             "⏱ Тримається: %s\n"
                             "🔋 АКБ: %s | %s",
                             t.loadPowerW,
                             static_cast<unsigned>(away.maxLoadW),
                             fmtDuration(heldSec).c_str(),
                             battBuf,
                             confirmedOnBatt_ ? "Від батареї" : "Від мережі");
                    broadcast(cfg, String(buf), false, buildAwayQuickKeyboard(cfg, away, false).c_str());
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

String TelegramBot::buildAwayMenuMessage() const
{
    const AwayRuntimeState st = settings_.getAwayState();
    const char *srcStr = "ручний";
    if (st.autoEnabled)
    {
        if (st.overrideMode == AwayOverride::ForceOn)
            srcStr = "авто (ручн. УВІМК до зміни статусу)";
        else if (st.overrideMode == AwayOverride::ForceOff)
            srcStr = "авто (ручн. ВИМК до зміни статусу)";
        else
            srcStr = st.presenceKnown ? (st.presenceHome ? "авто (вдома)" : "авто (поза домом)")
                                      : "авто (очікування сигналу роутера)";
    }

    char buf[400];
    if (st.fastLoadW > 0 && st.fastLoadW > st.maxLoadW)
    {
        snprintf(buf, sizeof(buf),
                 "%s Режим «Поза домом»: %s\n"
                 "📡 Керування: %s\n"
                 "⚡ Основний поріг: >%u Вт довше %u хв\n"
                 "🚨 Екстрений поріг: >%u Вт довше %u хв",
                 st.effectiveAway ? "🚪" : "🏠",
                 st.effectiveAway ? "УВІМКНЕНО" : "ВИМКНЕНО",
                 srcStr,
                 static_cast<unsigned>(st.maxLoadW),
                 static_cast<unsigned>(st.delayMin),
                 static_cast<unsigned>(st.fastLoadW),
                 static_cast<unsigned>(st.fastDelayMin));
    }
    else
    {
        snprintf(buf, sizeof(buf),
                 "%s Режим «Поза домом»: %s\n"
                 "📡 Керування: %s\n"
                 "⚡ Поріг тривоги: >%u Вт довше %u хв",
                 st.effectiveAway ? "🚪" : "🏠",
                 st.effectiveAway ? "УВІМКНЕНО" : "ВИМКНЕНО",
                 srcStr,
                 static_cast<unsigned>(st.maxLoadW),
                 static_cast<unsigned>(st.delayMin));
    }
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
        snprintf(buf, sizeof(buf), "🚪 Поза домом: УВІМК%s (>%u Вт / %u хв)",
                 away.autoEnabled ? (away.overrideMode == AwayOverride::ForceOn ? " [ручн.]" : " [авто]") : "",
                 away.maxLoadW, away.delayMin);
    }
    else
    {
        snprintf(buf, sizeof(buf), "🏠 Вдома%s",
                 away.autoEnabled ? (away.overrideMode == AwayOverride::ForceOff ? " [ручн.]" : " [авто]") : "");
    }
    out += buf;
    const OutageSummary sched = outage_.getSummary(cfg);
    if (sched.valid && sched.nextEventEpoch > 0)
    {
        if (s.onBattery && sched.scheduledOffNow)
        {
            out += "\n📅 За графіком світло о " + fmtClockHm(sched.nextEventEpoch);
            if (s.estDirection < 0 && s.estEtaEpoch > 0 && (s.estEtaEpoch + 900UL) < sched.nextEventEpoch)
            {
                out += "\n⚠️ АКБ може сісти на ~" + fmtDuration(sched.nextEventEpoch - s.estEtaEpoch) + " раніше";
            }
        }
        else if (!s.onBattery && !sched.scheduledOffNow)
        {
            out += "\n📅 Наступне відключення: " + fmtClockHm(sched.nextEventEpoch);
            if (sched.nextEventEndEpoch > sched.nextEventEpoch)
                out += "–" + fmtClockHm(sched.nextEventEndEpoch);
        }
    }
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

String TelegramBot::buildHelpMessage(const AppSettings &cfg, TgRole role) const
{
    const AwayRuntimeState away = settings_.getAwayState();
    char buf[768];
    if (isAdminRole(role))
    {
        snprintf(buf, sizeof(buf),
                 "🤖 MUST Inverter Bot (%s %s)\n\n"
                 "/status — стан інвертора (з кнопками)\n"
                 "/today — підсумок енергії та вартості\n"
                 "/away — режим «Поза домом»\n"
                 "/invite — посилання-запрошення\n"
                 "/users — список доступу та видалення\n"
                 "/leave — відписатися (окрім Власника)\n\n"
                 "Налаштування:\n"
                 "• Поріг АКБ: %u%% / %u%%\n"
                 "• Тихі години: %02u:00–%02u:00\n"
                 "• Поза домом: %s (>%u Вт, %u хв)",
                 roleIcon(role), roleToUk(role),
                 cfg.tgLowSoc1, cfg.tgLowSoc2,
                 cfg.tgQuietStart, cfg.tgQuietEnd,
                 away.effectiveAway ? "УВІМК" : "вимк",
                 away.maxLoadW, away.delayMin);
    }
    else
    {
        snprintf(buf, sizeof(buf),
                 "🤖 MUST Inverter Bot (%s %s)\n\n"
                 "/status — стан інвертора\n"
                 "/today — підсумок енергії та вартості\n"
                 "/leave — відписатися від сповіщень\n\n"
                 "Сповіщення:\n"
                 "• Поріг АКБ: %u%% / %u%%\n"
                 "• Тихі години: %02u:00–%02u:00",
                 roleIcon(role), roleToUk(role),
                 cfg.tgLowSoc1, cfg.tgLowSoc2,
                 cfg.tgQuietStart, cfg.tgQuietEnd);
    }
    return String(buf);
}