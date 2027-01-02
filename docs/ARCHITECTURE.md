# Architecture Overview

PocketPad-ADV is organized into focused single-responsibility ESP-IDF modules under `main/`, with strict dual-core isolation between networking (Core 0) and real-time USB + local UI/I²C (Core 1).

## Module Layout

```text
pocketpad-adv/
├── CMakeLists.txt            # project(pocketpad_adv)
├── partitions.csv            # 8 MB flash layout with 4 MB factory app partition
├── sdkconfig.defaults        # ESP32-S3, TinyUSB, Core 0/1 pinning, WPA3 Wi-Fi, TCP SACK, HTTP WS
├── components/               # Git submodules (M5GFX, M5Unified, mooncake_log, libxsm3)
├── clients/
│   ├── android/              # Native Kotlin Android APK (UDP :5050 / WS :80, DS5/DS4 gyro, Wi-Fi setup)
│   └── python/               # Cross-platform Linux + Windows PyQt6/PySide6 GUI & CLI bridge
├── docs/
└── main/
    ├── main.cpp              # Boot sequence + Core 1 UI/input task spawn
    ├── ds3_state.h           # Shared controller input, host status, battery, USB mode & Wi-Fi types
    ├── ds3_usb.h / .c        # Mode dispatcher (PS3 / Xbox 360), DS3 HID, Page 0xA0 cal, Core 1 TX task
    ├── x360_usb.h / .c       # Xbox 360 XInput TinyUSB class driver + async libxsm3 auth worker
    ├── ds3_input.h / .cpp    # TCA8418 I2C keyboard matrix (n-key rollover) + G0 + Fn+M/W/H
    ├── ds3_wifi.h / .c       # NVS-backed AP provisioning + modern 2.4 GHz WPA3 STA (18 dBm tuned)
    ├── ds3_udp.h / .c        # Low-latency UDP :5050 fast-path (WMM Voice QoS, sequenced 0x54 frames)
    ├── ds3_web.h / .c        # HTTP REST/setup portal + TCP_NODELAY binary WebSocket bridge
    ├── ds3_ui.h / .cpp       # 10 FPS 240x135 ST7789 offscreen sprite dashboard + 15s battery sampler
    └── hal/
        ├── hal_config.h      # Cardputer-ADV pin assignments (HAL_PIN_KEYBOARD_INT = 11)
        └── adafruit_tca8418/ # TCA8418 I2C matrix driver
```

## Dual-Core Task Isolation

To eliminate Wi-Fi latency spikes caused by SPI LCD redraws or I²C keyboard polling, networking and USB/UI run on separate ESP32-S3 cores:

- **Core 0 — Network & Crypto Plane (100% dedicated to networking):**
  - `esp_wifi` (`CONFIG_ESP_WIFI_TASK_PINNED_TO_CORE_0=y`, TX power `72` / ~18 dBm for clean PA linearity on the compact PCB antenna, `WIFI_PS_NONE`, `WIFI_BW_HT20`).
  - `lwIP` TCP/IP task (`CONFIG_LWIP_TCPIP_TASK_AFFINITY_CPU0=y`, `CONFIG_LWIP_IRAM_OPTIMIZATION=y`, `CONFIG_LWIP_TCP_SACK_OUT=y`).
  - `ds3_udp_rx` task (priority 9, `IP_TOS = 0xC0` WMM Voice) — processes 20-byte sequenced controller packets and replies to pings with zero TCP head-of-line blocking.
  - `esp_http_server` (`core_id = 0`, `task_priority = 8`, `TCP_NODELAY = 1` on `/ws`) — serves REST API (`/api/status`, `/api/scan`, `/api/connect`, `/api/mode`), setup portal, and Web UI fallback.
  - `x360_auth` worker task (priority 4) — runs `xsm3_do_challenge_init()` / `xsm3_do_challenge_verify()` asynchronously so USB interrupts are never blocked.
- **Core 1 — Real-Time USB & Local UI Plane:**
  - `ds3_usb_tx` task (priority 7) — wakes immediately via `xTaskNotifyGive()` on local/UDP/WS input or host rumble/LED changes (1 ms busy retry, 4 ms / 250 Hz keepalive, timed DS3 rumble auto-expiry, and 60 Hz async `0x44` rumble push to UDP & WS).
  - TinyUSB device stack (`CONFIG_TINYUSB_TASK_AFFINITY_CPU1=y`, priority 6).
  - `ui_input` task (priority 2, 5 ms tick) — drains TCA8418 I²C FIFO events, samples Cardputer battery/charging state every 15 s (fed into the PS3 DS3 HID report), and renders the ST7789 dashboard at max **10 FPS**.

## Console Mode Switching

- Active USB mode (`DS3_USB_MODE_PS3 = 0` or `DS3_USB_MODE_XBOX360 = 1`) is persisted in NVS under namespace `"usb_cfg"`, key `"mode"`.
- Pressing **`Fn + M`** or calling `POST /api/mode` saves the new mode and restarts the ESP32-S3 after 300 ms for clean USB re-enumeration.

## Input Arbitration (Local Keyboard + Remote Controller)

- When a UDP or WebSocket frame was received within the last **500 ms** (`WEB_INPUT_TIMEOUT_US`):
  - **Digital buttons:** bitwise OR (`local.buttons | web.buttons`) — Cardputer keys and `G0` stay active alongside any remote controller.
  - **Analog sticks:** uses the remote controller unless a Cardputer stick key is actively deflected away from `0x80`.
  - **Analog triggers (`l2_analog`, `r2_analog`):** `max(local, web)`.
- On `0x55` UDP release, WebSocket close, or 500 ms silence, remote input reverts to neutral (with resting Sixaxis `accel_z = 399`) so no buttons can stick.

## Flash & Partition Layout

Cardputer-ADV has **8 MB SPI flash** (`partitions.csv`):

| Partition | Type | Offset | Size | Purpose |
|---|---|---|---|---|
| `nvs` | `data/nvs` | `0x9000` | 16 KB | Saved Wi-Fi credentials (`wifi_cfg`) & USB mode (`usb_cfg`) |
| `otadata` | `data/ota` | `0xD000` | 8 KB | OTA metadata |
| `phy_init` | `data/phy` | `0xF000` | 4 KB | Wi-Fi RF calibration |
| `factory` | `app/factory` | `0x10000` | 4 MB | Application firmware (~1.17 MB used, ~72% free; also M5Launcher-compatible `.bin`) |
