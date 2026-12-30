# Architecture Overview

PocketPad-ADV is organized into focused single-responsibility ESP-IDF modules under `main/`, with strict dual-core isolation between networking and real-time USB controller reporting.

## Module Layout

```text
pocketpad-adv/
├── CMakeLists.txt            # project(pocketpad_adv)
├── partitions.csv            # 8 MB flash layout with 4 MB factory app partition
├── sdkconfig.defaults        # ESP32-S3, TinyUSB, Core 0/1 pinning, WPA3 Wi-Fi, HTTP WS
├── components/               # Git submodules (M5GFX, M5Unified, mooncake_log, libxsm3)
├── docs/
└── main/
    ├── main.cpp              # Boot sequence + 5 ms main scheduler loop
    ├── ds3_state.h           # Shared controller input, host status, USB mode & Wi-Fi types
    ├── ds3_usb.h / .c        # Mode dispatcher (PS3 / Xbox 360), DS3 HID, Core 1 TX task, merger
    ├── x360_usb.h / .c       # Xbox 360 XInput TinyUSB class driver + async libxsm3 auth worker
    ├── ds3_input.h / .cpp    # TCA8418 I2C keyboard matrix (n-key rollover) + G0 + Fn+M/W/H
    ├── ds3_wifi.h / .c       # NVS-backed AP provisioning + modern 2.4 GHz WPA3 STA (max TX)
    ├── ds3_web.h / .c        # HTTP setup portal + TCP_NODELAY binary WebSocket gamepad bridge
    ├── ds3_ui.h / .cpp       # 10 FPS 240x135 ST7789 offscreen sprite dashboard
    └── hal/
        ├── hal_config.h      # Cardputer-ADV pin assignments (HAL_PIN_KEYBOARD_INT = 11)
        └── adafruit_tca8418/ # TCA8418 I2C matrix driver
```

## Dual-Core Task Isolation

To eliminate intermittent Wi-Fi/USB stutters, networking and USB HID run on separate ESP32-S3 cores:

- **Core 0 — Network & Crypto Plane:**
  - `esp_wifi` (`CONFIG_ESP_WIFI_TASK_PINNED_TO_CORE_0=y`, max TX power `84`, `WIFI_PS_NONE`, `WIFI_BW_HT20`).
  - `lwIP` TCP/IP task (`CONFIG_LWIP_TCPIP_TASK_AFFINITY_CPU0=y`, `CONFIG_LWIP_IRAM_OPTIMIZATION=y`).
  - `esp_http_server` (`core_id = 0`, `task_priority = 8`, `TCP_NODELAY = 1` on `/ws`).
  - `x360_auth` worker task (priority 4) — runs `xsm3_do_challenge_init()` / `xsm3_do_challenge_verify()` asynchronously so USB interrupts are never blocked.
- **Core 1 — Real-Time USB Plane:**
  - TinyUSB device stack (`CONFIG_TINYUSB_TASK_AFFINITY_CPU1=y`, priority 6).
  - `ds3_usb_tx` task (priority 7) — wakes immediately via `xTaskNotifyGive()` when local or WebSocket input changes (with 1 ms busy retry and 4 ms / 250 Hz keepalive).
- **Main Loop (`app_main`, 5 ms tick):**
  - Drains all queued TCA8418 FIFO events for true multi-key rollover.
  - Renders the ST7789 dashboard at a maximum of **10 FPS** (100 ms floor, 1 s idle heartbeat, stick deltas quantized to ≥ 8 units, I²C battery level cached every 15 s) so SPI/I²C traffic stays out of the input path.

## Console Mode Switching

- Active USB mode (`DS3_USB_MODE_PS3 = 0` or `DS3_USB_MODE_XBOX360 = 1`) is persisted in NVS under namespace `"usb_cfg"`, key `"mode"`.
- Pressing **`Fn + M`** or calling `POST /api/mode` saves the new mode and restarts the ESP32-S3 after 300 ms so the host performs clean USB re-enumeration with the new VID/PID and descriptors.

## Input Arbitration (Local Keyboard + Web Controller)

- When a WebSocket frame was received within the last **500 ms** (`WEB_INPUT_TIMEOUT_US`):
  - **Digital buttons:** bitwise OR (`local.buttons | web.buttons`) — Cardputer keys and `G0` stay active alongside any web controller.
  - **Analog sticks:** uses the web controller unless a Cardputer stick key is actively deflected away from `0x80`.
  - **Analog triggers (`l2_analog`, `r2_analog`):** `max(local, web)`.
- On WebSocket close or 500 ms silence, web input reverts to neutral so no buttons can stick.

## Flash & Partition Layout

Cardputer-ADV has **8 MB SPI flash** (`partitions.csv`):

| Partition | Type | Offset | Size | Purpose |
|---|---|---|---|---|
| `nvs` | `data/nvs` | `0x9000` | 16 KB | Saved Wi-Fi credentials (`wifi_cfg`) & USB mode (`usb_cfg`) |
| `otadata` | `data/ota` | `0xD000` | 8 KB | OTA metadata |
| `phy_init` | `data/phy` | `0xF000` | 4 KB | Wi-Fi RF calibration |
| `factory` | `app/factory` | `0x10000` | 4 MB | Application firmware (~1.1 MB used, ~72% free) |
