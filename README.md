# Cardputer-SixAxis

Firmware for the **M5Stack Cardputer-ADV** (ESP32-S3) written in **ESP-IDF** that emulates a genuine wired **Sony PLAYSTATION(R)3 Controller (DualShock 3 / Sixaxis, `054C:0268`)** over native USB OTG — with **all 17 buttons (including the PS button)**, both analog sticks, 12 pressure-sensitive analog channels, and a **250 Hz LAN WebSocket Web UI** so you can play using any real controller (DualSense, DualShock 4, Xbox, 8BitDo) paired to your phone or PC.

## Features

- **Genuine Sony DualShock 3 USB Identity (`054C:0268`)**
  - Exact 148-byte Sony Sixaxis/DS3 HID report descriptor, `"Sony"` / `"PLAYSTATION(R)3 Controller"` strings, and dual 1 ms interrupt endpoints (`EP 0x81 IN` + `EP 0x02 OUT`).
  - Complete PS3 control-transfer handshake (`GET_REPORT` `0x01`, `0xF2`, `0xF5`, `0xEF`, `0xF7`, `0xF8`; `SET_REPORT` `0xEF`, `0xF5`, `0xF4`) so both real PS3 consoles (XMB, Safe Mode, games) and Linux `hid-sony` bind cleanly with zero errors.
  - Parses PS3 Output Report `0x01` to display live **Player LEDs (`P1`–`P4`)** and **rumble** state on the Cardputer LCD (and forwards rumble to the browser Gamepad API when supported).
- **Wi-Fi Provisioning & Modern 2.4 GHz STA Mode**
  - Boots into a setup AP (`Cardputer-SixAxis-Setup` @ `192.168.4.1`) when unconfigured so you can scan and pick your 2.4 GHz network (supports Open, WPA2-PSK, WPA2/WPA3-Transition, and **WPA3-SAE** with H2E + PMF).
  - Once provisioned, shuts down the setup AP cleanly (no hijacking your phone's Wi-Fi), joins your LAN in pure STA mode with `WIFI_PS_NONE` (~1–2 ms latency), and displays its IP on the LCD.
- **250 Hz LAN Web Controller Bridge (`http://<cardputer-ip>/`)**
  - Captures any controller connected to your phone or PC via the browser's `navigator.getGamepads()` API and streams 10-byte binary frames over WebSocket (`/ws`).
  - Includes interactive on-screen **PS / Select / Start / D-Pad / Face / L1–R2** buttons (handy if a mobile OS intercepts the hardware PS/Home button).
- **Built-In Cardputer-ADV Physical Controls & Live LCD Visualizer**
  - Full simultaneous multi-key rollover on the TCA8418 4×14 keyboard matrix + Stamp-S3 `G0` button.
  - Live 240×135 ST7789 dashboard showing USB status, Player LEDs, battery %, Wi-Fi IP, `WEB` active badge, and real-time button/stick highlights.

---

## Quick Start

### 1. Clone (with submodules)

```bash
git clone --recursive https://github.com/Braiden93/Cardputer-SixAxis.git
cd Cardputer-SixAxis
```

*(If you already cloned without `--recursive`, run `git submodule update --init --recursive`.)*

### 2. Build & Flash (ESP-IDF v5.3+)

```bash
# Activate your ESP-IDF environment
. /path/to/esp-idf/export.sh

idf.py set-target esp32s3
idf.py build
idf.py -p /dev/ttyACM0 flash
```

> **Re-flashing / Reboot Note:**
> - Once flashed, the Cardputer-ADV enumerates as `054c:0268 Sony Corp. Batoh Device / PlayStation 3 Controller` instead of a USB serial port.
> - To enter ROM download mode for re-flashing later, hold **`G0`** on the Stamp-S3 while plugging in USB (or powering on).
> - If `idf.py flash` leaves the board in USB-Serial/JTAG mode (`303a:1001`), press Reset / power-cycle, or run:
>   `esptool.py --chip esp32s3 -p /dev/ttyACM0 --before=no_reset --after=watchdog_reset chip_id`

### 3. Wi-Fi Provisioning & Web Controller Flow

1. Power on or plug the Cardputer-ADV into your PS3 (or PC) using a **USB-A to USB-C** cable.
2. On first boot, the LCD bottom bar shows **`AP:SixAxis-Setup 192.168.4.1`**.
3. Connect your phone or PC to **`Cardputer-SixAxis-Setup`** and open **`http://192.168.4.1`**.
4. Pick your 2.4 GHz Wi-Fi network, enter the password, and click **Save & Connect**.
5. The setup AP turns off automatically; once connected, the Cardputer LCD displays **`IP:192.168.x.xxx`**.
6. Rejoin your normal Wi-Fi, pair/plug in your real controller (DualSense, DS4, Xbox, 8BitDo), open **`http://<that-ip>/`**, press any button on the controller, and play.

*(Press **`Fn + W`** on the Cardputer or visit `http://<ip>/wifi` anytime to switch Wi-Fi networks.)*

---

## Cardputer-ADV Physical Keymap

Physical keys stay active alongside WebSocket input (merged automatically):

| Cardputer Key | DualShock 3 Function |
|---|---|
| `W` / `A` / `S` / `D` | D-Pad *(default)* or Left Stick — press **`Tab`** to toggle |
| `;` / `,` / `.` / `/` | Right Stick (Up / Left / Down / Right) |
| `I` / `L` / `K` / `J` | Triangle / Circle / Cross / Square |
| `Enter` / `Del` | Cross / Circle *(quick PS3 XMB navigation)* |
| `Q` / `1` | L1 / L2 |
| `O` / `P` | R1 / R2 |
| `Z` / `M` | L3 / R3 |
| `V` (or `-`) / `B` (or `=`) | SELECT / START |
| `Space` / `` ` `` / `G0` | **PS Button** |
| `Fn + H` | Toggle on-screen keymap help |
| `Fn + W` | Re-open Wi-Fi Setup AP |

---

## Hardware Notes

- **USB Cable:** Use a **USB-A to USB-C** cable (direct USB-C to USB-C cables on some hosts fail to enumerate because the Stamp-S3 bridges `CC1`/`CC2`).
- **Why USB + Wi-Fi (and not direct Bluetooth to PS3):** The Cardputer-ADV's ESP32-S3 supports **native USB OTG** and **BLE only** (no Bluetooth Classic BR/EDR). Real wireless PS3 pairing requires Bluetooth Classic, and BLE HID gamepads are limited to 7.5–15 ms polling intervals — so wired USB to the PS3 + 250 Hz LAN WebSocket (`WIFI_PS_NONE`) gives full genuine DS3 compatibility and low latency.

---

## Documentation

- [Architecture Overview](docs/ARCHITECTURE.md) — Module layout, FreeRTOS tasks, input merging, and partition table.
- [USB HID & WebSocket Protocol](docs/PROTOCOL.md) — Genuine DualShock 3 descriptors, feature-report handshake, 49-byte report layout, and 10-byte WebSocket binary format.
- [Wi-Fi Provisioning & Web UI](docs/WIFI_AND_WEB_UI.md) — WPA3-SAE 2.4 GHz setup flow, HTTP/WS endpoints, and W3C Gamepad API mapping.

## License

MIT — see [LICENSE](LICENSE).
