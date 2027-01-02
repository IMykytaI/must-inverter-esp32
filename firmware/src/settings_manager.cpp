#include "settings_manager.h"
#include "config.h"
#include <Preferences.h>
#include <math.h>
#include "i18n.h"

namespace
{
    constexpr const char *CFG_NAMESPACE = "must_cfg";
}

SettingsManager::SettingsManager()
{
    mutex_ = xSemaphoreCreateMutex();
    applyDefaults(data_);
}

void SettingsManager::buildDefaultHostname(char *dst, size_t dstSize)
{
    if (!dst || dstSize == 0)
        return;
    const uint64_t mac = ESP.getEfuseMac();
    const uint8_t b4 = static_cast<uint8_t>((mac >> 32) & 0xFF);
    const uint8_t b5 = static_cast<uint8_t>((mac >> 40) & 0xFF);
    snprintf(dst, dstSize, "must-%02x%02x", b4, b5);
}

void SettingsManager::buildDefaultApSsid(char *dst, size_t dstSize)
{
    if (!dst || dstSize == 0)
        return;
    const uint64_t mac = ESP.getEfuseMac();
    const uint8_t b4 = static_cast<uint8_t>((mac >> 32) & 0xFF);
    const uint8_t b5 = static_cast<uint8_t>((mac >> 40) & 0xFF);
    snprintf(dst, dstSize, "MUST-Inverter-%02X%02X", b4, b5);
}

void SettingsManager::applyDefaults(AppSettings &cfg)
{
    cfg = AppSettings{};
    strlcpy(cfg.wifiSsid, Config::WIFI_SSID, sizeof(cfg.wifiSsid));
    strlcpy(cfg.wifiPass, Config::WIFI_PASS, sizeof(cfg.wifiPass));
    strlcpy(cfg.adminPass, Config::OTA_PASS, sizeof(cfg.adminPass));
    strlcpy(cfg.ntpServer, Config::DEFAULT_NTP_SERVER, sizeof(cfg.ntpServer));
    buildDefaultHostname(cfg.hostname, sizeof(cfg.hostname));
    cfg.slaveId = Config::MUST_SLAVE_ID;
    cfg.baudRate = Config::RS485_BAUD;
}

