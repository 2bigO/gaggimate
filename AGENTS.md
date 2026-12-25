# GaggiMate CLI Interaction Guide (`v1.10.1-stilosa.3`)

This repository is pinned to the exact firmware running on the local DeLonghi Stilosa GaggiMate machine (custom branch `keyvan-stilosa`).

## 1. Pinned Machine & Firmware Baseline

| Field | Value |
| --- | --- |
| **Machine** | DeLonghi Stilosa (GaggiMate mod) |
| **Controller Hardware** | `GaggiMate Pro Rev 1.1` |
| **Display Hardware** | `LilyGo T-Display-S3-AMOLED-1.75` (SKU `H741-01`, panel `H0175Y003AM`, flat circular 1.75" 466×466) |
| **Display Firmware** | `v1.10.1-stilosa.3` |
| **Controller Firmware** | `v1.10.1-stilosa.4` |
| **Pinned Git Commit** | `d664052c` (tag `v1.10.1-stilosa.4`; display at `v1.10.1-stilosa.3` / `0d4e9f76`) |
| **mDNS Hostname** | `gaggimate.local` (service `_gaggimate._tcp`, port `80`) |
| **Observed IPv4** | `192.168.0.83` (DHCP; re-resolve via mDNS if unreachable) |
| **Capabilities** | Single boiler (`db=false`), pressure sensor (`cp=true`), pump dimmer (`cd=true`), BLE controller link (`lnk=ble`), LittleFS storage (`sd=false`, ~3.5 MB), no hardware scale (`hs=false`), saved BLE scale (`c4:bf:3d:01:5e:87`), no ToF/LED/tank/steam-level sensors |

### Display Board Reference (`LilyGo T-Display-S3-AMOLED-1.75` / `H741-01`)

- **GaggiMate driver & NVS cache:** `AmoledDisplayDriver` (`PANEL_AMOLED = 2`, `variant = 0`, `LILYGO_T_DISPLAY_S3_DS_HW_CONFIG` in `src/display/drivers/AmoledDisplay/pin_config.h:30-55`). Auto-detection is cached in ESP32 NVS namespace `"panel"` (`driver`, `variant`) and is **not** exposed over HTTP/WebSocket (`req:ota-settings` `hardware` reports the controller PCB, not the display).
- **MCU & memory:** `ESP32-S3R8`, 16 MB Flash, 8 MB Octal PSRAM (universal `display-firmware.bin`, `hl=false`, `supportsDirectMode() == true`, `rotation_175 = 2`, `mirror_touch = false`).
- **Display (QSPI AMOLED, `SH8601`/`CO5300`, 466×466):** `CS=IO10`, `SDIO0=IO11`, `SCLK=IO12`, `SDIO1=IO13`, `SDIO2=IO14`, `SDIO3=IO15`, `LCD_EN=IO16`, `LCD_RST=IO17` (`gram_offset_x=6, y=8`).
- **Touch & RTC (shared I2C):** `SDA=IO07`, `SCL=IO06`, `INT=IO09`, **`TP_RST=-1` (no hardware touch reset pin wired)**; **`CST9217`** touch IC at `0x5A` (1.75"; `FT3168` at `0x38` is 1.43"), **`PCF8563`** RTC at `0x51`, **`SY6970`** charger/PMIC at `0x6A`.
- **MicroSD (internal slot):** `CS=IO38`, `MOSI=IO39`, `MISO=IO40`, `SCLK=IO41`.
- **Battery ADC:** `IO04`.
- **External QWIIC / UART header:** `TX=IO43`, `RX=IO44` (`AmoledDisplayDriver` enables `Serial1` @ 921600 baud on these pins in `v1.10.0`).
- **Diagnostics requirements:**
  - Wi-Fi/HTTP/WS cannot read display boot logs, NVS `"panel"` entries, I2C scan results, or live `TouchDrvCST92xx` errors (`CORE_DEBUG_LEVEL=3` logs go to USB CDC).
  - For display/touch diagnostics or recovery flashing, connect the `H741-01` **USB-C** port to the host (native ESP32-S3 USB CDC, `115200` baud; hold `BOOT`/IO0 + tap `RST` to enter ROM bootloader for flashing; udev rule `/etc/udev/rules.d/70-esp32s3-jtag.rules` grants passwordless `/dev/ttyACM0` access; `esptool` and `pio` can be run via `uvx`).
  - **Wiring caveat (`v1.10.0+`):** Never connect the display's `TP_SCL`/`TP_SDA` (`IO06`/`IO07`) to the controller's `J5` `Scales` `SCL`/`SDA` (`GPIO17`/`GPIO18`). Starting in `v1.10.0` (`HardwareScale`), the controller drives `GPIO17` (`scaleClkPin`) `OUTPUT LOW` ~5.27s after boot and leaves it low when no HX711 is found, locking the display's shared I2C bus (`CST9217` + `PCF8563`). Only power + GND are needed between controller and display over BLE.
  - Always check `GET /api/core-dump` first — `ESP_CORE_DUMP_INFO` embeds `app_elf_sha256` which identifies the exact firmware build that crashed (e.g., `v1.8.1` = `b8eb52584f3d7d82`, `v1.10.0` = `54f55376d2d03697`).

> **Version pin check:** If you OTA-update the machine later, query `req:ota-settings` (or `avahi-browse -r -t _gaggimate._tcp`) and `git checkout <new-tag-or-commit>` before relying on routes or message schemas.

---

## 2. Networking & Safety Rules

1. **Always force IPv4 (`curl -4` or `socket.AF_INET`) when addressing `gaggimate.local`.**
   `/etc/nsswitch.conf` uses dual-stack `mdns_minimal`, and the ESP32 only advertises an IPv4 `A` record. Dual-stack lookups stall ~5 seconds waiting for an IPv6 `AAAA` mDNS timeout; IPv4 resolves immediately.
2. **Never dump raw `/api/settings` unredacted.**
   Outside AP mode, `GET /api/settings` returns `wifiPassword`, `apPassword`, and `haPassword` in plaintext (`WebUIPlugin.cpp:782-794`). Always strip them with `jq 'del(.wifiPassword, .apPassword, .haPassword)'`.
3. **Respect ESP32 resource limits.**
   - Every HTTP response uses `Connection: close` (no keep-alive). Avoid parallel request bursts.
   - `/ws` enables `setCloseClientOnQueueFull(true)` (`WebSocketHandler.cpp:158`): consume frames promptly and close the socket when done.
   - While OTA is running (`updating == true`), `/api/history/*`, `/api/machine-profiles`, `/api/profiles/image`, `req:profiles:*`, and `req:history:*` return `503` / `Update in progress`.
4. **Physical actuation & destructive guardrails.**
   - **Read-only** queries (`GET /api/status`, `/api/settings`, `/api/scales/info`, `/api/scales/list`, `/api/machine-profiles`, `/api/history/*`, `/api/core-dump`, WS `evt:status`, `req:ota-settings`, `req:profiles:list`, `req:profiles:load`, `req:history:notes:get`, `req:mahlkonig:status`) are always safe.
   - **Confirm with the user before** running anything that heats the boiler, runs the pump/valve/grinder, starts autotune/cleaning/hardware tests, flashes OTA firmware, reboots (`restart=1`), or deletes profiles/shot history.

---

## 3. Reusable CLI Helpers (Zero Extra Dependencies)

This host has `curl`, `jq`, `python3`, `avahi-resolve`, and `avahi-browse` (no `websocat`/`wscat`). Source or paste these helpers in your shell session:

```bash
export GM_HOST="${GM_HOST:-gaggimate.local}"
export GM_URL="http://${GM_HOST}"

# Fast IPv4 mDNS lookup (avoids 5s AAAA timeout)
gm_ip() {
  avahi-resolve -4 -n "${GM_HOST}" | awk '{print $2}'
}

# Stdlib-only WebSocket client for ws://gaggimate.local/ws
# Usage:
#   gm_ws send '{"tp":"req:profiles:list","rid":"p1","minimal":true}' --expect res:profiles:list
#   gm_ws send '{"tp":"req:change-mode","mode":0}'                     --fire-and-forget
#   gm_ws watch --count 4 --filter evt:status
gm_ws() {
  python3 - "$GM_HOST" "$@" <<'PY'
import argparse, base64, json, os, socket, struct, sys, time

def send_text(sock, text):
    payload = text.encode("utf-8")
    mask = os.urandom(4)
    hdr = bytearray([0x81])
    n = len(payload)
    if n < 126:
        hdr.append(0x80 | n)
    elif n < 65536:
        hdr.append(0x80 | 126)
        hdr.extend(struct.pack("!H", n))
    else:
        hdr.append(0x80 | 127)
        hdr.extend(struct.pack("!Q", n))
    hdr.extend(mask)
    sock.sendall(bytes(hdr) + bytes(b ^ mask[i % 4] for i, b in enumerate(payload)))

def recv_exact(sock, n, buf):
    while len(buf) < n:
        chunk = sock.recv(4096)
        if not chunk:
            raise EOFError("WebSocket closed")
        buf += chunk
    return buf[:n], buf[n:]

def recv_frame(sock, buf):
    hdr, buf = recv_exact(sock, 2, buf)
    opcode = hdr[0] & 0x0F
    n = hdr[1] & 0x7F
    if n == 126:
        ext, buf = recv_exact(sock, 2, buf)
        n = struct.unpack("!H", ext)[0]
    elif n == 127:
        ext, buf = recv_exact(sock, 8, buf)
        n = struct.unpack("!Q", ext)[0]
    payload, buf = recv_exact(sock, n, buf)
    return opcode, payload, buf

def connect(host, timeout):
    ip = socket.gethostbyname(host)  # IPv4-only A lookup
    sock = socket.create_connection((ip, 80), timeout=timeout)
    sock.settimeout(timeout)
    key = base64.b64encode(os.urandom(16)).decode()
    sock.sendall((
        f"GET /ws HTTP/1.1\r\nHost: {host}\r\n"
        f"Upgrade: websocket\r\nConnection: Upgrade\r\n"
        f"Sec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n"
    ).encode())
    buf = b""
    while b"\r\n\r\n" not in buf:
        buf += sock.recv(4096)
    _, buf = buf.split(b"\r\n\r\n", 1)
    return sock, buf

ap = argparse.ArgumentParser(prog="gm_ws")
ap.add_argument("host")
sub = ap.add_subparsers(dest="cmd", required=True)

p_send = sub.add_parser("send")
p_send.add_argument("payload")
p_send.add_argument("--expect", help="Wait for message with this tp")
p_send.add_argument("--rid", help="Also match this rid")
p_send.add_argument("--fire-and-forget", action="store_true")
p_send.add_argument("--timeout", type=float, default=6.0)

p_watch = sub.add_parser("watch")
p_watch.add_argument("--count", type=int, default=2, help="0 = stream forever")
p_watch.add_argument("--filter", help="Only print messages matching this tp")
p_watch.add_argument("--timeout", type=float, default=15.0)

args = ap.parse_args()
sock, buf = connect(args.host, args.timeout)
try:
    if args.cmd == "send":
        req = json.loads(args.payload)
        send_text(sock, json.dumps(req))
        if args.fire_and_forget or not args.expect:
            time.sleep(0.15)
            sys.exit(0)
        rid = args.rid or req.get("rid")
        deadline = time.time() + args.timeout
        while time.time() < deadline:
            op, data, buf = recv_frame(sock, buf)
            if op == 1:
                msg = json.loads(data.decode("utf-8", "replace"))
                if msg.get("tp") == args.expect and (rid is None or "rid" not in msg or msg.get("rid") == rid):
                    print(json.dumps(msg, indent=2))
                    sys.exit(0)
        sys.stderr.write(f"Timed out waiting for tp={args.expect}\n")
        sys.exit(1)
    elif args.cmd == "watch":
        seen = 0
        deadline = None if args.count == 0 else time.time() + args.timeout
        while True:
            if deadline and time.time() > deadline:
                break
            op, data, buf = recv_frame(sock, buf)
            if op == 1:
                msg = json.loads(data.decode("utf-8", "replace"))
                if args.filter and msg.get("tp") != args.filter:
                    continue
                print(json.dumps(msg))
                sys.stdout.flush()
                seen += 1
                if args.count > 0 and seen >= args.count:
                    break
finally:
    sock.close()
PY
}
```

---

## 4. Discovery, Health, Status & Diagnostics

### mDNS Service Discovery (`src/display/plugins/mDNSPlugin.cpp`)
```bash
# Discover host, IPv4, port, and TXT version record (version=v1.10.1-stilosa.3)
avahi-browse -r -t _gaggimate._tcp

# Resolve IPv4 directly
avahi-resolve -4 -n gaggimate.local
```

### Lightweight HTTP Status (`WebUIPlugin.cpp:175-183`)
```bash
curl -4 -sS "${GM_URL}/api/status" | jq .
# Example: {"mode":0,"tt":0,"ct":22.45824}
```

### Live WebSocket State & Telemetry (`WebSocketHandler.cpp:413-570`)
On connect, `/ws` immediately replays the cached **slow-state** `evt:status` frame (re-sent on change or every `10s`), followed by **fast-telemetry** `evt:status` frames every `500ms`.

```bash
# Capture initial slow-state frame + one live telemetry frame
gm_ws watch --count 2 --filter evt:status | jq .

# Stream live telemetry continuously (Ctrl+C to stop)
gm_ws watch --count 0 --filter evt:status | jq -c 'select(.ct != null) | {ct, tt, pr, pt, fl, pw, hp, cw, process}'
```

Key `evt:status` fields:
- **Slow state:**
  - `m`: mode (`0=Standby`, `1=Brew`, `2=Steam`, `3=Water`, `4=Grind` — `constants.h:42-46`)
  - `p` / `puid`: active profile label / ID
  - `sys`: `{s, m, c}` where `s` ∈ `starting | waiting | ready | updating | autotuning | mismatch | error` (`Controller.cpp:768-771`), `c` = error code (`0` = OK)
  - `cp`/`cd`/`db`/`hs`/`sd`/`hl`/`led`/`tofc`/`awl`/`gp`: hardware capabilities
  - `tw`/`btd`/`bt`/`bta`: profile target weight (g), duration (s), volumetric active, volumetric available
  - `gtv`/`gtd`/`gt`/`gact`: grind target weight (g), duration (ms), volumetric flag, grind active
  - `bc`/`sbat`/`scaleSource`: BLE scale connected, battery %, active scale source
  - `warn`: array of `{k, l, a}` where `k` ∈ `water | flush | switch | scaleConnected | scaleBattery | temperature | backflush | descaling`, `l` = severity (`0=ignore, 1=warn, 2=error`), `a` = active bool
- **Fast telemetry (every 500 ms):**
  - `ct`/`tt`: brew boiler current / target temp (°C)
  - `cst`/`tst`: steam boiler current / target temp (°C, dual-boiler only)
  - `pr`/`pt`: current / target pressure (bar)
  - `fl`/`pf`/`tf`: pump flow / puck flow / target flow (ml/s)
  - `pw`/`hp`: pump power / heater power
  - `bw`/`cw`/`wp`/`pkr`: Bluetooth scale weight (g), active weight (g), cumulative water pumped (ml), puck resistance
  - `lnk`/`rssi`/`lat`/`rtx`: controller link (`uart|ble|none`), BLE RSSI (dBm), latency (ms, `-1` if unmeasured), comms retransmits
  - `process`: `null` or `{a, s, l, e, u, tt, pt, pp}` (`a`=active, `s`=`brew|infusion|grind`, `l`=phase label, `e`=elapsed ms, `u`=utility, `tt`=`time|volumetric`, `pt`=phase target, `pp`=phase progress)

### Firmware Versions, Heap, Storage & Task Health (`WebUIPlugin.cpp:974-1027`)
```bash
gm_ws send '{"tp":"req:ota-settings","rid":"sys1"}' --expect res:ota-settings
# Note: res:ota-settings is broadcast without echoing rid, so omit --rid.
```
Returns `displayVersion`, `controllerVersion`, `hardware`, `channel`, `latestVersion`, `displayUpdateAvailable`, `controllerUpdateAvailable`, `updating`, `spiffsTotal`/`Used`/`Free`/`UsedPct`, `heapFree`/`Largest`/`Total`, `controllerTaskHealth`, `uiTaskHealth` (and `sdTotal`/`Used`/`Free`/`UsedPct` if SD card present).

### Core Dump Download (`WebUIPlugin.cpp:1136-1180`)
```bash
# Returns 404 "No core dump available" when healthy, or streams ELF/binary coredump
curl -4 -sS -f -o coredump.bin "${GM_URL}/api/core-dump"
```

---

## 5. Machine Mode, Setpoints & Process Control (Actuation)

> **Safety:** All commands in this section physically change boiler temperature, pump/valve state, or grinder relays. Confirm `sys.s == "ready"` first.

### Mode Switching (`WebSocketHandler.cpp:269-276`)
Modes (`src/display/core/constants.h:42-46`): `0` = Standby, `1` = Brew, `2` = Steam, `3` = Water, `4` = Grind.
Switching mode deactivates/clears any active process and only succeeds when `sys.s == "ready"`.
```bash
# Wake to Brew mode (starts heating boiler to selected profile temperature!)
gm_ws send '{"tp":"req:change-mode","mode":1}' --fire-and-forget

# Return to Standby (turns off heating / pump)
gm_ws send '{"tp":"req:change-mode","mode":0}' --fire-and-forget
```

### Start / Stop / Clear Active Process (`WebSocketHandler.cpp:239-248`)
Applies to Brew, Steam, or Water depending on current mode:
```bash
# Start active mode's process (respects error-level warnings; may emit evt:brew:confirm)
gm_ws send '{"tp":"req:process:activate","ignoreWarnings":false}' --fire-and-forget

# Force-start ignoring error-level warnings (e.g. after confirming evt:brew:confirm)
gm_ws send '{"tp":"req:process:activate","ignoreWarnings":true}' --fire-and-forget

# Cancel a pending brew-warning confirmation dialog
gm_ws send '{"tp":"req:brew:confirm:cancel"}' --fire-and-forget

# Stop and clear the active process immediately
gm_ws send '{"tp":"req:process:deactivate"}' --fire-and-forget

# Clear finished-process state without toggling an active run
gm_ws send '{"tp":"req:process:clear"}' --fire-and-forget
```

### Temperature & Target Adjustments (`WebSocketHandler.cpp:252-281`)
```bash
# Nudge current mode's target temperature ±1 °C
gm_ws send '{"tp":"req:raise-temp"}' --fire-and-forget
gm_ws send '{"tp":"req:lower-temp"}' --fire-and-forget

# Switch brew or grind target mode: 0 = time, 1 = volumetric (weight)
gm_ws send '{"tp":"req:change-brew-target","target":1}' --fire-and-forget
gm_ws send '{"tp":"req:change-grind-target","target":0}' --fire-and-forget

# Nudge brew target (duration or weight) / grind target
gm_ws send '{"tp":"req:raise-brew-target"}' --fire-and-forget
gm_ws send '{"tp":"req:lower-brew-target"}' --fire-and-forget
gm_ws send '{"tp":"req:raise-grind-target"}' --fire-and-forget
gm_ws send '{"tp":"req:lower-grind-target"}' --fire-and-forget
```

### Grouphead Flush (`WebSocketHandler.cpp:296-305, 596-615`)
```bash
# Start flush (runs for configured flushDuration seconds, or until req:flush:stop if flushDuration == 0)
gm_ws send '{"tp":"req:flush:start","rid":"fl1"}' --expect res:flush:start

# Stop a hold-to-flush (no-op for fixed-duration flush)
gm_ws send '{"tp":"req:flush:stop","rid":"fl2"}' --expect res:flush:stop
```

### Grinder & Dual-Boiler Steam Heater (`WebSocketHandler.cpp:248-251, 298-299`)
```bash
# Start / stop grinder (when alt relay or SmartGrind is configured)
gm_ws send '{"tp":"req:grind:activate"}' --fire-and-forget
gm_ws send '{"tp":"req:grind:deactivate"}' --fire-and-forget

# Toggle steam boiler heater (only when sca=true / dual boiler)
gm_ws send '{"tp":"req:steam:toggle"}' --fire-and-forget
```

---

## 6. Brew Profiles (`WebSocketHandler.cpp:326-410`)

Schema reference: `schema/profile.json` and `src/display/models/profile.h`.

```bash
# List all profiles (minimal: id, label, utility)
gm_ws send '{"tp":"req:profiles:list","rid":"pl1","minimal":true}' --expect res:profiles:list

# List all profiles with full phases/targets
gm_ws send '{"tp":"req:profiles:list","rid":"pl2","minimal":false}' --expect res:profiles:list

# Load a single profile by ID
gm_ws send '{"tp":"req:profiles:load","rid":"p1","id":"9bar"}' --expect res:profiles:load

# Select active profile (updates standby/brew target temp & profile)
gm_ws send '{"tp":"req:profiles:select","rid":"ps1","id":"9bar"}' --expect res:profiles:select

# Favorite / unfavorite (adds/removes from display quick-select)
gm_ws send '{"tp":"req:profiles:favorite","rid":"pf1","id":"9bar"}' --expect res:profiles:favorite
gm_ws send '{"tp":"req:profiles:unfavorite","rid":"pf2","id":"9bar"}' --expect res:profiles:unfavorite

# Reorder profiles
gm_ws send '{"tp":"req:profiles:reorder","rid":"pr1","order":["9bar","adapt","lever","auto"]}' --expect res:profiles:reorder

# Delete a profile by ID (destructive)
gm_ws send '{"tp":"req:profiles:delete","rid":"pd1","id":"<profile_id>"}' --expect res:profiles:delete
```

### Create or Update a Profile (`req:profiles:save`)
Omit `profile.id` (or pass empty string) to create a new profile; include an existing `profile.id` to overwrite it. Required fields validated by `parseProfile()` (`src/display/models/profile.h:303-433`): `label`, `type` (`"standard"` or `"pro"`), and non-empty `phases[]`.

```bash
# Export a profile to edit locally
gm_ws send '{"tp":"req:profiles:load","rid":"exp1","id":"9bar"}' --expect res:profiles:load \
  | jq '.profile' > /tmp/profile.json

# Save edited profile JSON back to the machine
jq -c '{tp:"req:profiles:save", rid:"sav1", profile:.}' /tmp/profile.json \
  | xargs -0 -I{} bash -c 'gm_ws send "$1" --expect res:profiles:save' _ {}
```

Minimal valid `pro` profile payload example:
```json
{
  "tp": "req:profiles:save",
  "rid": "sav1",
  "profile": {
    "label": "Stilosa 9-Bar Custom",
    "type": "pro",
    "description": "4s bloom then 9 bar to 36g",
    "temperature": 93,
    "dose": 18,
    "phases": [
      {
        "name": "Preinfusion",
        "phase": "preinfusion",
        "valve": 1,
        "duration": 4,
        "temperature": 0,
        "pump": { "target": "flow", "pressure": 3, "flow": 2 },
        "transition": { "type": "instant", "target": "time", "duration": 0, "adaptive": false }
      },
      {
        "name": "Extraction",
        "phase": "brew",
        "valve": 1,
        "duration": 35,
        "temperature": 0,
        "pump": { "target": "pressure", "pressure": 9, "flow": 6 },
        "transition": { "type": "linear", "target": "time", "duration": 3, "adaptive": false },
        "targets": [{ "type": "volumetric", "operator": "gte", "value": 36 }]
      }
    ]
  }
}
```
Supported target `type`: `volumetric` | `ratio` | `pressure` | `flow` | `pumped`; `operator`: `gte` | `lte`.
Supported transition `type`: `instant` | `linear` | `ease-in` | `ease-out` | `ease-in-out`; `target`: `time` | `volumetric` | `pumped`.

### Profile Images (`WebUIPlugin.cpp:1041-1134`, `ProfileImage.h`)
Requires SD card (`sd == true`; returns `404 No SD card` on LittleFS-only builds like this Stilosa):
```bash
# Download / delete / upload 300x300 LVGL RGB565 image (4-byte header + 180,000 bytes = 180,004 B)
curl -4 -sS "${GM_URL}/api/profiles/image?id=<profile_id>" -o profile.bin
curl -4 -sS -X DELETE "${GM_URL}/api/profiles/image?id=<profile_id>"
curl -4 -sS -X POST --data-binary @profile.bin "${GM_URL}/api/profiles/image?id=<profile_id>"
```

---

## 7. Settings & Machine Profiles (`WebUIPlugin.cpp:336-895`)

### Read Settings (Always Redact Secrets)
```bash
curl -4 -sS "${GM_URL}/api/settings" | jq 'del(.wifiPassword, .apPassword, .haPassword)'
```

### Update Settings (`POST /api/settings`)
Partial updates are supported (`application/x-www-form-urlencoded`): omitted fields keep their existing values (`WebUIPlugin.cpp:389-743`).

```bash
# Example: change steam temp and standby timeout (seconds) without rebooting
curl -4 -sS -X POST "${GM_URL}/api/settings" \
  --data-urlencode "targetSteamTemp=140" \
  --data-urlencode "standbyTimeout=900" \
  | jq 'del(.wifiPassword, .apPassword, .haPassword) | {targetSteamTemp, standbyTimeout}'

# Example: update PID ("Kp,Ki,Kd[,Kff]")
curl -4 -sS -X POST "${GM_URL}/api/settings" \
  --data-urlencode "pid=58.397,1.027,249.055,0.0" \
  | jq '{pid}'

# Example: set auto-wakeup schedule (format: "HH:MM|MTWTFSS;..." where 1=enabled)
curl -4 -sS -X POST "${GM_URL}/api/settings" \
  --data-urlencode "autowakeupEnabled=true" \
  --data-urlencode "autowakeupSchedules=07:00|1111100;08:30|0000011" \
  | jq '{autowakeupEnabled, autowakeupSchedules}'

# Append restart=1 ONLY when a reboot is explicitly needed (e.g. Wi-Fi/mDNS/HomeKit/HA changes)
# curl -4 -sS -X POST "${GM_URL}/api/settings" --data-urlencode "restart=1"
```

Important field notes (`WebUIPlugin.cpp:436-725`):
- **Time fields in seconds** (converted to ms server-side): `standbyTimeout`, `standbyBrightnessTimeout`, `startupFillTime`, `steamFillTime`, `flushDuration`.
- **Booleans:** accepted as `true`/`false`/`1`/`0`/`on`/`off` (except `tankLevelEnabled`, `steamLevelEnabled`, `albaRefillInterlock`, which check `== "1"`).
- **Warning severities** (`warnWaterLevel`, `warnFlush`, `warnSteamSwitch`, `warnScaleConnected`, `warnScaleBattery`, `warnTemperature`, `warnBackflush`, `warnDescaling`): `0=ignore`, `1=warn`, `2=error` (blocks brew until confirmed).
- **Key settings groups:**
  - Startup & Temps: `startupMode` (`standby|brew`), `startupProfile`, `targetSteamTemp`, `targetWaterTemp`, `temperatureOffset`, `pressureOffset`, `pressureScaling`
  - PID & Pump: `pid`, `steamPid`, `pumpModelCoeffs`, `pumpSlipCoeffs`, `commutationGain`, `convergenceGain`, `integralGain`, `maxPumpPower`, `steamPumpPercentage`, `steamPumpCutoff`, `heaterCoordinationEnabled`, `heaterHandoverMs`
  - Display & Time: `timezone`, `clock24hFormat`, `mainBrightness`, `standbyBrightness`, `standbyBrightnessTimeout`, `themeMode`, `statusDisplayMode` (`0=progress`, `1=chart`)
  - Volumetrics & Delays: `delayAdjust`, `brewDelay`, `grindDelay`, `preferredScaleSource`, `scaleFactor1`, `scaleFactor2`
  - Maintenance: `backflushIntervalDays`, `backflushIntervalShots`, `descalingIntervalWeeks`, `descalingIntervalShots`
  - Integrations: `homekit`, `homeAssistant`, `haIP`, `haPort`, `haUser`, `haPassword`, `haTopic`, `smartGrindActive`, `smartGrindIp`, `smartGrindMode`, `mahlkonigActive`, `mahlkonigRecipeProfiles`, `smartDoseActive`, `smartDoseAutomagic`, `smartDoseMode` (`cup|portafilter|automatic`), `dosingCupEnabled`, `portafilterEnabled`
  - Network: `wifiSsid`, `wifiPassword` (pass `---unchanged---` or omit to keep), `apPassword` (min 8 chars), `mdnsName`

### Machine Profiles (`/api/machine-profiles`, `WebUIPlugin.cpp:336-382`)
```bash
# List all built-in + custom machine profiles
curl -4 -sS "${GM_URL}/api/machine-profiles" | jq .

# Fetch a single machine profile by id
curl -4 -sS "${GM_URL}/api/machine-profiles?id=<id>" | jq .

# Save / replace a custom machine profile (max 3500 bytes JSON)
curl -4 -sS -X POST "${GM_URL}/api/machine-profiles" \
  --data-urlencode "profile=$(cat custom_machine.json)" \
  --data-urlencode "replace=1" | jq .

# Delete a non-active custom machine profile
curl -4 -sS -X DELETE "${GM_URL}/api/machine-profiles?id=<id>" | jq .
```

---

## 8. Shot History & Tasting Notes (`ShotHistoryPlugin.cpp`, `shot_log_format.h`)

### List Recent or All Shots (Binary `SIDX` Index)
- `GET /api/history/recent.bin?limit=N` (`1..50`, default `8`) — newest non-deleted shots first (`WebUIPlugin.cpp:208-238`)
- `GET /api/history/index.bin` — full shot index (`WebUIPlugin.cpp:200-207`)

```bash
# Decode recent shots (change URL to /api/history/index.bin for full history)
curl -4 -sS "${GM_URL}/api/history/recent.bin?limit=20" | python3 -c '
import sys, struct, json, datetime
data = sys.stdin.buffer.read()
magic, ver, esize, count, next_id = struct.unpack_from("<4sHHII", data, 0)
assert magic == b"SIDX", f"Unexpected magic: {magic!r}"
shots = []
for i in range(count):
    off = 32 + i * esize
    sid, ts, dur, vol, rating, flags, pid, pname, avg_t, max_p, avg_f = struct.unpack_from("<IIIHBB32s48sHHH", data, off)
    if flags & 0x02:  # SHOT_FLAG_DELETED
        continue
    shots.append({
        "id": sid,
        "file": f"/api/history/{sid:06d}.slog",
        "timestamp": datetime.datetime.fromtimestamp(ts, datetime.timezone.utc).isoformat() if ts else None,
        "duration_s": round(dur / 1000, 2),
        "weight_g": round(vol / 10, 1),
        "rating": rating,
        "completed": bool(flags & 0x01),
        "hasNotes": bool(flags & 0x04),
        "profileId": pid.split(b"\0", 1)[0].decode("utf-8", "replace"),
        "profileName": pname.split(b"\0", 1)[0].decode("utf-8", "replace"),
        "avgTemp_c": round(avg_t / 10, 1),
        "maxPressure_bar": round(max_p / 10, 1),
        "avgFlow_mls": round(avg_f / 100, 2),
    })
print(json.dumps({"version": ver, "nextId": next_id, "shots": shots}, indent=2))
'
```

### Download & Decode a Shot Trace (`/api/history/<6-digit-id>.slog`, `shot_log_format.h`)
v8 `.slog` files have a 512-byte `ShotLogHeader` (`SHOT`) followed by 30-byte `ShotLogSample` records (~250 ms cadence):

```bash
# Decode shot ID 1 into JSON (header + phase transitions + samples)
SHOT_ID=1
curl -4 -sS "$(printf '%s/api/history/%06d.slog' "$GM_URL" "$SHOT_ID")" | python3 -c '
import sys, struct, json, datetime
REASONS = {0:"none",1:"volumetric",2:"pressure",3:"flow",4:"pumped",5:"duration",6:"safety",7:"aborted",8:"hold_released",9:"ratio"}
data = sys.stdin.buffer.read()
magic, ver, r0, hsize, interval, r1, fmask, scount, dur_ms, epoch, pid, pname, fweight = struct.unpack_from("<4sBBHHHIIII32s48sH", data, 0)
assert magic == b"SHOT", f"Unexpected magic: {magic!r}"
transitions = []
if ver >= 5 and hsize >= 512:
    tcount, final_reason, brew_delay = struct.unpack_from("<BBH", data, 110 + 12 * 29)
    for i in range(min(tcount, 12)):
        sidx, pnum, treason, name = struct.unpack_from("<HBB25s", data, 110 + i * 29)
        transitions.append({"sampleIndex": sidx, "phase": pnum, "reason": REASONS.get(treason, treason), "name": name.split(b"\0", 1)[0].decode("utf-8", "replace")})
else:
    final_reason, brew_delay = 0, 0
has_u32_t = ver >= 6 and not (ver == 6 and r0 == 26 and fmask == 0x1FFF)
ssize = 30 if ver >= 7 else (28 if has_u32_t else 26)
fmt = "<IHHHHhhhhHHHHH" if ssize == 30 else ("<IHHHHhhhhHHHH" if ssize == 28 else "<HHHHHhhhhHHHH")
samples = []
for i in range(scount):
    off = hsize + i * ssize
    if off + ssize > len(data):
        break
    vals = struct.unpack_from(fmt, data, off)
    t_ms = vals[0] if has_u32_t else vals[0] * interval
    s = {
        "t_ms": t_ms, "tt_c": vals[1]/10, "ct_c": vals[2]/10, "tp_bar": vals[3]/10, "cp_bar": vals[4]/10,
        "fl_mls": vals[5]/100, "tf_mls": vals[6]/100, "pf_mls": vals[7]/100, "vf_gs": vals[8]/100,
        "v_g": vals[9]/10, "ev_g": vals[10]/10, "pr": vals[11]/100, "si": vals[12],
    }
    if ssize == 30:
        s["wp_ml"] = vals[13]/10
    samples.append(s)
print(json.dumps({
    "version": ver, "sampleCount": len(samples), "duration_s": round(dur_ms/1000, 2),
    "timestamp": datetime.datetime.fromtimestamp(epoch, datetime.timezone.utc).isoformat() if epoch else None,
    "profileId": pid.split(b"\0", 1)[0].decode("utf-8", "replace"),
    "profileName": pname.split(b"\0", 1)[0].decode("utf-8", "replace"),
    "finalWeight_g": fweight / 10, "finalExitReason": REASONS.get(final_reason, final_reason),
    "brewDelayMs": brew_delay, "phaseTransitions": transitions, "samples": samples
}, indent=2))
'
```

### Tasting Notes & History Maintenance (`ShotHistoryPlugin.cpp:595-657`, `schema/shot_notes.json`)
```bash
# Read notes for a shot (also directly downloadable at /api/history/<000001>.json)
gm_ws send '{"tp":"req:history:notes:get","rid":"n1","id":"1"}' --expect res:history:notes:get

# Save notes (rating 0..5, balanceTaste: "bitter"|"balanced"|"sour", numeric fields are strings; doseOut updates index volume)
gm_ws send '{
  "tp":"req:history:notes:save","rid":"n2","id":"1",
  "notes":{"id":"1","rating":4,"beanType":"Ethiopia Guji","doseIn":"18","doseOut":"36.5","ratio":"2.03","grindSetting":"14","balanceTaste":"balanced","notes":"Sweet bergamot"}
}' --expect res:history:notes:save

# Rebuild shot index asynchronously (progress arrives on evt:history-rebuild-progress)
gm_ws send '{"tp":"req:history:rebuild","rid":"hr1"}' --expect res:history:rebuild

# Delete a single shot + notes (destructive)
gm_ws send '{"tp":"req:history:delete","rid":"hd1","id":"1"}' --expect res:history:delete

# Delete ALL shot history asynchronously (DESTRUCTIVE — emits evt:history-delete-all)
# gm_ws send '{"tp":"req:history:delete-all","rid":"hda1"}' --expect res:history:delete-all
```

---

## 9. BLE Scales & Smart Dose

### BLE Scales (`WebUIPlugin.cpp:897-972`, `WebSocketHandler.cpp:71-98, 300-302`)
```bash
# Current BLE scale status & saved MAC
curl -4 -sS "${GM_URL}/api/scales/info" | jq .

# Trigger BLE scan (async; emits evt:scale:scan:complete over /ws when finished)
curl -4 -sS -X POST "${GM_URL}/api/scales/scan" | jq .

# List discovered scales after scan completes
curl -4 -sS "${GM_URL}/api/scales/list" | jq .

# Connect to a discovered scale by MAC/UUID (emits evt:scale:connect:success or evt:scale:connect:error)
curl -4 -sS -X POST "${GM_URL}/api/scales/connect" --data-urlencode "uuid=c4:bf:3d:01:5e:87" | jq .

# Tare active scale (BLE and/or hardware)
gm_ws send '{"tp":"req:scale:tare"}' --fire-and-forget

# Forget saved BLE scale
# curl -4 -sS -X POST "${GM_URL}/api/scales/forget" | jq .
```

### Smart Dose (`SmartDosePlugin.cpp:43-62`)
Only registered at boot when `smartDoseActive=true` (`Controller.cpp:120-122`; requires `restart=1` after toggling), and only actionable in Brew mode while idle:
```bash
# Capture current stable scale reading as active profile dose
gm_ws send '{"tp":"req:smart-dose:set","rid":"sd1"}' --expect res:smart-dose:set

# Adjust dose up (+1) or down (-1)
gm_ws send '{"tp":"req:smart-dose:adjust","rid":"sd2","direction":1}' --expect res:smart-dose:adjust

# Calibrate accessory tare weight ("cup" or "portafilter"; requires smartDoseAutomagic=false)
gm_ws send '{"tp":"req:smart-dose:calibrate","rid":"sd3","accessory":"cup"}' --expect res:smart-dose:calibrate
```

---

## 10. PID Autotune, Cleaning & Hardware Tests (Actuation)

### PID Autotune (`WebSocketHandler.cpp:315-324, 581-594`)
Runs boiler heating/cooling cycles and broadcasts `evt:autotune-result` (`{pid}`) or `evt:autotune-failed`:
```bash
# time (seconds), samples (int), wattage (heater W for Kff; 0 = skip Kff derivation)
# gm_ws send '{"tp":"req:autotune-start","time":60,"samples":10,"wattage":1100}' --fire-and-forget
# gm_ws watch --count 1 --filter evt:autotune-result
```

### Cleaning Cycles (`CleaningSchedulePlugin.cpp:36-60`)
```bash
# Mark backflush / descaling completed (resets timers & shot counters — safe, no pump actuation)
gm_ws send '{"tp":"req:cleaning:backflush:complete","rid":"cb1"}' --expect res:cleaning:backflush:complete
gm_ws send '{"tp":"req:cleaning:descaling:complete","rid":"cd1"}' --expect res:cleaning:descaling:complete

# Start backflush or descaling profile immediately (ACTUATES PUMP/VALVE — insert blind basket / solution first!)
# gm_ws send '{"tp":"req:cleaning:backflush:start","rid":"cb2"}' --expect res:cleaning:backflush:start
# gm_ws send '{"tp":"req:cleaning:descaling:start","rid":"cd2"}' --expect res:cleaning:descaling:start
```

### Setup Wizard Hardware Tests & AP Wi-Fi Scan (`SetupWizardPlugin.cpp:100-150`)
```bash
# Heater test (fires heater 10s, settles 30s) or pressure test (requires ack=true; pumps against closed valve)
# Progress arrives on evt:setup:test
# gm_ws send '{"tp":"req:setup:test:start","rid":"t1","test":"heater"}' --expect res:setup:test:start
# gm_ws send '{"tp":"req:setup:test:start","rid":"t2","test":"pressure","ack":true}' --expect res:setup:test:start
# gm_ws send '{"tp":"req:setup:test:abort","rid":"t3"}' --expect res:setup:test:abort

# Wi-Fi scan (only available in APSTA fallback mode; emits evt:wifi:scan)
# gm_ws send '{"tp":"req:wifi:scan","rid":"ws1"}' --expect res:wifi:scan
```

---

## 11. OTA Firmware Updates (`WebUIPlugin.cpp:297-315, 974-1037`, `GitHubOTA.h`)

```bash
# Query current versions & update status (read-only)
gm_ws send '{"tp":"req:ota-settings","rid":"o1"}' --expect res:ota-settings

# Change channel ("latest" or "nightly") and trigger an update check
# gm_ws send '{"tp":"req:ota-settings","update":true,"channel":"latest"}' --expect res:ota-settings

# Start OTA flash (DESTRUCTIVE/REBOOTS): cp = "" (both) | "display" | "controller"
# Watch evt:ota-progress: phase 0=IDLE, 1=DISPLAY_FW, 2=DISPLAY_FS, 3=CONTROLLER_FW, 4=FINISHED, 5=FAILED, 6=UNCONFIRMED
# gm_ws send '{"tp":"req:ota-start","cp":""}' --fire-and-forget
# gm_ws watch --count 0 --filter evt:ota-progress
```

---

## 12. Integrations (Mahlkönig & MQTT / Home Assistant)

### Mahlkönig Grind-by-Sync (`src/display/plugins/mahlkonig/MahlkonigPlugin.cpp`)
Only registered at boot when `mahlkonigActive=true` (`Controller.cpp:108-110`; toggling requires `restart=1`). When disabled, `req:mahlkonig:status` produces no response and `/api/v2/*` falls through to the SPA HTML handler:
```bash
# Query grinder sync state via WebSocket
gm_ws send '{"tp":"req:mahlkonig:status","rid":"mk1"}' --expect res:mahlkonig:status

# HTTP Grind-by-Sync endpoints exposed by the machine (emulating Xenia API)
curl -4 -sS "${GM_URL}/api/v2/machine" | jq .
curl -4 -sS "${GM_URL}/api/v2/mako" | jq .
# POST /api/v2/brewratio and POST /api/v2/scripts/execute are used by the grinder itself.
```

### MQTT / Home Assistant (`src/display/plugins/MQTTPlugin.cpp`)
When `homeAssistant=true` in `/api/settings`, the machine publishes discovery to `<haTopic>/device/<MAC_UNDERSCORE>/config` and live JSON topics under `gaggimate/<MAC_UNDERSCORE>/`:
- `boilers/0/temperature` — `{"temperature": <float>}`
- `boilers/0/targetTemperature` — `{"temperature": <float>}`
- `controller/mode` — `{"mode": <0-4>, "mode_str": "Standby|Brew|Steam|Water|Grind"}`
- `controller/brew/state` — `{"state": "brewing|not brewing", "timestamp": <epoch>}`

---

## 13. Complete WebSocket Message Index (`v1.10.1-stilosa.3`)

| Direction | `tp` | Source |
| --- | --- | --- |
| **Telemetry / Events (Server → Client)** | `evt:status`, `evt:hardware-scale`, `evt:brew:confirm`, `evt:brew:confirm:cancel`, `evt:autotune-result`, `evt:autotune-failed`, `evt:ota-progress`, `evt:shot-finished-stats`, `evt:history-shot-saved`, `evt:history-rebuild-progress`, `evt:history-delete-all`, `evt:scale:scan:complete`, `evt:scale:connect:success`, `evt:scale:connect:error`, `evt:scale:disconnect`, `evt:setup:test`, `evt:wifi:scan` | `WebSocketHandler.cpp`, `WebUIPlugin.cpp`, `SetupWizardPlugin.cpp` |
| **Control (Client → Server, fire-and-forget)** | `req:change-mode`, `req:process:activate`, `req:process:deactivate`, `req:process:clear`, `req:brew:confirm:cancel`, `req:raise-temp`, `req:lower-temp`, `req:change-brew-target`, `req:raise-brew-target`, `req:lower-brew-target`, `req:change-grind-target`, `req:raise-grind-target`, `req:lower-grind-target`, `req:grind:activate`, `req:grind:deactivate`, `req:steam:toggle`, `req:scale:tare`, `req:autotune-start`, `req:ota-start` | `WebSocketHandler.cpp:231-307` |
| **RPC (Client → Server → `res:*`)** | `req:ota-settings`, `req:flush:start`, `req:flush:stop`, `req:profiles:list`, `req:profiles:load`, `req:profiles:save`, `req:profiles:delete`, `req:profiles:select`, `req:profiles:favorite`, `req:profiles:unfavorite`, `req:profiles:reorder`, `req:history:delete`, `req:history:delete-all`, `req:history:notes:get`, `req:history:notes:save`, `req:history:rebuild`, `req:cleaning:backflush:start`, `req:cleaning:backflush:complete`, `req:cleaning:descaling:start`, `req:cleaning:descaling:complete`, `req:setup:test:start`, `req:setup:test:abort`, `req:wifi:scan`, `req:smart-dose:set`, `req:smart-dose:adjust`, `req:smart-dose:calibrate`, `req:mahlkonig:status` | `WebSocketHandler.cpp`, `ShotHistoryPlugin.cpp`, `CleaningSchedulePlugin.cpp`, `SetupWizardPlugin.cpp`, `SmartDosePlugin.cpp`, `MahlkonigPlugin.cpp` |

---

## 14. Custom Branch Workflow (`keyvan-stilosa`) & Local Wireless OTA

Customizations for this DeLonghi Stilosa live on branch **`keyvan-stilosa`** while keeping upstream `RELEASE_URL` (`jniebuhr/gaggimate`) untouched. Upstream OTA is strictly manual (`req:ota-start`), so it never silently overwrites custom builds.

### Custom Features on `keyvan-stilosa`
1. **Stilosa Thermal Controller (`lib/GaggiMateController/src/peripherals/StilosaThermalController.h`, `Heater.cpp`):**
   - 4-state coupled Boiler + Grouphead + Outer-Shell Sensor Luenberger observer + in-flight energy predictor (`k'=0.98 °C/s`, `τ_h=16 s`, `τ_s=28 s`, `L=4 s`, steady-state-only `dBias` adaptation) running at 1 Hz in raw sensor °C.
   - Recommended `/api/settings` PID string: `pid=160,0.40,0,0.75` (`Kp`=predictive proportional gain, `Ki`=conditional steady-state integral trim, `Kd=0`, `Kff`=flow feedforward).
   - **Instant A/B escape hatch (no reflash):** set a negative `Kd` (e.g. `pid=28,0.015,-896,0.30`) to bypass `StilosaThermalController` and revert to stock `SimplePID` (using `|Kd|`).
2. **Local Wireless Push (`POST /api/ota/upload?cp=display|controller` in `WebUIPlugin.cpp`, PR #1136):**
   - Gated behind default-off NVS setting `localOtaEnabled` (`403` when off). Enabling via **Settings → System & Updates** or `POST /api/settings` with `localOtaEnabled=true` returns `localOtaPendingConfirmation=true` and does **not** enable until confirmed on the physical display. Headless builds reject enablement and uploads with `403` because no confirmation UI exists.
   - Confirmation uses the brew-style overlay on the display: press the right-side play/confirm icon (`confirm_ignore_button`) to approve; press the left-side back arrow (`confirm_back_button`) or navigate away to cancel. Enable confirmation expires after 60s; upload confirmation remains pending until confirmed or cancelled.
   - `POST /api/ota/upload?cp=display` stages the display image in the inactive ESP32 OTA partition (`esp_ota_*`) and returns `202` + `{"ok":true,"component":"display","status":"awaiting_confirmation"}`. Confirmation selects the boot partition and schedules reboot (`pendingRestartAt`); cancellation/disable cleans up staged state.
   - `POST /api/ota/upload?cp=controller` writes the controller image to LittleFS staging file `/board-firmware.bin.tmp`, renames it to `/board-firmware.bin` (`CONTROLLER_FIRMWARE_PATH` in `lib/OTA/src/ControllerOTA.h:9`), and returns `202` + `{"ok":true,"component":"controller","status":"awaiting_confirmation"}`. Confirmation sets `localControllerOtaPending`; `WebUIPlugin::loop()` calls `ota->flashLocalController(...)` → `ControllerOTA::flashLocalFile()` → `transfer()` over the active BLE `OtaSender` (`evt:ota-progress` phase `3` controller FW → phase `4` finished, or `5` failed / `6` unconfirmed).
   - The controller must be powered and BLE link up (`lnk=ble`, `sys=ready`, no active process) before the controller push. USB-C to the display is only needed for the one-time display bootstrap or recovery; wireless pushes need no USB-C.
   - Built controller binary path: `.pio/build/controller/firmware.bin`; `scripts/release.sh` copies it to `board-firmware.bin` for release bundles.

### Local Wireless OTA Upload Flow (verified on `v1.10.1-stilosa.3`)
1. Ensure display is booted and `sys.s == "ready"`; controller powered and BLE link up (`lnk=ble`); no active process/autotune and `updating=false`.
2. Enable local upload endpoint:
   `curl -4 -sS -X POST "${GM_URL}/api/settings" --data-urlencode "localOtaEnabled=true" | jq '{localOtaEnabled, localOtaPendingConfirmation}'`
   Expected `{"localOtaEnabled":false,"localOtaPendingConfirmation":true}`. On the display overlay press the right-side play/confirm icon (`confirm_ignore_button`) to approve; press the left-side back arrow (`confirm_back_button`) or navigate away to cancel. Enable confirmation expires after 60s and cancels. After approval, `localOtaEnabled=true`.
3. Upload controller firmware with explicit binary Content-Type:
   `curl -4 -sS -m 60 -H 'Content-Type: application/octet-stream' -X POST --data-binary @.pio/build/controller/firmware.bin "${GM_URL}/api/ota/upload?cp=controller" | jq .`
   Expected HTTP `202`: `{"ok":true,"component":"controller","status":"awaiting_confirmation"}`. On the display overlay press the right-side play/confirm icon to approve; press the left-side back arrow or navigate away to cancel and discard the staged file. After approval, `WebUIPlugin::loop()` flashes the controller over BLE; monitor `evt:ota-progress` (`phase=3` controller FW, `phase=4` finished, `phase=5` failed, `phase=6` unconfirmed).
4. Verify completion with `req:ota-settings`:
   - `displayVersion` and `controllerVersion` should both be the built tag (e.g. `v1.10.1-stilosa.3`), `updating=false`, `controllerTaskHealth=true`. New firmware refreshes `controllerVersion` on reconnect; allow a reconnect after controller reboot before checking.
   - `spiffsUsed` diagnostic: baseline ~135,168 B; while controller image is staged ~876,544 B (baseline + 737,696 B firmware); after successful flash it returns to baseline because `flashLocalFile()` removes `/board-firmware.bin`.
5. Apply tuned PID gains after controller flash:
   `curl -4 -sS -X POST "${GM_URL}/api/settings" --data-urlencode "pid=160,0.40,0,0.75" | jq '{pid}'`
6. For display updates, use the same endpoint with `cp=display` and a longer timeout:
   `curl -4 -sS -m 180 -H 'Content-Type: application/octet-stream' -X POST --data-binary @.pio/build/display/firmware.bin "${GM_URL}/api/ota/upload?cp=display" | jq .`
   Expected HTTP `202`: `{"ok":true,"component":"display","status":"awaiting_confirmation"}`. On the display overlay press the right-side play/confirm icon to approve; press the left-side back arrow or navigate away to cancel. After approval, the boot partition is selected and the display reboots. A 60s timeout can abort the display upload before the response arrives; 180s worked for the ~4 MB display image.

### Gotchas
- **Content-Type gotcha (critical):** `curl --data-binary` defaults to `Content-Type: application/x-www-form-urlencoded`. ESPAsyncWebServer's `WebRequest.cpp` treats that as a plain POST and parses form chars instead of invoking the binary body callback (`handleLocalOtaUploadBody`), so uploads stall around ~134 KB / can end with `curl: (56) Recv failure: Connection reset by peer`. Always send `-H 'Content-Type: application/octet-stream'` (the web UI does this in `web/src/pages/Settings/tabs/SystemTab.jsx`).
- **Confirmation overlay gotcha:** local OTA enable and upload require physical display confirmation. Press the right-side play/confirm icon (`confirm_ignore_button`) to approve; press the left-side back arrow (`confirm_back_button`) or navigate away to cancel. Enable confirmation expires after 60s; upload confirmation remains pending until confirmed or cancelled. Headless builds return `403`.
- **Display upload timeout:** use `-m 180` for display firmware; a 60s timeout can abort before the response arrives. Controller uploads use `-m 60` and return `202 awaiting_confirmation` before BLE transfer completes.
- **Controller power/BLE gotcha:** if the controller is unplugged/powered off, `ControllerOTA::flashLocalFile()` sees `sender->isLinkUp() == false` and fails before transfer. USB-C to display does not power the controller. Plug the machine into power and confirm BLE link before retrying.
- **Active process / update guard:** upload returns `409` if active process, autotune, updating, pending restart, pending controller flash, or local OTA reservation; stop active process/autotune and wait for `updating=false`.
- **Image validation:** body must start with ESP32 image magic `0xE9` and be non-empty; otherwise `400`/`500` error JSON.
- **`cp` must be `display` or `controller`**; anything else returns `400`.
- **Cancellation/disable cleanup:** `POST /api/settings` with `localOtaEnabled=false` cancels pending enable/upload confirmation and cleans staged upload state; navigating away from the overlay cancels upload confirmation.

### Fork CI Capabilities (`2bigO/gaggimate`)
- Fork workflows include `check.yml`, `ota-testbench.yml`, `build.yml`, `build-nightly.yml`, `pr-flash.yml`, and the fork-only `local-ota-production.yml`.
- `local-ota-production.yml` runs the production-path suite and helper admission suite:
  - `pio test -e native-controller -f test_local_ota_production`
  - `pio test -e native -f test_local_ota`
- `native-controller` compiles production `Controller.cpp` with `sim/platform` host shims and mock comms, using `scripts/embed_webui_pre.py` to generate the machine-profile schema. It pins PlatformIO install with `pip install --only-binary :all: platformio==6.2.0`.
- `test/test_local_ota_production` exercises `Controller::startProcess()`, `Controller::tryReserveLocalOta()`, and the shared `processMutex` in both orderings (3 tests). `test/test_local_ota` covers helper admission and upload ownership (7 tests).
- The fork-only workflow lives on `keyvan-stilosa`; it was intentionally removed from the upstream PR branch `feat/local-ota-upload` in commit `f603b5dc` so upstream CI does not carry fork-specific workflow additions.
- Verified fork CI run on `keyvan-stilosa`: https://github.com/2bigO/gaggimate/actions/runs/51738082822 (passed).
- Post-tag commits on `keyvan-stilosa` add docs, native tests, and fork CI; the live firmware baseline is display `v1.10.1-stilosa.3` (`0d4e9f76`) and controller `v1.10.1-stilosa.4` (`d664052c`).

### Tagging, Building & Pushing Patches
Use semver tags `v<upstream-next-patch>-stilosa.<N>` (e.g. `v1.10.1-stilosa.3` on top of `v1.10.0`). Because `v1.10.1-stilosa.3 > v1.10.0` and `< v1.10.1` / `v1.11.0`, upstream `v1.10.0` won't trigger a false update badge while real upstream releases still show as available.

```bash
# 1. Run native unit tests
uvx --from platformio pio test -e native -f test_stilosa_thermal
uvx --from platformio pio test -e native -f test_local_ota
uvx --from platformio pio test -e native-controller -f test_local_ota_production

# 2. Tag patch before building (auto_firmware_version.py embeds git describe into BUILD_GIT_VERSION)
git tag v1.10.1-stilosa.3

# 3. Build controller firmware (~12s)
uvx --from platformio pio run -e controller

# 4. Build embedded Web UI + display firmware (needed only when display or web/ changes)
(cd web && bun install --frozen-lockfile --ignore-scripts && bun run build)
gzip -f web/dist/assets/*.js web/dist/assets/*.css
python3 scripts/embed_webui.py --src web/dist --out src/display/webassets
rm -f web/bun.lock
uvx --from platformio pio run -e display

# 5a. ONE-TIME display bootstrap (or after an upstream OTA overwrites the display):
#     Connect LilyGo H741-01 USB-C to host (/dev/ttyACM0), then flash display:
uvx --from platformio pio run -e display -t upload

# 5b. WIRELESS pushes thereafter (no USB needed for either chip!):
#     Enable local OTA (requires physical display confirmation; see flow above):
curl -4 -sS -X POST "${GM_URL}/api/settings" --data-urlencode "localOtaEnabled=true" | jq '{localOtaEnabled, localOtaPendingConfirmation}'
#     Press display right-side play/confirm icon to approve enablement.

#     Push controller over Wi-Fi -> BLE (~30s; monitor via evt:ota-progress):
#     IMPORTANT: use binary Content-Type; curl's default form-urlencoded stalls the upload.
curl -4 -sS -m 60 -H 'Content-Type: application/octet-stream' -X POST --data-binary @.pio/build/controller/firmware.bin \
  "${GM_URL}/api/ota/upload?cp=controller" | jq .

#     Press display right-side play/confirm icon to approve controller flash.

#     Push display over Wi-Fi (reboots after confirmation):
curl -4 -sS -m 180 -H 'Content-Type: application/octet-stream' -X POST --data-binary @.pio/build/display/firmware.bin \
  "${GM_URL}/api/ota/upload?cp=display" | jq .
#     Press display right-side play/confirm icon to approve display flash/restart.

# 6. Apply recommended Stilosa observer gains after flashing controller:
curl -4 -sS -X POST "${GM_URL}/api/settings" \
  --data-urlencode "pid=160,0.40,0,0.75" | jq '{pid}'
```

### Rebasing After an Upstream OTA (e.g. `v1.11.0`)
```bash
git fetch origin --tags
git checkout keyvan-stilosa
git rebase v1.11.0
git tag v1.11.1-stilosa.1
# Re-run steps 1–5a (one USB-C flash to display restores /api/ota/upload), then 5b for controller.
```
