# Wi-Fi Provisioning & Web Controller UI

## Provisioning Flow

Cardputer-SixAxis avoids hijacking your phone or PC's Wi-Fi during normal play by using a **Setup AP → Pure STA** flow:

1. **First Boot (or `Fn + W` / Failed STA after 6 retries):**
   - Starts in `WIFI_MODE_APSTA` with an open setup network **`Cardputer-SixAxis-Setup`** (channel 6, IP `192.168.4.1`).
   - `APSTA` mode allows the setup portal to run live 2.4 GHz Wi-Fi scans (`GET /api/scan`) while serving the setup page.
   - Unknown URLs return a `302` redirect to `http://192.168.4.1/` for captive-portal convenience.
2. **Saving Credentials:**
   - Submitting SSID + password (`POST /api/connect`) stores them in NVS (`wifi_cfg` namespace), replies `{"ok":true}`, waits 800 ms for the HTTP response to flush, and switches to pure **`WIFI_MODE_STA`** (turning off the setup AP completely).
3. **Modern 2.4 GHz STA Mode:**
   - Configured with `pmf_cfg.capable = true`, `pmf_cfg.required = false`, `sae_pwe_h2e = WPA3_SAE_PWE_BOTH`, and `threshold.authmode = WIFI_AUTH_WPA2_PSK` (or `WIFI_AUTH_OPEN` when password is empty) — compatible with modern **WPA2-PSK, WPA2/WPA3-Transition, and WPA3-SAE** 2.4 GHz routers.
   - Disables Wi-Fi modem sleep (`esp_wifi_set_ps(WIFI_PS_NONE)`) on `IP_EVENT_STA_GOT_IP` so WebSocket packets stay at ~1–2 ms latency instead of 100 ms DTIM intervals.
   - Displays **`IP:192.168.x.xxx`** on the Cardputer LCD bottom bar.

> **Note:** ESP32-S3 is a **2.4 GHz** Wi-Fi chip. Pick a 2.4 GHz (or dual-band 2.4/5 GHz shared-SSID) network in the setup list.

## HTTP & WebSocket Endpoints

| Endpoint | Method | Purpose |
|---|---|---|
| `/` | `GET` | Setup Portal HTML (in AP mode) or Web Controller UI (in STA mode) |
| `/wifi` | `GET` | Always opens the Wi-Fi Setup Portal (switch networks from STA mode) |
| `/api/scan` | `GET` | Runs a 2.4 GHz scan and returns deduplicated JSON `[{ssid, rssi, auth, open}]` |
| `/api/status` | `GET` | Returns JSON `{state, ip, ssid, usb, leds, rumble}` |
| `/api/connect` | `POST` | Accepts `{"ssid":"...","pass":"..."}`, saves to NVS, and switches to STA |
| `/ws` | `GET` (WS) | Binary WebSocket endpoint for 250 Hz controller input & status feedback |

## Browser Gamepad API Mapping

The Web UI polls `navigator.getGamepads()` every 4 ms (250 Hz) using the **W3C Standard Gamepad** mapping (supported natively by DualSense, DualShock 4, Xbox One/Series, and 8BitDo controllers in Chrome, Edge, Firefox, and Safari):

| W3C Index | DS3 Button / Axis |
|---|---|
| `buttons[0]` / `[1]` / `[2]` / `[3]` | Cross / Circle / Square / Triangle |
| `buttons[4]` / `[5]` | L1 / R1 |
| `buttons[6]` / `[7]` | L2 / R2 *(full 0–255 analog value + digital threshold)* |
| `buttons[8]` / `[9]` | SELECT / START |
| `buttons[10]` / `[11]` | L3 / R3 |
| `buttons[12..15]` | D-Pad Up / Down / Left / Right |
| `buttons[16]` | PS Button *(also available as an on-screen red `PS` button)* |
| `axes[0..3]` | Left Stick X/Y, Right Stick X/Y *(4% center deadzone)* |

## Troubleshooting

- **Controller not showing up in browser:** Press any button on the controller after opening the page — browsers intentionally hide gamepads until a button press for privacy.
- **Hardware PS/Home button opens phone launcher/Steam instead:** Tap the red on-screen **`PS`** button in the Web UI (or press `Space` / `G0` on the Cardputer).
- **Wrong Wi-Fi password entered:** Wait ~15 seconds (6 retries) for automatic fallback to `Cardputer-SixAxis-Setup`, or press **`Fn + W`** on the Cardputer immediately.