void SettingsManager::sanitize(AppSettings &cfg)
{
    if (cfg.adminPass[0] == '\0')
        strlcpy(cfg.adminPass, "admin", sizeof(cfg.adminPass));
    if (cfg.ntpServer[0] == '\0')
        strlcpy(cfg.ntpServer, Config::DEFAULT_NTP_SERVER, sizeof(cfg.ntpServer));
    {
        char cleanHost[sizeof(cfg.hostname)] = "";
        size_t w = 0;
        for (size_t i = 0; cfg.hostname[i] != '\0' && w + 1 < sizeof(cleanHost); ++i)
        {
            char c = cfg.hostname[i];
            if (c == '.' && w > 0)
                break; // Strip ".local" suffix if entered
            if (c >= 'A' && c <= 'Z')
                c = static_cast<char>(c - 'A' + 'a');
            if (c == '_' || c == ' ')
                c = '-';
            const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
            if (!ok || (c == '-' && w == 0))
                continue;
            cleanHost[w++] = c;
        }
        while (w > 0 && cleanHost[w - 1] == '-')
            --w;
        cleanHost[w] = '\0';

        if (w < 2)
            buildDefaultHostname(cfg.hostname, sizeof(cfg.hostname));
        else
            strlcpy(cfg.hostname, cleanHost, sizeof(cfg.hostname));
    }
    if (cfg.slaveId < 1 || cfg.slaveId > 247)
        cfg.slaveId = Config::MUST_SLAVE_ID;
    if (cfg.baudRate != 9600 && cfg.baudRate != 19200 && cfg.baudRate != 38400)
        cfg.baudRate = Config::RS485_BAUD;
    if (cfg.batteryCapacityWh < 100 || cfg.batteryCapacityWh > 60000)
        cfg.batteryCapacityWh = 5120;
    if (cfg.reserveSocPct > 50)
        cfg.reserveSocPct = 10;
    if (cfg.tariffDay < 0.0f || cfg.tariffDay > 10000.0f)
        cfg.tariffDay = 0.0f;
    if (cfg.tariffNight < 0.0f || cfg.tariffNight > 10000.0f)
        cfg.tariffNight = 0.0f;
    if (cfg.tgLowSoc1 > 95)
        cfg.tgLowSoc1 = 20;
    if (cfg.tgLowSoc2 > 95)
        cfg.tgLowSoc2 = 10;
    if (cfg.tgQuietStart > 23)
        cfg.tgQuietStart = 23;
    if (cfg.tgQuietEnd > 23)
        cfg.tgQuietEnd = 7;
    if (cfg.awayMaxLoadW < 50 || cfg.awayMaxLoadW > 10000)
        cfg.awayMaxLoadW = 450;
    if (cfg.awayDelayMin < 1 || cfg.awayDelayMin > 120)
        cfg.awayDelayMin = 10;
    if (cfg.awayFastLoadW != 0 && (cfg.awayFastLoadW < 100 || cfg.awayFastLoadW > 10000))
        cfg.awayFastLoadW = 1500;
    if (cfg.awayFastDelayMin < 1 || cfg.awayFastDelayMin > 60)
        cfg.awayFastDelayMin = 1;
    for (size_t i = 0; i < AppSettings::AWAY_PRESET_COUNT; ++i)
    {
        if (cfg.awayPresets[i].loadW != 0 &&
            (cfg.awayPresets[i].loadW < 50 || cfg.awayPresets[i].loadW > 10000))
        {
            cfg.awayPresets[i].loadW = 0;
        }
        if (cfg.awayPresets[i].delayMin < 1 || cfg.awayPresets[i].delayMin > 120)
        {
            cfg.awayPresets[i].delayMin = 10;
        }
    }
    if (strcmp(cfg.outageRegion, "kyiv") != 0 && strcmp(cfg.outageRegion, "kyiv-region") != 0)
        cfg.outageRegion[0] = '\0';
    if (cfg.outageQueue[0] < '1' || cfg.outageQueue[0] > '6' ||
        cfg.outageQueue[1] != '.' ||
        (cfg.outageQueue[2] != '1' && cfg.outageQueue[2] != '2') ||
        cfg.outageQueue[3] != '\0')
    {
        strlcpy(cfg.outageQueue, "1.1", sizeof(cfg.outageQueue));
    }
    if (cfg.outageWarnMin > 60)
        cfg.outageWarnMin = 15;

    if (!I18n::isSupported(cfg.lang))
        strlcpy(cfg.lang, I18n::DEFAULT_LANG_CODE, sizeof(cfg.lang));
}

