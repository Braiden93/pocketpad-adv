# Wi-Fi Provisioning & Web Controller UI

## Provisioning Flow

PocketPad-ADV uses a **Setup AP → Pure STA** flow so your phone or PC stays on normal home Wi-Fi during gameplay:

1. **First Boot (or `Fn + W` / Failed STA after 6 retries):**
   - Starts `WIFI_MODE_APSTA` with open network **`PocketPad-ADV-Setup`** (channel 6, IP `192.168.4.1`).
   - `APSTA` mode allows live 2.4 GHz network scanning (`GET /api/scan`) while serving the setup page.
   - Unknown URLs return a `302` redirect to `http://192.168.4.1/` for captive-portal auto-open.
2. **Saving Credentials:**
   - `POST /api/connect` stores SSID + password in NVS (`wifi_cfg`), replies `{"ok":true}`, waits 800 ms for the response to flush, and switches to pure **`WIFI_MODE_STA`** (turning off the setup AP).
3. **High-Power Low-Latency STA Mode:**
   - Supports **Open, WPA2-PSK, WPA2/WPA3-Transition, and WPA3-SAE** (`pmf_cfg.capable = true`, `sae_pwe_h2e = WPA3_SAE_PWE_BOTH`).
   - Runs at **max TX power** (`esp_wifi_set_max_tx_power(84)`), **`WIFI_PS_NONE`** (modem sleep disabled), and **`WIFI_BW_HT20`** for clean 2.4 GHz SNR and ~1–2 ms latency.
   - Displays **`IP:192.168.x.xxx`** on the Cardputer LCD bottom bar.

> **Note:** ESP32-S3 is a **2.4 GHz** Wi-Fi chip — pick a 2.4 GHz or dual-band shared-SSID network.

## HTTP & WebSocket Endpoints

| Endpoint | Method | Purpose |
|---|---|---|
| `/` | `GET` | Setup Portal HTML (AP mode) or Web Controller UI (STA mode) |
| `/wifi` | `GET` | Opens the Wi-Fi Setup Portal anytime from STA mode |
| `/api/scan` | `GET` | Scans 2.4 GHz networks and returns deduplicated JSON `[{ssid, rssi, auth, open}]` |
| `/api/status` | `GET` | Returns JSON `{state, mode, ip, ssid, usb, leds, rumble}` |
| `/api/mode` | `POST` | Accepts `{"mode":"ps3"|"x360"}`, persists to NVS, and reboots into that USB identity |
| `/api/connect` | `POST` | Accepts `{"ssid":"...","pass":"..."}`, saves to NVS, and switches to STA |
| `/ws` | `GET` (WS) | `TCP_NODELAY` binary WebSocket endpoint for 250 Hz controller input & RTT/status |

## Browser Gamepad API Mapping & Sixaxis Gyro

The Web UI polls `navigator.getGamepads()` at 250 Hz (decoupled from `requestAnimationFrame` DOM updates) with an **8% radial deadzone + circular-to-DS3-square outer scaling** and `ws.bufferedAmount <= 256` backpressure (`<= 512` for button edges and stick flicks):

| W3C Standard Index | PS3 DualShock 3 | Xbox 360 |
|---|---|---|
| `buttons[0]` / `[1]` / `[2]` / `[3]` | Cross / Circle / Square / Triangle | A / B / X / Y |
| `buttons[4]` / `[5]` | L1 / R1 | LB / RB |
| `buttons[6]` / `[7]` | L2 / R2 *(0–255 analog + `>5` digital)* | LT / RT |
| `buttons[8]` / `[9]` | SELECT / START | Back / Start |
| `buttons[10]` / `[11]` | L3 / R3 | LS / RS |
| `buttons[12..15]` | D-Pad Up / Down / Left / Right | D-Pad |
| `buttons[16]` | PS Button | Xbox Guide Button |
| `axes[0..3]` | Left / Right Sticks *(8% radial deadzone + DS3 outer scaling)* | Left / Right Sticks |

### Enabling Sixaxis Motion / Gyro (DualSense / DualShock 4)

Because the standard W3C Gamepad API does not expose IMU sensors, click **`Enable Gyro (DS5/DS4)`** in the Web UI to stream raw accelerometer + yaw gyroscope data via **WebHID** (supports DualSense `054C:0CE6`, DualSense Edge `054C:0DF2`, and DualShock 4 `054C:05C4`/`09CC` over both USB and Bluetooth; falls back to `DeviceMotionEvent` on mobile):

- Chromium browsers restrict WebHID on plain `http://` LAN IPs. To allow it once on desktop Chrome/Brave/Edge, open `chrome://flags/#unsafely-treat-insecure-origin-as-secure`, add `http://<cardputer-ip>`, enable the flag, and relaunch.

## Troubleshooting

- **Controller not detected in browser:** Press any button on the controller after loading the page (browsers hide gamepads until the first button press).
- **Hardware PS / Guide button opens OS launcher or Steam:** Use the red on-screen **`PS`** button in the Web UI (or `Space` / `G0` on the Cardputer).
- **Wrong Wi-Fi password:** Wait ~15 s (6 retries) for automatic fallback to `PocketPad-ADV-Setup`, or press **`Fn + W`** on the Cardputer.
