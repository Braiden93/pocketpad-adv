# Wi-Fi Provisioning & Companion Apps / Web UI

## Provisioning Flow (In-App or Browser)

PocketPad-ADV uses a **Setup AP → Pure STA** flow so your phone or PC stays on normal home Wi-Fi during gameplay. You can complete first-time setup **directly inside the Desktop GUI or Android App** (no browser needed), or via the built-in web portal:

1. **First Boot (or `Fn + W` / Failed STA after 6 retries):**
   - Starts `WIFI_MODE_APSTA` with open network **`Cardputer-SixAxis-Setup`** (channel 6, IP `192.168.4.1`).
   - `APSTA` mode allows live 2.4 GHz network scanning (`GET /api/scan`) while serving setup requests.
2. **Saving Credentials:**
   - Open **Wi-Fi Setup** in the Desktop GUI (`pocketpad_gui.py`), tap **Wi-Fi** in the Android app, or browse to `http://192.168.4.1/`.
   - Scan 2.4 GHz networks, select your router, and submit (`POST /api/connect`). Credentials are saved in NVS (`wifi_cfg`), and after 800 ms the setup AP shuts off cleanly and switches to pure **`WIFI_MODE_STA`**.
3. **Low-Latency 2.4 GHz STA Mode:**
   - Supports **Open, WPA2-PSK, WPA2/WPA3-Transition, and WPA3-SAE** (`pmf_cfg.capable = true`, `sae_pwe_h2e = WPA3_SAE_PWE_BOTH`).
   - Runs with **`WIFI_PS_NONE`** (modem sleep disabled), **`WIFI_BW_HT20`**, and tuned **18 dBm** TX power (`72`) for clean SNR on the compact PCB antenna.
   - Displays **`IP:192.168.x.xxx`** on the Cardputer LCD bottom bar.

> **Note:** ESP32-S3 is a **2.4 GHz** Wi-Fi chip — pick a 2.4 GHz or dual-band shared-SSID network.

## HTTP, WebSocket & UDP Endpoints

| Endpoint | Transport | Purpose |
|---|---|---|
| `UDP :5050` | UDP (`IP_TOS 0xC0`) | Primary 250 Hz controller fast-path (`0x54` sequenced input, `0x50` ping, `0x55` release, `0x44` async rumble) |
| `/` | `GET` (HTTP :80) | Setup Portal HTML (AP mode) or Web Controller UI (STA mode) |
| `/wifi` | `GET` (HTTP :80) | Opens the Wi-Fi Setup Portal anytime from STA mode |
| `/api/scan` | `GET` (HTTP :80) | Scans 2.4 GHz networks → `[{ssid, rssi, auth, open}]` |
| `/api/status` | `GET` (HTTP :80) | Returns `{state, mode, ip, ssid, usb, leds, rumble, rumble_small, batt, charging}` |
| `/api/mode` | `POST` (HTTP :80) | Accepts `{"mode":"ps3"|"x360"}`, persists to NVS, and reboots into that USB identity |
| `/api/connect` | `POST` (HTTP :80) | Accepts `{"ssid":"...","pass":"..."}`, saves to NVS, and switches to STA |
| `/ws` | `GET` (WS :80) | `TCP_NODELAY` binary WebSocket fallback for browser Web UI & legacy clients |

## Browser Fallback (Web UI)

If you prefer not to install a companion app, open `http://<cardputer-ip>/` in any desktop or mobile browser. It polls `navigator.getGamepads()` at 250 Hz, supports dual-motor `vibrationActuator.playEffect('dual-rumble')`, and includes optional WebHID DualSense/DS4 Sixaxis gyro (on Chromium desktop, whitelist `http://<cardputer-ip>` in `chrome://flags/#unsafely-treat-insecure-origin-as-secure`).

## Troubleshooting

- **Hardware PS / Guide button opens OS launcher or Steam:** Use the on-screen **`PS / GUIDE`** button in the Android/Web UI, or `Space` / `G0` on the Cardputer.
- **Wrong Wi-Fi password:** Wait ~15 s (6 retries) for automatic fallback to `Cardputer-SixAxis-Setup`, or press **`Fn + W`** on the Cardputer.