void SettingsManager::begin()
{
    AppSettings loaded;
    applyDefaults(loaded);

    Preferences prefs;
    if (prefs.begin(CFG_NAMESPACE, true))
    {
        if (prefs.isKey("wifi_ssid"))
            strlcpy(loaded.wifiSsid, prefs.getString("wifi_ssid", "").c_str(), sizeof(loaded.wifiSsid));
        if (prefs.isKey("wifi_pass"))
            strlcpy(loaded.wifiPass, prefs.getString("wifi_pass", "").c_str(), sizeof(loaded.wifiPass));
        if (prefs.isKey("adm_pass"))
            strlcpy(loaded.adminPass, prefs.getString("adm_pass", "admin").c_str(), sizeof(loaded.adminPass));
        if (prefs.isKey("ntp_srv"))
            strlcpy(loaded.ntpServer, prefs.getString("ntp_srv", Config::DEFAULT_NTP_SERVER).c_str(), sizeof(loaded.ntpServer));
        if (prefs.isKey("host"))
            strlcpy(loaded.hostname, prefs.getString("host", "").c_str(), sizeof(loaded.hostname));

        loaded.slaveId = prefs.getUChar("mb_id", loaded.slaveId);
        loaded.baudRate = prefs.getUInt("mb_baud", loaded.baudRate);
        loaded.batteryCapacityWh = prefs.getUShort("batt_wh", loaded.batteryCapacityWh);
        loaded.reserveSocPct = prefs.getUChar("res_soc", loaded.reserveSocPct);
        loaded.tariffDay = prefs.getFloat("tar_day", loaded.tariffDay);
        loaded.tariffNight = prefs.getFloat("tar_ngt", loaded.tariffNight);

        loaded.tgEnabled = prefs.getBool("tg_en", loaded.tgEnabled);
        strlcpy(loaded.tgToken, prefs.getString("tg_tok", "").c_str(), sizeof(loaded.tgToken));
        strlcpy(loaded.tgChatIds, prefs.getString("tg_cid", "").c_str(), sizeof(loaded.tgChatIds));
        loaded.tgLowSoc1 = prefs.getUChar("tg_s1", loaded.tgLowSoc1);
        loaded.tgLowSoc2 = prefs.getUChar("tg_s2", loaded.tgLowSoc2);
        loaded.tgQuietStart = prefs.getUChar("tg_qs", loaded.tgQuietStart);
        loaded.tgQuietEnd = prefs.getUChar("tg_qe", loaded.tgQuietEnd);

        loaded.awayEnabled = prefs.getBool("away_en", loaded.awayEnabled);
        loaded.awayAuto = prefs.getBool("away_au", loaded.awayAuto);
        loaded.awayMaxLoadW = prefs.getUShort("away_w", loaded.awayMaxLoadW);
        loaded.awayDelayMin = prefs.getUChar("away_m", loaded.awayDelayMin);
        loaded.awayFastLoadW = prefs.getUShort("away_fw", loaded.awayFastLoadW);
        loaded.awayFastDelayMin = prefs.getUChar("away_fm", loaded.awayFastDelayMin);
        if (prefs.isKey("away_pr") &&
            prefs.getBytesLength("away_pr") == sizeof(loaded.awayPresets))
        {
            prefs.getBytes("away_pr", loaded.awayPresets, sizeof(loaded.awayPresets));
        }
        strlcpy(loaded.outageRegion, prefs.getString("out_reg", "").c_str(), sizeof(loaded.outageRegion));
        strlcpy(loaded.outageQueue, prefs.getString("out_q", "1.1").c_str(), sizeof(loaded.outageQueue));
        loaded.outageWarnMin = prefs.getUChar("out_wm", loaded.outageWarnMin);
        if (prefs.isKey("lang"))
            strlcpy(loaded.lang, prefs.getString("lang", I18n::DEFAULT_LANG_CODE).c_str(), sizeof(loaded.lang));
        prefs.end();
    }

    sanitize(loaded);

    if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(200)) == pdTRUE)
    {
        data_ = loaded;
        xSemaphoreGive(mutex_);
    }
}

AppSettings SettingsManager::get() const
{
    AppSettings copy;
    if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(200)) == pdTRUE)
    {
        copy = data_;
        xSemaphoreGive(mutex_);
    }
    return copy;
}

