# Architecture Overview

Cardputer-SixAxis is structured as a small set of single-responsibility ESP-IDF modules under `main/`, with clear ownership of each hardware peripheral.

## Module Layout

```text
Cardputer-SixAxis/
├── CMakeLists.txt
├── partitions.csv            # 8 MB flash layout with 4 MB factory app partition
├── sdkconfig.defaults        # ESP32-S3, TinyUSB HID, WPA3 Wi-Fi, HTTP WebSocket
├── components/               # Git submodules (M5GFX, M5Unified, mooncake_log)
├── docs/
└── main/
    ├── main.cpp              # Boot sequence + 5 ms main scheduler loop
    ├── ds3_state.h           # Shared DualShock 3 input, host, and Wi-Fi state types
    ├── ds3_usb.h / .c        # TinyUSB 054C:0268 HID device, 250 Hz TX task, input merger
    ├── ds3_input.h / .cpp    # TCA8418 I2C keyboard matrix (n-key rollover) + G0 button
    ├── ds3_wifi.h / .c       # NVS-backed AP provisioning + modern 2.4 GHz WPA3 STA
    ├── ds3_web.h / .c        # HTTP setup portal + binary WebSocket gamepad bridge
    ├── ds3_ui.h / .cpp       # 240x135 ST7789 offscreen sprite dashboard
    └── hal/
        ├── hal_config.h      # Cardputer-ADV pin assignments (HAL_PIN_KEYBOARD_INT = 11)
        └── adafruit_tca8418/ # TCA8418 I2C matrix driver
```

## Concurrency & Data Flow

1. **Main Task (`app_main`, 5 ms tick):**
   - Boots M5Unified (display, power, I²C), UI sprite canvas, TinyUSB DS3 device, TCA8418 keyboard matrix, Wi-Fi manager, and HTTP/WebSocket server.
   - Polls `ds3_input_update()` (draining all pending TCA8418 FIFO events for true multi-key rollover) and updates `ds3_ui_render(false)` (adaptive refresh capped at ~40 FPS, 4 Hz idle heartbeat).
2. **USB HID TX Task (`ds3_usb_tx`, CPU 0, priority 6, 4 ms / 250 Hz):**
   - Acquires a `portMUX_TYPE` spinlock, computes the merged effective controller state, builds the 48-byte DualShock 3 payload, and sends Report ID `0x01` (49 bytes on wire) via `tud_hid_report()`.
3. **HTTP / WebSocket Server (`esp_http_server`, port 80):**
   - Runs in its own FreeRTOS task (8 KB stack, LRU socket purging).
   - Incoming 10-byte WebSocket frames update `s_web_input` and timestamp `s_web_last_us` under spinlock.
4. **Wi-Fi Event Loop & One-Shot Switch Task:**
   - Handles STA connect/retry/fallback to AP setup mode.
   - When credentials are submitted via `POST /api/connect`, a short-lived task waits 800 ms so the HTTP JSON response flushes cleanly before closing the setup AP and switching to pure STA mode.

## Input Arbitration (Local Keyboard + Web Controller)

Both input sources can be used simultaneously without fighting each other:

- If a WebSocket frame was received within the last **500 ms** (`WEB_INPUT_TIMEOUT_US`):
  - **Digital buttons:** bitwise OR (`local.buttons | web.buttons`) — pressing `G0` or `Space` on the Cardputer always triggers the PS button even while a web controller is streaming.
  - **Analog sticks (`lx`, `ly`, `rx`, `ry`):** uses the web controller's axis unless a Cardputer stick key is actively deflected away from `0x80`.
  - **Analog triggers (`l2_analog`, `r2_analog`):** uses `max(local, web)`.
- If the WebSocket disconnects or goes silent for >500 ms, web input automatically times out and reverts to neutral so no buttons can ever stick.

## Flash & Partition Layout

Cardputer-ADV has **8 MB SPI flash** (`partitions.csv`):

| Partition | Type | Offset | Size | Purpose |
|---|---|---|---|---|
| `nvs` | `data/nvs` | `0x9000` | 16 KB | Saved Wi-Fi SSID & password (`wifi_cfg` namespace) |
| `otadata` | `data/ota` | `0xD000` | 8 KB | OTA metadata |
| `phy_init` | `data/phy` | `0xF000` | 4 KB | Wi-Fi RF calibration |
| `factory` | `app/factory` | `0x10000` | 4 MB | Application firmware (~1.0 MB used, ~75% free) |
