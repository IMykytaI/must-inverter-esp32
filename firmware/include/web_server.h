#pragma once
#include <WebServer.h>
#include "must_inverter.h"
#include "settings_manager.h"

class MonitorWebServer
{
public:
    MonitorWebServer(uint16_t port, MustInverter &inverter, SettingsManager &settings);

    void begin(bool apMode);
    void handleClient();

private:
    WebServer server_;
    MustInverter &inverter_;
    SettingsManager &settings_;
    bool apMode_ = false;

    bool otaAuthorized_ = false;
    bool otaSuccess_ = false;
    String otaError_;

    bool requireAdmin();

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
    void handleSystemReboot();
    void handleSystemResetStats();
    void handleSystemResetPassword();
    void handleSystemFactoryReset();
    void handleOtaPage();
    void handleOtaUpload();
    void handleOtaComplete();
};