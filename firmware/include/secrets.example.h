#pragma once

// Copy this file to "include/secrets.h" and fill in your actual credentials.
// "include/secrets.h" is gitignored and must never be committed.
namespace Secrets {
    constexpr const char* WIFI_SSID = "YOUR_WIFI_SSID";
    constexpr const char* WIFI_PASS = "YOUR_WIFI_PASSWORD";

    // HTTP Basic Auth password for /update (username: "admin")
    constexpr const char* OTA_PASS  = "CHANGE_ME_STRONG_PASS";

    // Fallback AP password if Wi-Fi connection fails (minimum 8 chars)
    constexpr const char* AP_PASS   = "12345678";
}