bool SettingsManager::save(const AppSettings &next)
{
    AppSettings clean = next;
    sanitize(clean);
    const AppSettings prev = get();

    // Only open NVS and write keys that actually changed
    const bool diffWifiSsid = strcmp(clean.wifiSsid, prev.wifiSsid) != 0;
    const bool diffWifiPass = strcmp(clean.wifiPass, prev.wifiPass) != 0;
    const bool diffAdmPass = strcmp(clean.adminPass, prev.adminPass) != 0;
    const bool diffNtp = strcmp(clean.ntpServer, prev.ntpServer) != 0;
    const bool diffHost = strcmp(clean.hostname, prev.hostname) != 0;
    const bool diffSlave = clean.slaveId != prev.slaveId;
    const bool diffBaud = clean.baudRate != prev.baudRate;
    const bool diffBattWh = clean.batteryCapacityWh != prev.batteryCapacityWh;
    const bool diffResSoc = clean.reserveSocPct != prev.reserveSocPct;
    const bool diffTarDay = fabsf(clean.tariffDay - prev.tariffDay) > 0.0001f;
    const bool diffTarNgt = fabsf(clean.tariffNight - prev.tariffNight) > 0.0001f;
    const bool diffTgEn = clean.tgEnabled != prev.tgEnabled;
    const bool diffTgTok = strcmp(clean.tgToken, prev.tgToken) != 0;
    const bool diffTgCid = strcmp(clean.tgChatIds, prev.tgChatIds) != 0;
    const bool diffTgS1 = clean.tgLowSoc1 != prev.tgLowSoc1;
    const bool diffTgS2 = clean.tgLowSoc2 != prev.tgLowSoc2;
    const bool diffTgQs = clean.tgQuietStart != prev.tgQuietStart;
    const bool diffTgQe = clean.tgQuietEnd != prev.tgQuietEnd;
    const bool diffAwayEn = clean.awayEnabled != prev.awayEnabled;
    const bool diffAwayAu = clean.awayAuto != prev.awayAuto;
    const bool diffAwayW = clean.awayMaxLoadW != prev.awayMaxLoadW;
    const bool diffAwayM = clean.awayDelayMin != prev.awayDelayMin;
    const bool diffAwayFw = clean.awayFastLoadW != prev.awayFastLoadW;
    const bool diffAwayFm = clean.awayFastDelayMin != prev.awayFastDelayMin;
    const bool diffAwayPr = memcmp(clean.awayPresets, prev.awayPresets, sizeof(clean.awayPresets)) != 0;
    const bool diffOutReg = strcmp(clean.outageRegion, prev.outageRegion) != 0;
    const bool diffOutQ = strcmp(clean.outageQueue, prev.outageQueue) != 0;
    const bool diffOutWm = clean.outageWarnMin != prev.outageWarnMin;
    const bool diffLang = strcmp(clean.lang, prev.lang) != 0;

    const bool anyChange = diffWifiSsid || diffWifiPass || diffAdmPass || diffHost || diffNtp ||
                           diffSlave || diffBaud || diffBattWh || diffResSoc ||
                           diffTarDay || diffTarNgt || diffTgEn || diffTgTok ||
                           diffTgCid || diffTgS1 || diffTgS2 || diffTgQs || diffTgQe ||
                           diffAwayEn || diffAwayAu || diffAwayW || diffAwayM || diffAwayFw || diffAwayFm || diffAwayPr || diffOutReg || diffOutQ || diffOutWm || diffLang;

    if (!anyChange)
    {
        return true;
    }

    Preferences prefs;
    if (!prefs.begin(CFG_NAMESPACE, false))
    {
        return false;
    }

    if (diffWifiSsid)
        prefs.putString("wifi_ssid", clean.wifiSsid);
    if (diffWifiPass)
        prefs.putString("wifi_pass", clean.wifiPass);
    if (diffAdmPass)
        prefs.putString("adm_pass", clean.adminPass);
    if (diffNtp)
        prefs.putString("ntp_srv", clean.ntpServer);
    if (diffHost)
        prefs.putString("host", clean.hostname);
    if (diffSlave)
        prefs.putUChar("mb_id", clean.slaveId);
    if (diffBaud)
        prefs.putUInt("mb_baud", clean.baudRate);
    if (diffBattWh)
        prefs.putUShort("batt_wh", clean.batteryCapacityWh);
    if (diffResSoc)
        prefs.putUChar("res_soc", clean.reserveSocPct);
    if (diffTarDay)
        prefs.putFloat("tar_day", clean.tariffDay);
    if (diffTarNgt)
        prefs.putFloat("tar_ngt", clean.tariffNight);
    if (diffTgEn)
        prefs.putBool("tg_en", clean.tgEnabled);
    if (diffTgTok)
        prefs.putString("tg_tok", clean.tgToken);
    if (diffTgCid)
        prefs.putString("tg_cid", clean.tgChatIds);
    if (diffTgS1)
        prefs.putUChar("tg_s1", clean.tgLowSoc1);
    if (diffTgS2)
        prefs.putUChar("tg_s2", clean.tgLowSoc2);
    if (diffTgQs)
        prefs.putUChar("tg_qs", clean.tgQuietStart);
    if (diffTgQe)
        prefs.putUChar("tg_qe", clean.tgQuietEnd);
    if (diffAwayEn)
        prefs.putBool("away_en", clean.awayEnabled);
    if (diffAwayAu)
        prefs.putBool("away_au", clean.awayAuto);
    if (diffAwayW)
        prefs.putUShort("away_w", clean.awayMaxLoadW);
    if (diffAwayM)
        prefs.putUChar("away_m", clean.awayDelayMin);
    if (diffAwayFw)
        prefs.putUShort("away_fw", clean.awayFastLoadW);
    if (diffAwayFm)
        prefs.putUChar("away_fm", clean.awayFastDelayMin);
    if (diffAwayPr)
        prefs.putBytes("away_pr", clean.awayPresets, sizeof(clean.awayPresets));

    if (diffOutReg)
        prefs.putString("out_reg", clean.outageRegion);
    if (diffOutQ)
        prefs.putString("out_q", clean.outageQueue);
    if (diffOutWm)
        prefs.putUChar("out_wm", clean.outageWarnMin);

    if (diffLang)
        prefs.putString("lang", clean.lang);
    prefs.end();

    if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(200)) == pdTRUE)
    {
        if (!clean.awayAuto)
        {
            awayOverride_ = AwayOverride::None;
        }
        data_ = clean;
        xSemaphoreGive(mutex_);
    }
    return true;
}

