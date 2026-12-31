# PocketPad-ADV

Multi-console USB controller emulator for the **M5Stack Cardputer-ADV** (ESP32-S3, ESP-IDF v5.3+) that emulates both a genuine wired **Sony PlayStation 3 Controller (DualShock 3 / Sixaxis, `054C:0268`)** and a genuine wired **Xbox 360 Controller (`045E:028E` with retail XSM3 authentication)** over native USB OTG — with a **250 Hz LAN WebSocket Web UI** so you can play using any real controller (DualSense, DualShock 4, Xbox, 8BitDo) paired to your phone or PC.

## Features

- **Switchable Genuine Console Personalities (`Fn + M` or Web UI)**
  - **PS3 DualShock 3 / Sixaxis (`054C:0268`):**
    - Verbatim 148-byte Sony Sixaxis HID report descriptor, `"Sony"` / `"PLAYSTATION(R)3 Controller"` strings, and dual 1 ms endpoints (`EP 0x81 IN` + `EP 0x02 OUT`).
    - Full PS3 EP0 feature-report handshake (`GET_REPORT` `0x01`/`0xF2`/`0xF5`/`0xEF`/`0xF7`/`0xF8`, `SET_REPORT` `0xEF`/`0xF5`/`0xF4`) for real PS3 consoles (XMB, Safe Mode, in-game) and Linux `hid-sony`.
    - All 17 buttons (including **PS Button**), both analog sticks, 12 pressure-sensitive analog channels, live Player LEDs (`P1`–`P4`), and rumble.
  - **Xbox 360 Wired Controller (`045E:028E` + Retail XSM3 Auth):**
    - Verbatim 153-byte 4-interface Xbox 360 configuration descriptor (`FF/5D/01` Control, `FF/5D/03` Audio, `FF/5D/02` Plugin, `FF/FD/13` XSM3 Security) via a custom TinyUSB vendor class driver (`usbd_app_driver_get_cb`).
    - Full software **Xbox Security Method 3 (XSM3)** retail console authentication powered by [InvoxiPlayGames/libxsm3](https://github.com/InvoxiPlayGames/libxsm3) with hardware-accelerated ESP32-S3 SHA-1 and a full 178-byte UTF-16LE security string descriptor.
    - Full 20-byte XInput reporting (all buttons + **Guide Button**, 16-bit signed analog sticks, 0–255 analog triggers), LED ring (`P1`–`P4`), and rumble.
- **Low-Latency Dual-Core Architecture**
  - **Core 0 (Network Plane):** Wi-Fi (max TX power, `WIFI_PS_NONE`, `WIFI_BW_HT20`), lwIP (IRAM-optimized), HTTP/WebSocket server (`TCP_NODELAY = 1`, priority 8), and async XSM3 crypto worker.
  - **Core 1 (Real-Time USB Plane):** TinyUSB + event-driven USB TX task (`xTaskNotifyGive` instant wake, 250 Hz heartbeat).
- **Wi-Fi Provisioning & Modern 2.4 GHz STA Mode**
  - Boots into **`PocketPad-ADV-Setup`** (`192.168.4.1`) when unconfigured so you can scan and pick your 2.4 GHz network (supports Open, WPA2-PSK, WPA2/WPA3-Transition, and **WPA3-SAE** with H2E + PMF).
  - Once provisioned, shuts down the setup AP cleanly (never hijacks your phone's Wi-Fi), connects in pure STA mode, and displays its LAN IP on the LCD.
- **250 Hz LAN Web Controller Bridge (`http://<cardputer-ip>/`)**
  - Captures any controller connected to your phone or PC via `navigator.getGamepads()` and streams 10-byte binary WebSocket frames with `ws.bufferedAmount` backpressure and live **`WS: <N> ms`** RTT readout.
  - Includes on-screen **PS/Guide, Select, Start, D-Pad, Face, and L1–R2** touch buttons plus a one-click **PS3 / Xbox 360** mode switcher.
- **Built-In Cardputer-ADV Controls & 10 FPS LCD Dashboard**
  - Full simultaneous multi-key rollover on the TCA8418 4×14 matrix + Stamp-S3 `G0` button, merged seamlessly with WebSocket input.
  - Lightweight 10 FPS 240×135 ST7789 display showing active console mode (`PS3 DS3` / `XBOX360`), USB status, Player LEDs, cached battery %, Wi-Fi IP, and live button/stick highlights.

---

## Quick Start

### 1. Clone (with submodules)

```bash
git clone --recursive https://github.com/Braiden93/pocketpad-adv.git
cd pocketpad-adv
```

*(If you already cloned without `--recursive`, run `git submodule update --init --recursive`.)*

### 2. Build & Flash (ESP-IDF v5.3+)

```bash
. /path/to/esp-idf/export.sh

idf.py set-target esp32s3
idf.py build
idf.py -p /dev/ttyACM0 flash
```

> **Re-flashing / Reboot Note:**
> - Once flashed, the Cardputer-ADV enumerates as a PS3 (`054c:0268`) or Xbox 360 (`045e:028e`) controller instead of a USB serial port.
> - To enter ROM download mode for re-flashing, hold **`G0`** on the Stamp-S3 while plugging in USB (or powering on).
> - If `idf.py flash` leaves the board in USB-Serial/JTAG mode (`303a:1001`), press Reset / power-cycle, or run:
>   `esptool.py --chip esp32s3 -p /dev/ttyACM0 --before=no_reset --after=watchdog_reset chip_id`

### 3. Wi-Fi Setup & Playing

1. Plug the Cardputer-ADV into your PS3, Xbox 360, or PC using a **USB-A to USB-C** cable.
2. On first boot, the LCD bottom bar shows **`AP:PocketPad-Setup 192.168.4.1`**.
3. Join **`PocketPad-ADV-Setup`** from your phone or PC and open **`http://192.168.4.1`**.
4. Pick your 2.4 GHz Wi-Fi network, enter the password, and click **Save & Connect**.
5. The setup AP shuts off; once connected, the Cardputer LCD displays **`IP:192.168.x.xxx`**.
6. Rejoin your normal Wi-Fi, pair/plug in your real controller, open **`http://<that-ip>/`**, press any button on the controller, and play.
7. Press **`Fn + M`** on the Cardputer (or click the mode button in the Web UI) anytime to switch between **PS3 DS3** and **Xbox 360** modes.

---

## Cardputer-ADV Physical Keymap

Physical keys stay active alongside WebSocket input:

| Cardputer Key | PS3 DualShock 3 | Xbox 360 |
|---|---|---|
| `W` / `A` / `S` / `D` | D-Pad *(default)* or Left Stick (`Tab`) | D-Pad or Left Stick (`Tab`) |
| `;` / `,` / `.` / `/` | Right Stick (Up/Left/Down/Right) | Right Stick |
| `I` / `L` / `K` / `J` | Triangle / Circle / Cross / Square | Y / B / A / X |
| `Enter` / `Del` | Cross / Circle *(quick menu nav)* | A / B |
| `Q` / `1` | L1 / L2 | LB / LT |
| `O` / `P` | R1 / R2 | RB / RT |
| `Z` / `M` | L3 / R3 | LS / RS |
| `V` (or `-`) / `B` (or `=`) | SELECT / START | Back / Start |
| `Space` / `` ` `` / `G0` | **PS Button** | **Xbox Guide Button** |
| `Fn + M` | Toggle PS3 ↔ Xbox 360 mode (reboots) | Toggle PS3 ↔ Xbox 360 mode |
| `Fn + W` | Re-open Wi-Fi Setup AP | Re-open Wi-Fi Setup AP |
| `Fn + H` | Toggle on-screen keymap help | Toggle on-screen keymap help |

---

## Hardware Notes

- **USB Cable:** Use a **USB-A to USB-C** cable (direct USB-C to USB-C cables on some hosts fail to enumerate because the Stamp-S3 bridges `CC1`/`CC2`).
- **Why USB + LAN Wi-Fi:** ESP32-S3 has native USB OTG and BLE only (no Bluetooth Classic BR/EDR), and BLE HID is capped at 7.5–15 ms polling. Wired USB to the console + 250 Hz `TCP_NODELAY` LAN WebSocket (`WIFI_PS_NONE`, max TX power) provides full console compatibility and low latency.

---

## Documentation & Companion Clients

- [Architecture Overview](docs/ARCHITECTURE.md) — Dual-core task layout, mode switching, input merging, and flash partitions.
- [USB & WebSocket Protocol](docs/PROTOCOL.md) — PS3 DualShock 3 HID, Xbox 360 XInput + XSM3 retail authentication, and 18-byte WebSocket binary format.
- [Wi-Fi Provisioning & Web UI](docs/WIFI_AND_WEB_UI.md) — WPA3-SAE 2.4 GHz setup flow, HTTP/WS endpoints, and W3C Gamepad API mapping.
- [Android Companion App (Kotlin)](clients/android/README.md) — Native Android APK (`ws://`, no HTTPS) with **DualSense / DS4 native controller gyro** (`InputDevice.getSensorManager()` on Android 12+), phone IMU fallback, rumble, and on-screen PS/Guide button.
- [Python Companion Bridge (Linux)](clients/python/README.md) — Zero-dependency Linux `evdev` + kernel `hid-playstation` Motion Sensors bridge with full DualSense/DS4 Sixaxis gyro and rumble.

## Credits & Licensing

- **PocketPad-ADV** application code is licensed under the **MIT License** — see [LICENSE](LICENSE).
- Retail Xbox 360 authentication uses **[InvoxiPlayGames/libxsm3](https://github.com/InvoxiPlayGames/libxsm3)** (included as a git submodule under `components/libxsm3`), licensed under **LGPL v2.1** (with ExCrypt files under 3-clause BSD). Complete buildable source is provided here so you can modify and relink `libxsm3` in compliance with LGPL v2.1.
