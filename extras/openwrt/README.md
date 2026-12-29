# OpenWrt Presence Tracker (Smart Away)

Lightweight shell script for OpenWrt routers that checks Wi-Fi association via `ubus hostapd` and reports home/away presence to ESP32 (`POST /api/presence`).

## Requirements
- OpenWrt router with `curl` installed (`opkg update && opkg install curl`)
- Static (hardware) MAC address enabled on your phone for your home Wi-Fi network
- `📱 Авто-Away по телефону (OpenWrt)` enabled in ESP32 `/settings`

## Setup
1. Copy `must-presence.sh` to `/usr/bin/must-presence.sh` on the router and set `PHONE_MAC`, `ESP_URL`, and `ESP_AUTH`.
2. Make executable and test manually:

```sh
chmod +x /usr/bin/must-presence.sh
/usr/bin/must-presence.sh && cat /tmp/must_presence.state
```

3. Add a 1-minute cron job:

```sh
echo '* * * * * /usr/bin/must-presence.sh' >> /etc/crontabs/root
/etc/init.d/cron enable && /etc/init.d/cron restart
```

## Behavior
- **Arrival (`home: true`):** reported within 1 minute; automatically clears any manual `/away` override.
- **Departure (`home: false`):** reported after `MISS_THRESHOLD` (default 5) consecutive missed minutes to avoid false triggers during brief Wi-Fi drops.
- **Manual VPN override:** turning Away off via Telegram (`/away` button) or Web UI overrides auto mode until the next real presence transition.