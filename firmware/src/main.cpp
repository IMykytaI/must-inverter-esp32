#include <Arduino.h>
#include <WiFi.h>
#include <DNSServer.h>
#include <ArduinoOTA.h>
#include <ESPmDNS.h>
#include <esp_task_wdt.h>
#include <esp_idf_version.h>

#include "config.h"
#include "settings_manager.h"
#include "modbus_client.h"
#include "must_inverter.h"
#include "telegram_bot.h"
#include "outage_schedule.h"
#include "web_server.h"

static SettingsManager settings;
static ModbusRtuClient modbusClient(Serial1);
static MustInverter inverter(modbusClient, settings);
static OutageSchedule outageSchedule;
static TelegramBot telegramBot(inverter, settings, outageSchedule);
static MonitorWebServer webServer(Config::WEB_PORT, inverter, settings, telegramBot, outageSchedule);
static DNSServer dnsServer;

static bool apModeActive = false;
static bool apFallbackMode = false;
static uint32_t apIdleSinceMs = 0;
static uint32_t bootBtnPressMs = 0;
static uint32_t wifiLostSinceMs = 0;

static void modbusPollTask(void * /*param*/)
{
    esp_task_wdt_add(nullptr);

    for (;;)
    {
        inverter.pollOnce();
        esp_task_wdt_reset();
        vTaskDelay(pdMS_TO_TICKS(Config::POLL_INTERVAL_MS));
    }
}

static bool initWiFi(const AppSettings &cfg)
{
    apFallbackMode = false;

    if (cfg.wifiSsid[0] != '\0')
    {
        WiFi.setAutoReconnect(true);
        WiFi.mode(WIFI_STA);
        WiFi.setSleep(false);
        WiFi.setTxPower(WIFI_POWER_15dBm);
        WiFi.config(INADDR_NONE, INADDR_NONE, INADDR_NONE, INADDR_NONE);
        WiFi.setHostname(cfg.hostname);
        WiFi.begin(cfg.wifiSsid, cfg.wifiPass);

        Serial.printf("[WiFi] Connecting to %s", cfg.wifiSsid);
        const uint32_t startMs = millis();
        while (WiFi.status() != WL_CONNECTED && (millis() - startMs) < Config::WIFI_CONNECT_TIMEOUT_MS)
        {
            esp_task_wdt_reset();
            delay(250);
            Serial.print('.');
        }
        Serial.println();

        if (WiFi.status() == WL_CONNECTED)
        {
            Serial.printf("[WiFi] Connected! IP: %s\n", WiFi.localIP().toString().c_str());
            return false;
        }

        Serial.println("[WiFi] Timeout -> Starting clean AP Fallback");
        apFallbackMode = true;
        // Зупиняємо фонові сканування STA, щоб не рвати маяк SoftAP
        WiFi.setAutoReconnect(false);
        WiFi.disconnect(true, false);
        delay(100);
    }
    else
    {
        Serial.println("[WiFi] No SSID configured -> Starting AP Setup Mode");
    }

    char apSsid[33];
    SettingsManager::buildDefaultApSsid(apSsid, sizeof(apSsid));
    WiFi.mode(WIFI_AP);
    WiFi.setSleep(false);
    WiFi.setTxPower(WIFI_POWER_19_5dBm);
    WiFi.softAP(apSsid, Config::AP_PASS, 1, 0, 2);
    dnsServer.start(53, "*", WiFi.softAPIP());
    Serial.printf("[WiFi] AP SSID: %s | IP: %s\n",
                  apSsid, WiFi.softAPIP().toString().c_str());
    return true;
}

