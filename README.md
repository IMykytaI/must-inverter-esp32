## Disclaimer

This is an independent, unofficial project and is **not** affiliated with, endorsed by, or sponsored by MUST Power / Shenzhen Must Energy Technology Co., Ltd. "MUST" is used solely to describe hardware compatibility.

# MUST Inverter Monitor (ESP32-S3)

Self-hosted telemetry dashboard, energy tracker, and Telegram bot for **MUST** inverters (PV1800 / PV18 series) running on an **ESP32-S3** over **RS485 (Modbus RTU)**.

Everything — web UI, gzipped assets, and multi-language dictionaries — is compiled into a single firmware binary with zero external cloud or database dependencies.

---

## Features

- **Real-Time Telemetry (`/`)** — Battery SOC/SOH (BMS), voltage, charge/discharge power, load (W / VA / %), grid voltage/current, inverter & charger temperatures, and fault/warning registers.
- **Runtime & Charge ETA** — Adaptive battery runtime and charge-to-100% forecast combining time-aware power EMA with empirical SOC burn-rate blending.
- **Energy Analytics (`/stats`)** — 24-hour history chart, 30-day rolling daily log, calendar-month NVS aggregation, dual-tariff (day/night 23:00–07:00) cost tracking, and CSV export (`/api/stats.csv`).
- **Outage Schedule Integration** — Fetches regional blackout schedules (`uapowerguardkit/outage-data-ua`) via streaming JSON filter, renders an expandable 24-hour timeline on the dashboard, estimates whether battery charge will last until power restoration, and sends pre-outage Telegram warnings.
- **Telegram Bot** — Role-based access (`Owner` / `Admin` / `User`) with one-time 15-minute deep-link invites, alerts for power loss/restoration, low SOC, overheat, overload, faults, and RS485 disconnect.
- **Away Mode Watchdog** — Alerts on sustained high load while away, with parallel emergency thresholds, customizable Telegram preset buttons, and optional OpenWrt router presence auto-toggle (`/api/presence`).
- **Build-Time Dictionary i18n** — Full Ukrainian (`uk`) and English (`en`) support across the Web UI, API responses, and Telegram bot (including per-user `/lang` preference). Adding a new language requires only a single JSON file.
- **OTA Updates & Rollback (`/update`)** — One-click pull-OTA directly from GitHub Releases with MD5 verification, instant offline rollback to the previous flash slot, manual `.bin` upload, and `ArduinoOTA`.
- **Diagnostics (`/dev`)** — Live Modbus packet counters, raw RX hex frames, holding register table, Wi-Fi RSSI, uptime, and free heap monitor.

---

## Hardware & Wiring

| Component             | Details                                                           |
| :-------------------- | :---------------------------------------------------------------- |
| **MCU**               | ESP32-S3 Super Mini (4 MB Flash, `esp32-s3-devkitc-1`)            |
| **RS485 Transceiver** | HW-726 (auto-direction TTL-to-RS485) or equivalent                |
| **RS485 TX / RX**     | `GPIO 4` (TX) / `GPIO 5` (RX)                                     |
| **Factory Reset**     | On-board `BOOT` button (`GPIO 0`), hold 5 seconds                 |
| **Modbus Defaults**   | `19200` baud (8N1), Slave ID `0x04` (configurable in `/settings`) |

Connect the RS485 `A` / `B` lines to the inverter's RS485 port (verify your MUST model pinout; typically RJ45 pins 5/6 or USB-B/RS485 adapter depending on series).

---

## Quick Start

### Option 1: Flash Pre-Built Release

1. Download `firmware.bin` from [GitHub Releases](https://github.com/IMykytaI/must-inverter-esp32/releases).
2. Flash it to your ESP32-S3 via `esptool` or PlatformIO.
3. On first boot, connect to the Wi-Fi AP **`MUST-Inverter-AP-XXXX`** (password: `12345678`).
4. Open `[http://192.168.4.1/settings](http://192.168.4.1/settings)` (default credentials: `admin` / `admin`), configure Wi-Fi, change the admin password, and save.

### Option 2: Build from Source (PlatformIO)

```bash
git clone https://github.com/IMykytaI/must-inverter-esp32.git
cd must-inverter-esp32
pio run -d firmware -e esp32-s3
pio run -d firmware -e esp32-s3 -t upload
```

During the build, `firmware/scripts/embed_web.py` automatically:

- injects `FW_VERSION_RAW` from the latest Git tag;
- validates and compiles `firmware/i18n/*.json` into `firmware/include/i18n_generated.h`;
- gzips all web assets and frontend translation bundles into `firmware/include/web_assets.h`.

---

## Telegram Bot Commands

| Command     | Role          | Description                                              |
| :---------- | :------------ | :------------------------------------------------------- |
| `/status`   | All           | Live inverter & battery telemetry with inline controls   |
| `/schedule` | All           | Daily outage schedule (today & tomorrow)                 |
| `/today`    | All           | Today's kWh summary, battery runtime, and estimated cost |
| `/lang`     | All           | Per-chat language selector (`Auto` / `UK` / `EN`)        |
| `/leave`    | User / Admin  | Unsubscribe from notifications                           |
| `/away`     | Admin / Owner | Toggle Away mode or pick a load-limit preset             |
| `/invite`   | Admin / Owner | Generate a one-time invite link (`user` / `admin`)       |
| `/users`    | Admin / Owner | View and remove authorized bot users                     |
| `/help`     | All           | Command summary and active thresholds                    |

---

## Adding a New Language (i18n)

No C++ or HTML changes are required to add a language:

1. Copy `firmware/i18n/en.json` to `firmware/i18n/<iso>.json` (e.g., `pl.json`, `de.json`).
2. Update the `meta` block (`code`, `name`, `flag`) and translate the `fw` and `web` keys.
   - Keep `printf` format specifiers (`%s`, `%u`, `%.1f`, etc.) in `fw` in the exact same order — the build script validates them at compile time and fails on mismatch.
   - Keep `{placeholder}` tokens in `web` intact.
3. Rebuild with `pio run -d firmware -e esp32-s3`. The new language automatically appears in `/settings` and Telegram `/lang`.

---

## REST API Overview

| Endpoint         | Method         | Auth        | Description                                             |
| :--------------- | :------------- | :---------- | :------------------------------------------------------ |
| `/api/telemetry` | `GET`          | —           | Live inverter, BMS, tariff, away, and outage snapshot   |
| `/api/schedule`  | `GET`          | —           | 48-slot daily outage timeline & formatted intervals     |
| `/api/history`   | `GET`          | —           | 24-hour chart points (2-minute step)                    |
| `/api/stats`     | `GET`          | —           | Daily (30d) and monthly aggregated energy records       |
| `/api/stats.csv` | `GET`          | —           | Downloadable CSV energy report                          |
| `/api/raw`       | `GET`          | —           | Raw Modbus holding registers                            |
| `/api/away`      | `GET` / `POST` | POST: Admin | Read or toggle Away mode (`?toggle=1`, `?auto=1`, JSON) |
| `/api/presence`  | `POST`         | Admin       | External presence webhook (`{"home": true/false}`)      |
| `/api/settings`  | `GET` / `POST` | Admin       | Read/write NVS configuration                            |
| `/api/ota/*`     | `GET` / `POST` | Admin       | GitHub pull-OTA status, trigger, and slot rollback      |

---

## License

Released under the [MIT License](LICENSE).
