#!/bin/sh
# Smart Away presence tracker for OpenWrt -> MUST ESP32 (/api/presence)
# Zero flash wear on router: runtime state is kept in /tmp (tmpfs).

PHONE_MAC="aa:bb:cc:dd:ee:ff"          # lowercase hardware MAC of your phone
ESP_URL="http://192.168.1.100/api/presence"
ESP_AUTH='admin:CHANGE_ME'             # /settings admin password
MISS_THRESHOLD=5                       # consecutive missed minutes before "away"
STATE_FILE="/tmp/must_presence.state"
MISS_FILE="/tmp/must_presence.miss"

is_online=0
for iface in $(ubus list 'hostapd.*' 2>/dev/null); do
    if ubus call "$iface" get_clients 2>/dev/null | grep -qi "$PHONE_MAC"; then
        is_online=1
        break
    fi
done

prev_state=$(cat "$STATE_FILE" 2>/dev/null)
miss_cnt=$(cat "$MISS_FILE" 2>/dev/null)
[ -z "$miss_cnt" ] && miss_cnt=0

if [ "$is_online" -eq 1 ]; then
    echo 0 > "$MISS_FILE"
    new_state="true"
else
    miss_cnt=$((miss_cnt + 1))
    echo "$miss_cnt" > "$MISS_FILE"
    if [ "$miss_cnt" -ge "$MISS_THRESHOLD" ]; then
        new_state="false"
    else
        exit 0
    fi
fi

# Strip leading zero to avoid octal parsing errors on minutes 08/09 in BusyBox ash
min=$(date +%M)
min=${min#0}

# Push immediately on state transition, plus 15-min heartbeat (recovers after ESP32 reboot)
if [ "$new_state" != "$prev_state" ] || [ $((min % 15)) -eq 0 ]; then
    if curl -fsS -m 5 -u "$ESP_AUTH" -X POST \
        -H "Content-Type: application/json" \
        -d "{\"home\":$new_state}" "$ESP_URL" >/dev/null 2>&1; then
        echo "$new_state" > "$STATE_FILE"
    fi
fi