static void initOTA(const AppSettings &cfg)
{
    ArduinoOTA.setHostname(cfg.hostname);
    ArduinoOTA.setPassword(cfg.adminPass);
    ArduinoOTA.onStart([]()
                       {
        inverter.setPaused(true);
        telegramBot.setPaused(true);
        Serial.println("[OTA] Start"); });
    ArduinoOTA.onEnd([]()
                     { Serial.println("\n[OTA] Done"); });
    ArduinoOTA.onError([](ota_error_t err)
                       {
        inverter.setPaused(false);
        telegramBot.setPaused(false);
        Serial.printf("[OTA] Error %u\n", err); });
    ArduinoOTA.begin();
}

static void initWatchdog()
{
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0)
    esp_task_wdt_config_t wdtCfg = {
        .timeout_ms = Config::WDT_TIMEOUT_SEC * 1000,
        .idle_core_mask = 0,
        .trigger_panic = true};
    esp_task_wdt_reconfigure(&wdtCfg);
#else
    esp_task_wdt_init(Config::WDT_TIMEOUT_SEC, true);
#endif
    esp_task_wdt_add(nullptr);
}

static void checkFactoryResetButton()
{
    if (digitalRead(Config::PIN_BOOT_BTN) == LOW)
    {
        if (bootBtnPressMs == 0)
        {
            bootBtnPressMs = millis();
        }
        else if ((millis() - bootBtnPressMs) >= Config::FACTORY_RESET_HOLD_MS)
        {
            Serial.println("[SYS] BOOT held 5s -> Factory reset!");
            telegramBot.clearUsers();
            settings.factoryReset();
            delay(200);
            ESP.restart();
        }
    }
    else
    {
        bootBtnPressMs = 0;
    }
}

void setup()
{
    setCpuFrequencyMhz(160);
    Serial.begin(115200);
    delay(1000);
    Serial.println("\n=== MUST Inverter Monitor Boot ===");

    pinMode(Config::PIN_BOOT_BTN, INPUT_PULLUP);
    initWatchdog();

    settings.begin();
    const AppSettings cfg = settings.get();

    modbusClient.begin(cfg.baudRate, Config::PIN_RS485_RX, Config::PIN_RS485_TX);
    apModeActive = initWiFi(cfg);
    inverter.begin();
    initOTA(cfg);
    if (!apModeActive && MDNS.begin(cfg.hostname))
    {
        MDNS.addService("http", "tcp", Config::WEB_PORT);
        Serial.printf("[mDNS] Ready: http://%s.local\n", cfg.hostname);
    }
    webServer.begin(apModeActive);
    telegramBot.begin();

    xTaskCreatePinnedToCore(
        modbusPollTask,
        "ModbusTask",
        4096,
        nullptr,
        1,
        nullptr,
        1);
}

void loop()
{
    if (apModeActive)
    {
        dnsServer.processNextRequest();

        // Якщо це fallback після блекауту і ніхто не підключений до AP 5 хв — пробуємо знову STA
        if (apFallbackMode)
        {
            if (WiFi.softAPgetStationNum() == 0)
            {
                const uint32_t nowMs = millis();
                if (apIdleSinceMs == 0)
                {
                    apIdleSinceMs = nowMs;
                }
                else if ((nowMs - apIdleSinceMs) >= 300000UL)
                {
                    Serial.println("[WiFi] AP fallback idle 5m -> rebooting to retry STA");
                    delay(100);
                    ESP.restart();
                }
            }
            else
            {
                apIdleSinceMs = 0;
            }
        }
    }
    else
    {
        if (WiFi.status() != WL_CONNECTED)
        {
            const uint32_t nowMs = millis();
            if (wifiLostSinceMs == 0)
            {
                wifiLostSinceMs = nowMs;
            }
            else if ((nowMs - wifiLostSinceMs) >= 60000UL)
            {
                Serial.println("[WiFi] Disconnected >60s -> forcing reconnect");
                WiFi.reconnect();
                wifiLostSinceMs = nowMs;
            }
        }
        else
        {
            wifiLostSinceMs = 0;
        }
    }
    webServer.handleClient();
    ArduinoOTA.handle();
    checkFactoryResetButton();
    esp_task_wdt_reset();
    delay(2);
}