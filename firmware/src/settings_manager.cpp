#include "settings_manager.h"
#include "config.h"
#include <Preferences.h>

namespace
{
    constexpr const char *CFG_NAMESPACE = "must_cfg";
}

SettingsManager::SettingsManager()
{
    mutex_ = xSemaphoreCreateMutex();
    applyDefaults(data_);
}

void SettingsManager::applyDefaults(AppSettings &cfg)
{
    cfg = AppSettings{};
    strlcpy(cfg.wifiSsid, Config::WIFI_SSID, sizeof(cfg.wifiSsid));
    strlcpy(cfg.wifiPass, Config::WIFI_PASS, sizeof(cfg.wifiPass));
    strlcpy(cfg.adminPass, Config::OTA_PASS, sizeof(cfg.adminPass));
    strlcpy(cfg.ntpServer, Config::DEFAULT_NTP_SERVER, sizeof(cfg.ntpServer));
    cfg.slaveId = Config::MUST_SLAVE_ID;
    cfg.baudRate = Config::RS485_BAUD;
}

void SettingsManager::sanitize(AppSettings &cfg)
{
    if (cfg.adminPass[0] == '\0')
    {
        strlcpy(cfg.adminPass, "admin", sizeof(cfg.adminPass));
    }
    if (cfg.ntpServer[0] == '\0')
    {
        strlcpy(cfg.ntpServer, Config::DEFAULT_NTP_SERVER, sizeof(cfg.ntpServer));
    }
    if (cfg.slaveId < 1 || cfg.slaveId > 247)
    {
        cfg.slaveId = Config::MUST_SLAVE_ID;
    }
    if (cfg.baudRate != 9600 && cfg.baudRate != 19200 && cfg.baudRate != 38400)
    {
        cfg.baudRate = Config::RS485_BAUD;
    }
    if (cfg.batteryCapacityWh < 100 || cfg.batteryCapacityWh > 60000)
    {
        cfg.batteryCapacityWh = 5120;
    }
    if (cfg.reserveSocPct > 50)
    {
        cfg.reserveSocPct = 10;
    }
    if (cfg.tariffDay < 0.0f || cfg.tariffDay > 10000.0f)
    {
        cfg.tariffDay = 0.0f;
    }
    if (cfg.tariffNight < 0.0f || cfg.tariffNight > 10000.0f)
    {
        cfg.tariffNight = 0.0f;
    }
    if (cfg.tgLowSoc1 > 95)
        cfg.tgLowSoc1 = 20;
    if (cfg.tgLowSoc2 > 95)
        cfg.tgLowSoc2 = 10;
    if (cfg.tgQuietStart > 23)
        cfg.tgQuietStart = 23;
    if (cfg.tgQuietEnd > 23)
        cfg.tgQuietEnd = 7;

    if (cfg.awayMaxLoadW < 50 || cfg.awayMaxLoadW > 10000)
    {
        cfg.awayMaxLoadW = 450;
    }
    if (cfg.awayDelayMin < 1 || cfg.awayDelayMin > 120)
    {
        cfg.awayDelayMin = 10;
    }
}

void SettingsManager::begin()
{
    AppSettings loaded;
    applyDefaults(loaded);

    Preferences prefs;
    if (prefs.begin(CFG_NAMESPACE, true))
    {
        if (prefs.isKey("wifi_ssid"))
        {
            strlcpy(loaded.wifiSsid, prefs.getString("wifi_ssid", "").c_str(), sizeof(loaded.wifiSsid));
        }
        if (prefs.isKey("wifi_pass"))
        {
            strlcpy(loaded.wifiPass, prefs.getString("wifi_pass", "").c_str(), sizeof(loaded.wifiPass));
        }
        if (prefs.isKey("adm_pass"))
        {
            strlcpy(loaded.adminPass, prefs.getString("adm_pass", "admin").c_str(), sizeof(loaded.adminPass));
        }
        if (prefs.isKey("ntp_srv"))
        {
            strlcpy(loaded.ntpServer, prefs.getString("ntp_srv", Config::DEFAULT_NTP_SERVER).c_str(), sizeof(loaded.ntpServer));
        }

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
        loaded.awayMaxLoadW = prefs.getUShort("away_w", loaded.awayMaxLoadW);
        loaded.awayDelayMin = prefs.getUChar("away_m", loaded.awayDelayMin);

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

    Preferences prefs;
    if (!prefs.begin(CFG_NAMESPACE, false))
    {
        return false;
    }

    prefs.putString("wifi_ssid", clean.wifiSsid);
    prefs.putString("wifi_pass", clean.wifiPass);
    prefs.putString("adm_pass", clean.adminPass);
    prefs.putString("ntp_srv", clean.ntpServer);

    prefs.putUChar("mb_id", clean.slaveId);
    prefs.putUInt("mb_baud", clean.baudRate);
    prefs.putUShort("batt_wh", clean.batteryCapacityWh);
    prefs.putUChar("res_soc", clean.reserveSocPct);
    prefs.putFloat("tar_day", clean.tariffDay);
    prefs.putFloat("tar_ngt", clean.tariffNight);

    prefs.putBool("tg_en", clean.tgEnabled);
    prefs.putString("tg_tok", clean.tgToken);
    prefs.putString("tg_cid", clean.tgChatIds);
    prefs.putUChar("tg_s1", clean.tgLowSoc1);
    prefs.putUChar("tg_s2", clean.tgLowSoc2);
    prefs.putUChar("tg_qs", clean.tgQuietStart);
    prefs.putUChar("tg_qe", clean.tgQuietEnd);

    prefs.putBool("away_en", clean.awayEnabled);
    prefs.putUShort("away_w", clean.awayMaxLoadW);
    prefs.putUChar("away_m", clean.awayDelayMin);

    prefs.end();

    if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(200)) == pdTRUE)
    {
        data_ = clean;
        xSemaphoreGive(mutex_);
    }
    return true;
}

bool SettingsManager::setAway(bool enabled, uint16_t newMaxLoadW)
{
    AppSettings next = get();
    next.awayEnabled = enabled;
    if (newMaxLoadW >= 50 && newMaxLoadW <= 10000)
    {
        next.awayMaxLoadW = newMaxLoadW;
    }
    return save(next);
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
        xSemaphoreGive(mutex_);
    }
}