# Wakeupino (ESP32 Wake-on-LAN)

Firmware for **ESP32** that exposes a lightweight web panel to send **Wake-on-LAN (WoL)** packets, check device online/offline status via sequential browser polling, and manage configuration through a web interface (`setting`) with persistent storage in `Preferences` (NVS).

## How it works

- **Main panel (`/`, `/esp32`, `/advance`, `/advanced`)**: the page is returned immediately without blocking on pings. Devices with a configured IP display a pulsing dot (`.dot.wait`), and the browser queries `/advstatus?id=<n>` **one device at a time**, updating the status (online/offline/no response) and repeating the check every 10 seconds only while the tab is visible.
- **ESP32-side ping**: `PingDevice()` runs one `esp_ping` session at a time (`count = 1`, timeout configurable via `PING_TIMEOUT_MS`), avoiding concurrent parallel pings.
- **Magic Packet dispatch (`/action`, `/esp32/action`)**: accepts `cmd=wakeon|MAC|IP_BROADCAST` (IP is optional; if omitted, uses `WiFi.broadcastIP()`), validates the MAC address, applies an anti-spam cooldown (`WAKE_COOLDOWN_MS`), and sends 3 UDP packets on port `9`.
- **Settings (`/setting`)**: password-protected (`SETTINGPASSWORD`) with progressive backoff on failed attempts. Lets you configure up to 8 devices (name, MAC, optional IP) and network/logging parameters saved in NVS: UDP logging toggle, log server IP and port, and reverse proxy IP.
- **Access control and reverse proxy**: protected routes allow access from the local network or from the configured proxy IP (`proxyIp`). When requests come through the proxy, links to pages, actions, and status use paths under `/esp32/` (and `WEBSITEBASE` for pages/actions).
- **Wi-Fi and status LED**: tries the primary network (`SSID`) first and, only if that fails and `SSIDEM` is not empty, tries the fallback network. `LED_PIN` (GPIO 2) stays **on only when the ESP32 is not connected to Wi-Fi** and off when online; if it stays offline past `WIFI_RESTART_MS`, the board reboots.
- **Logging**: prints to `Serial` in English and, if enabled, sends the same messages over UDP to `logServerIp:logServerPort`.

## Installation

1. **Prepare the development environment**: install the Arduino IDE (or PlatformIO) with **ESP32** board support (the sketch uses `WiFi.h`, `WiFiUdp.h`, `WebServer.h`, `Preferences.h`, and `ping/ping_sock.h`).
2. **Get the project**: clone the repository and open the project in the Arduino IDE.
3. **Configure credentials**: **rename `credentials.h.example` to `credentials.h`** and fill in your actual values before compiling:
   - `SSID` and `PASSWORDSSID` (primary Wi-Fi network)
   - `SSIDEM` and `PASSWORDEM` (fallback network; skipped if `SSIDEM` is empty)
   - `SETTINGPASSWORD` (password to access `/setting`)
   - `WEBSITEBASE` (public base URL used when requests arrive through the reverse proxy, e.g., `https://yourdomain.com`)
4. **Build and upload**: select the ESP32 board and serial port, then click *Upload*.
5. **First boot and verification**: open the Serial Monitor at `9600` baud to read the assigned IP and the list of endpoints (`http://<esp32-ip>:22113/advance`, `/setting`, `/advstatus`, etc.), then open `/setting` to save devices, proxy IP (default `192.168.1.100`), and log server IP/port (default `5140`).
   Set a static IP for the ESP32 on your router, and if you want remote access, open `WEB_PORT`.

## Main endpoints

| Route | IP check | Description |
| --- | --- | --- |
| `/`, `/esp32` | Local or proxy | Wake-on-LAN panel |
| `/advance`, `/advanced` | None | Wake-on-LAN panel |
| `/advstatus?id=<n>` | None | Online (`1`) / offline (`0`) status for device `n` |
| `/action` | Local or proxy | Executes WoL command |
| `/esp32/action` | None | Executes WoL command |
| `/setting` | Local or proxy | Login and NVS-backed configuration |

## Advanced option

IF want local dns remove comment in include MDNS and comment in /*//MDNS