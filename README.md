# PocketPad-ADV

Multi-console USB controller emulator for the **M5Stack Cardputer-ADV** (ESP32-S3, ESP-IDF v5.3+) that emulates both a genuine wired **Sony PlayStation 3 Controller (DualShock 3 / Sixaxis, `054C:0268`)** and a genuine wired **Xbox 360 Controller (`045E:028E` with retail XSM3 authentication)** over native USB OTG — paired with a **250 Hz UDP `:5050` (WMM Voice QoS) + WebSocket `:80`** bridge so you can play using any real controller (DualSense, DualShock 4, Xbox, 8BitDo) from **Linux, Windows, Android, or a browser**.

## Features

- **Switchable Genuine Console Personalities (`Fn + M`, Desktop/Android app, or Web UI)**
  - **PS3 DualShock 3 / Sixaxis (`054C:0268`):**
    - Verbatim 148-byte Sony Sixaxis HID report descriptor, `"Sony"` / `"PLAYSTATION(R)3 Controller"` strings, and dual 1 ms endpoints (`EP 0x81 IN` + `EP 0x02 OUT`).
    - Full PS3 EP0 feature-report handshake (`GET_REPORT` `0x01`/`0xF2`/`0xF5`/`0xEF`/`0xF7`/`0xF8`, `SET_REPORT` `0xEF`/`0xF5`/`0xF4`), including genuine **Page `0xA0` Sixaxis calibration EEPROM** (`0g = 512`, `-1g = 399`, `113 counts/g`) so games like *LittleBigPlanet* read accurate pitch, roll, and gravity.
    - All 17 buttons (including **PS Button**), both analog sticks, 12 pressure-sensitive analog channels, live **Sixaxis IMU**, live **Cardputer-ADV battery & charging status** in the PS3 XMB, live Player LEDs (`P1`–`P4`), and timed dual-motor rumble.
  - **Xbox 360 Wired Controller (`045E:028E` + Retail XSM3 Auth):**
    - Verbatim 153-byte 4-interface Xbox 360 configuration descriptor (`FF/5D/01` Control, `FF/5D/03` Audio, `FF/5D/02` Plugin, `FF/FD/13` XSM3 Security) via a custom TinyUSB vendor class driver (`usbd_app_driver_get_cb`).
    - Full software **Xbox Security Method 3 (XSM3)** retail console authentication powered by [InvoxiPlayGames/libxsm3](https://github.com/InvoxiPlayGames/libxsm3) with hardware-accelerated ESP32-S3 SHA-1 and a full 178-byte UTF-16LE security string descriptor.
    - Full 20-byte XInput reporting (all buttons + **Guide Button**, 16-bit signed analog sticks, 0–255 analog triggers), LED ring (`P1`–`P4`), and independent dual-motor rumble.
- **Zero-Stall UDP `:5050` Fast-Path & Dual-Core Isolation**
  - **UDP `:5050` (`IP_TOS = 0xC0` WMM Voice):** Eliminates TCP head-of-line blocking on congested 2.4 GHz Wi-Fi — a dropped wireless frame costs 4 ms instead of a 200–300 ms TCP retransmission stall. Uses 20-byte sequenced `0x54` frames (drops stale out-of-order packets) and 60 Hz async 5-byte `0x44` dual-motor rumble push.
  - **Core 0 (Network & Crypto Plane):** Wi-Fi (`WIFI_PS_NONE`, `WIFI_BW_HT20`, tuned 18 dBm PA linearity), lwIP (IRAM-optimized + TCP SACK), UDP `:5050` (prio 9), HTTP/WS `:80` (`TCP_NODELAY`, prio 8), and async XSM3 crypto worker.
  - **Core 1 (Real-Time USB & UI Plane):** TinyUSB (prio 6), event-driven USB TX task (prio 7), and TCA8418 I²C keyboard + 10 FPS ST7789 LCD dashboard (prio 2).
- **Cross-Platform Companion Apps with Embedded Wi-Fi Setup**
  - **Desktop GUI (Linux & Windows — `clients/python/pocketpad_gui.py`):** Lightweight PyQt6/PySide6 dashboard with zero CLI flags, live dual-stick/trigger/rumble/IMU monitor, saved settings, mode switcher, and **embedded first-time Wi-Fi setup** (no browser required).
  - **Android Companion APK (`clients/android/`):** Native Kotlin app over plain LAN UDP `:5050` or WS `:80` with **DualSense/DS4 native controller gyro** (`InputDevice.getSensorManager()` on Android 12+), phone IMU fallback, dual-motor vibration (`CombinedVibration.startParallel`), mode switcher, and **embedded first-time Wi-Fi setup**.
  - **Built-in Web UI (`http://<cardputer-ip>/`):** Fallback browser controller + WebHID DS5/DS4 gyro + touch buttons.

---

## Quick Start

### Option A: Prebuilt Release (Easiest — M5Launcher, Android, Windows & Linux)

Download the latest release from **[GitHub Releases](https://github.com/Braiden93/pocketpad-adv/releases)**:

- **M5Launcher (SD Card):** Copy **`PocketPad-ADV-vX.Y.Z-M5Launcher.bin`** to your Cardputer-ADV microSD card and flash it directly from **M5Launcher**!
- **Fresh USB Flash (`esptool`):** Flash **`PocketPad-ADV-vX.Y.Z-full-flash.bin`** at offset `0x0`:
  ```bash
  esptool.py --chip esp32s3 -p /dev/ttyACM0 -b 460800 write_flash 0x0 PocketPad-ADV-v1.0.0-full-flash.bin
  ```
- **Android:** Install **`PocketPad-ADV-vX.Y.Z.apk`**.
- **Linux / Windows Desktop:** Extract **`PocketPad-ADV-Desktop-vX.Y.Z.zip`** and run `launch_linux.sh` (or `python3 pocketpad_gui.py`) on Linux, or `launch_windows.bat` on Windows.

### Option B: Build Firmware from Source (ESP-IDF v5.3+)

```bash
git clone --recursive https://github.com/Braiden93/pocketpad-adv.git
cd pocketpad-adv

. /path/to/esp-idf/export.sh
idf.py set-target esp32s3
idf.py build
idf.py -p /dev/ttyACM0 flash
```

> **Re-flashing / Reboot Note:**
> - Once flashed, the Cardputer-ADV enumerates as a PS3 (`054c:0268`) or Xbox 360 (`045e:028e`) controller instead of a USB serial port.
> - Hold **`G0`** on the Stamp-S3 while plugging in USB to enter ROM download mode.
> - If `idf.py flash` leaves the board in USB-Serial/JTAG mode (`303a:1001`), press Reset / power-cycle, or run:
>   `esptool.py --chip esp32s3 -p /dev/ttyACM0 --before=no_reset --after=watchdog_reset chip_id`

### First-Time Wi-Fi Setup & Playing

1. Plug the Cardputer-ADV into your PS3, Xbox 360, or PC using a **USB-A to USB-C** cable.
2. On first boot (or press **`Fn + W`** anytime), the LCD bottom bar shows **`AP:PocketPad-Setup 192.168.4.1`**.
3. Join **`Cardputer-SixAxis-Setup`** Wi-Fi from your PC or phone.
4. Open **Wi-Fi Setup** directly inside the **Desktop GUI** or **Android App** (or open `http://192.168.4.1` in a browser), tap **Scan 2.4 GHz**, select your router, enter the password, and click **Save & Connect**.
5. The setup AP shuts off and the Cardputer connects in pure 2.4 GHz STA mode, displaying **`IP:192.168.x.xxx`** on the LCD.
6. Rejoin your normal Wi-Fi, enter that IP in the Desktop GUI or Android App, and click **Connect**!

---

## Cardputer-ADV Physical Keymap

Physical keys stay active alongside UDP/WebSocket input:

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
- **Why USB + LAN UDP:** ESP32-S3 has native USB OTG and BLE only (no Bluetooth Classic BR/EDR), and BLE HID is capped at 7.5–15 ms polling. Wired USB to the console + 250 Hz `UDP :5050` (WMM Voice QoS, `WIFI_PS_NONE`) provides full console compatibility, Sixaxis gyro, dual-motor rumble, and ~1–2 ms LAN latency.

---

## Documentation & Companion Clients

- [Architecture Overview](docs/ARCHITECTURE.md) — Dual-core task isolation, mode switching, input merging, and flash partitions.
- [USB, UDP & WebSocket Protocol](docs/PROTOCOL.md) — PS3 DS3 HID + Page `0xA0` calibration, Xbox 360 XInput + XSM3, UDP `:5050` sequenced frames, and 5-byte `0x44` rumble push.
- [Wi-Fi Provisioning & Web UI](docs/WIFI_AND_WEB_UI.md) — WPA3-SAE 2.4 GHz setup flow, REST endpoints, and browser fallback.
- [Desktop Companion App (Linux & Windows)](clients/python/README.md) — Lightweight PyQt6/PySide6 GUI + headless CLI (`evdev` + `hid-playstation` on Linux; zero-dep XInput + optional DualSense/DS4 `hidapi` on Windows).
- [Android Companion App (Kotlin)](clients/android/README.md) — Native Android APK (`UDP :5050` / `WS :80`), DualSense/DS4 native gyro, phone IMU, dual-motor rumble, and embedded Wi-Fi setup.

## Credits & Licensing

- **PocketPad-ADV** application code is licensed under the **MIT License** — see [LICENSE](LICENSE).
- Retail Xbox 360 authentication uses **[InvoxiPlayGames/libxsm3](https://github.com/InvoxiPlayGames/libxsm3)** (included as a git submodule under `components/libxsm3`), licensed under **LGPL v2.1** (with ExCrypt files under 3-clause BSD).