AwayRuntimeState SettingsManager::buildAwayStateLocked() const
{
    AwayRuntimeState st;
    st.autoEnabled = data_.awayAuto;
    st.presenceKnown = presenceKnown_;
    st.presenceHome = presenceHome_;
    st.lastSeenMs = lastPresenceMs_;
    st.overrideMode = awayOverride_;
    st.maxLoadW = data_.awayMaxLoadW;
    st.delayMin = data_.awayDelayMin;
    st.fastLoadW = data_.awayFastLoadW;
    st.fastDelayMin = data_.awayFastDelayMin;

    if (!data_.awayAuto)
    {
        st.effectiveAway = data_.awayEnabled;
    }
    else if (awayOverride_ == AwayOverride::ForceOn)
    {
        st.effectiveAway = true;
    }
    else if (awayOverride_ == AwayOverride::ForceOff)
    {
        st.effectiveAway = false;
    }
    else
    {
        st.effectiveAway = presenceKnown_ ? !presenceHome_ : data_.awayEnabled;
    }
    return st;
}

bool SettingsManager::setAway(bool enabled, uint16_t newMaxLoadW, uint8_t newDelayMin)
{
    const bool validW = (newMaxLoadW >= 50 && newMaxLoadW <= 10000);
    const bool validM = (newDelayMin >= 1 && newDelayMin <= 120);
    bool autoMode = false;
    bool needParamSave = false;

    if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(200)) == pdTRUE)
    {
        autoMode = data_.awayAuto;
        if (autoMode)
        {
            // Keep manual override in RAM so it auto-resets on state change (0 flash writes)
            awayOverride_ = enabled ? AwayOverride::ForceOn : AwayOverride::ForceOff;
            if ((validW && newMaxLoadW != data_.awayMaxLoadW) ||
                (validM && newDelayMin != data_.awayDelayMin))
            {
                needParamSave = true;
            }
        }
        xSemaphoreGive(mutex_);
    }

    if (autoMode)
    {
        if (needParamSave)
        {
            AppSettings next = get();
            if (validW)
                next.awayMaxLoadW = newMaxLoadW;
            if (validM)
                next.awayDelayMin = newDelayMin;
            return save(next);
        }
        return true;
    }

    AppSettings next = get();
    next.awayEnabled = enabled;
    if (validW)
        next.awayMaxLoadW = newMaxLoadW;
    if (validM)
        next.awayDelayMin = newDelayMin;
    return save(next);
}

void SettingsManager::clearAwayOverride()
{
    if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(200)) == pdTRUE)
    {
        awayOverride_ = AwayOverride::None;
        xSemaphoreGive(mutex_);
    }
}

AwayRuntimeState SettingsManager::updatePresence(bool isHome)
{
    AwayRuntimeState st;
    if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(200)) == pdTRUE)
    {
        lastPresenceMs_ = millis();
        if (!presenceKnown_)
        {
            presenceKnown_ = true;
            presenceHome_ = isHome;
        }
        else if (isHome != presenceHome_)
        {
            // Real arrival/departure automatically clears manual override
            presenceHome_ = isHome;
            awayOverride_ = AwayOverride::None;
        }
        st = buildAwayStateLocked();
        xSemaphoreGive(mutex_);
    }
    return st;
}

AwayRuntimeState SettingsManager::getAwayState() const
{
    AwayRuntimeState st;
    if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(200)) == pdTRUE)
    {
        st = buildAwayStateLocked();
        xSemaphoreGive(mutex_);
    }
    return st;
}

void SettingsManager::factoryReset()
{
    Preferences prefs;
    if (prefs.begin(CFG_NAMESPACE, false))
    {
        prefs.clear();
        prefs.end();
    }

    AppSettings defaults;
    applyDefaults(defaults);
    if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(200)) == pdTRUE)
    {
        data_ = defaults;
        presenceKnown_ = false;
        presenceHome_ = true;
        awayOverride_ = AwayOverride::None;
        xSemaphoreGive(mutex_);
    }
}