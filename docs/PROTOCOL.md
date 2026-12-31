# USB & WebSocket Protocol Reference

## 1. PS3 DualShock 3 / Sixaxis Mode (`054C:0268`)

Implemented in `main/ds3_usb.c`:

- **USB Identity:** `VID 0x054C`, `PID 0x0268`, `bcdUSB 0x0200`, `bcdDevice 0x0100`, Manufacturer `"Sony"`, Product `"PLAYSTATION(R)3 Controller"`, `iSerialNumber = 0`.
- **Configuration (`0x0029` / 41 B):** Single HID interface (`0x03/0x00/0x00`), `EP 0x81 IN` (64 B, 1 ms), `EP 0x02 OUT` (64 B, 1 ms), 500 mA.
- **HID Report Descriptor:** Verbatim 148-byte Sony Sixaxis descriptor.
- **EP0 Feature Handshake:**
  - `GET_REPORT (Feature)`: `0x01` (calibration), `0xF2` (device info + virtual BT MAC derived from ESP32-S3 eFuse with OUI `00:1B:DC`), `0xF5` (learned host MAC), `0xEF` / `0xF8` (echoes byte `[6]` from last `SET 0xEF`), `0xF7`.
  - Uses `buffer[-1] = arr[0]` inside `tud_hid_get_report_cb()` to match genuine Sixaxis wire byte 0 where TinyUSB otherwise force-prepends `report_id`.
  - `SET_REPORT (Feature)`: `0xEF` (stores echo byte), `0xF5` (learns host MAC), `0xF4` (operational enable).
  - `SET_REPORT (Output 0x01)` & `EP 0x02 OUT`: decodes right/left rumble motors and Player LEDs (`p[9]`: `0x02`=P1, `0x04`=P2, `0x08`=P3, `0x10`=P4).
- **49-Byte Input Report (`Report ID 0x01`):** 17 digital buttons (incl. PS button), 4 analog stick axes (`0x00`..`0xFF`, center `0x80`), 12 analog pressure bytes (`Up..Square`), wired/full-battery status (`0x02/0x05/0x10`), and live 10-bit **big-endian** Sixaxis IMU (`Accel X/Y/Z` at `113/g` + `Gyro Yaw` at `~1.37/dps`, neutral `512 = 0x0200`).

---

## 2. Xbox 360 Wired Mode (`045E:028E` + Retail XSM3 Auth)

Implemented in `main/x360_usb.c` with `components/libxsm3`:

- **USB Identity:** `VID 0x045E`, `PID 0x028E`, `bcdUSB 0x0200`, `bcdDevice 0x0114`, device class/subclass/protocol `FF/FF/FF`, Manufacturer `"Microsoft Corporation"`, Product `"Controller"`, 12-char hex serial derived from ESP32-S3 eFuse MAC.
- **Configuration (`153 B`, 4 vendor interfaces):**
  - **IF 0 (`FF/5D/01`):** Gamepad Control — `EP 0x81 IN` (32 B, 1 ms) and `EP 0x02 OUT` (32 B, 8 ms).
  - **IF 1 (`FF/5D/03`):** Audio (claimed in descriptor; accessory endpoints not opened on ESP32-S3).
  - **IF 2 (`FF/5D/02`):** Plugin (claimed in descriptor; accessory endpoint not opened on ESP32-S3).
  - **IF 3 (`FF/FD/13`):** XSM3 Security (EP0 vendor control only, string descriptor index `4`).
- **XSM3 Security String (Index 4):** Linker-wrapped `__wrap_tud_descriptor_string_cb()` returns the full **178-byte** UTF-16LE descriptor (`"Xbox Security Method 3, Version 1.00, © 2005 Microsoft Corporation. All rights reserved."`), bypassing `esp_tinyusb`'s 32-char buffer limit.
- **Retail XSM3 Control Transfers (`wIndex = 3`, `0x0103`, or device `0`):**
  - `0x81` (IN, 29 B): Returns Microsoft controller identification block (with matching serial + XOR checksum).
  - `0x82` (OUT, 34 B): Queues challenge init on async Core 0 `x360_auth` worker (`xsm3_do_challenge_init`).
  - `0x87` (OUT, 22 B): Queues challenge verify on async worker (`xsm3_do_challenge_verify`).
  - `0x86` (IN, 2 B): Returns `[1, 0]` while computing, `[2, 0]` when response is ready.
  - `0x83` (IN, 46 B init / 22 B verify): Returns completed challenge response.
  - `0x84` (OUT/IN, 0 B): Keepalive ACK.
- **20-Byte XInput Report (`EP 0x81 IN`):**
  - `[0..1]` = `0x00, 0x14`
  - `[2]` = D-Pad Up/Down/Left/Right, Start, Back, LS, RS
  - `[3]` = LB, RB, **Guide**, 0, A, B, X, Y
  - `[4..5]` = Left Trigger, Right Trigger (`0..255`)
  - `[6..13]` = LX, LY *(inverted)*, RX, RY *(inverted)* (`int16_t` LE)
- **Output Packets (`EP 0x02 OUT`):** `0x00 0x08` (large/small rumble) and `0x01 0x03` (LED ring P1–P4).

---

## 3. WebSocket Binary Protocol (`/ws`)

Runs over `TCP_NODELAY = 1` for ~1–2 ms LAN latency at up to 250 Hz:

### Client → Device: Controller State (10 or 18 bytes)

| Byte | Field | Description |
|---|---|---|
| `0` | Magic | `0x53` (`'S'`) |
| `1` | `btn0` | `Select/Back`, `L3/LS`, `R3/RS`, `Start`, `Up`, `Right`, `Down`, `Left` |
| `2` | `btn1` | `L2/LT`, `R2/RT`, `L1/LB`, `R1/RB`, `Tri/Y`, `Cir/B`, `Cross/A`, `Sqr/X` |
| `3` | `btn2` | Bit 0 = `PS / Xbox Guide` button |
| `4..7` | `lx, ly, rx, ry` | Stick axes (`0..255`, center `128`, 8% radial deadzone + DS3 outer scaling) |
| `8..9` | `l2, r2` | Analog triggers (`0..255`) |
| `10..17` | `ax, ay, az, gz` | *(Optional)* Sixaxis 10-bit IMU (`uint16_t` LE, `0..1023`, neutral `512`; packed big-endian into DS3 report bytes `41..48`) |

### Client → Device: Status Ping (1 byte)

- `[0x50]` (`'P'`) — sent once per second to measure live RTT and refresh host status.

### Device → Client: Host Status (4 bytes)

| Byte | Field | Description |
|---|---|---|
| `0` | Magic | `0x44` (`'D'`) |
| `1` | Flags | Bit 0 = `1` if USB mounted & active |
| `2` | `player_leds` | Bits 0..3 = `P1`..`P4` |
| `3` | `rumble_large` | Large rumble motor (`0..255`) |
