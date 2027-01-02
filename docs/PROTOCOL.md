# USB, UDP & WebSocket Protocol Reference

## 1. PS3 DualShock 3 / Sixaxis Mode (`054C:0268`)

Implemented in `main/ds3_usb.c`:

- **USB Identity:** `VID 0x054C`, `PID 0x0268`, `bcdUSB 0x0200`, `bcdDevice 0x0100`, Manufacturer `"Sony"`, Product `"PLAYSTATION(R)3 Controller"`, `iSerialNumber = 0`.
- **Configuration (`0x0029` / 41 B):** Single HID interface (`0x03/0x00/0x00`), `EP 0x81 IN` (64 B, 1 ms), `EP 0x02 OUT` (64 B, 1 ms), 500 mA.
- **HID Report Descriptor:** Verbatim 148-byte Sony Sixaxis descriptor.
- **EP0 Feature Handshake:**
  - `GET_REPORT (Feature)`:
    - `0x01`: Identification + `PLAIN_ZERO` calibration list (`03 00 01 02 00` at `0x25..0x29`).
    - `0xF2`: Device info + virtual BT MAC derived from ESP32-S3 eFuse with OUI `00:1B:DC`.
    - `0xF5`: Learned host BT MAC.
    - `0xEF` / `0xF8`: Serves **Page `0xA0` Sixaxis calibration EEPROM** (`0g = 512 / 0x0200`, `-1g = 399 / 0x018F` on X/Y/Z; gyro rest `512` / cal `0`) when `SET 0xEF` selects `buffer[6] == 0xA0`, or Page `0xB0` trim otherwise.
    - `0xF7`: Status block.
  - Uses `buffer[-1] = arr[0]` inside `tud_hid_get_report_cb()` to reproduce exact hardware wire byte 0 where TinyUSB otherwise prepends `report_id`.
  - `SET_REPORT (Feature)`: `0xEF` (stores selected page `buffer[6]`), `0xF5` (learns host MAC), `0xF4` (operational enable).
  - `SET_REPORT (Output 0x01)` & `EP 0x02 OUT`: decodes right/left rumble motors **with timed durations** (`p[1]`/`p[3]`: `0` = off, `0xFF` = continuous, `1..254` ≈ `N × 20 ms`, auto-expired in `ds3_usb_tx_task`) and Player LEDs (`p[9]`: `0x02`=P1, `0x04`=P2, `0x08`=P3, `0x10`=P4).
- **49-Byte Input Report (`Report ID 0x01`):**
  - 17 digital buttons (incl. PS button), 4 analog stick axes (`0x00..0xFF`, center `0x80`), 12 analog pressure bytes (`Up..Square`).
  - Live power/status bytes (`out[28..30]`): `0x02` (USB cable plugged), live Cardputer-ADV battery (`0xEE` charging over USB, `0xEF` full, or `0x01..0x05` bar levels), and live rumble active flag (`0x12` while rumbling, `0x10` idle).
  - Live 10-bit **big-endian** Sixaxis IMU (`out[40..47]`): `Accel X/Y/Z` (`113 counts/g`, flat face-up resting `X=512, Y=512, Z=399 (-1g)`) + `Gyro Yaw` (`~1.37 counts/(°/s)`, neutral `512`).

---

## 2. Xbox 360 Wired Mode (`045E:028E` + Retail XSM3 Auth)

Implemented in `main/x360_usb.c` with `components/libxsm3`:

- **USB Identity:** `VID 0x045E`, `PID 0x028E`, `bcdUSB 0x0200`, `bcdDevice 0x0114`, device class/subclass/protocol `FF/FF/FF`, Manufacturer `"Microsoft Corporation"`, Product `"Controller"`, 12-char hex serial derived from ESP32-S3 eFuse MAC.
- **Configuration (`153 B`, 4 vendor interfaces):**
  - **IF 0 (`FF/5D/01`):** Gamepad Control — `EP 0x81 IN` (32 B, 1 ms) and `EP 0x02 OUT` (32 B, 8 ms).
  - **IF 1 (`FF/5D/03`):** Audio; **IF 2 (`FF/5D/02`):** Plugin; **IF 3 (`FF/FD/13`):** XSM3 Security (string descriptor index `4`, 178-byte UTF-16LE via `__wrap_tud_descriptor_string_cb`).
- **Retail XSM3 Control Transfers:** `0x81` (29 B ID), `0x82` (34 B init challenge), `0x87` (22 B verify challenge), `0x86` (2 B status), `0x83` (46 B / 22 B response), `0x84` (0 B keepalive).
- **20-Byte XInput Report (`EP 0x81 IN`):** `[0..1]=0x00,0x14`, `[2..3]=buttons+Guide`, `[4..5]=LT/RT`, `[6..13]=LX/LY/RX/RY` (`int16_t` LE, Y inverted).
- **Output Packets (`EP 0x02 OUT`):** `0x00 0x08 0x00 <large> <small>` (rumble) and `0x01 0x03 <led>` (LED ring P1–P4), immediately waking `ds3_usb_tx_task` for async `0x44` push.

---

## 3. UDP Fast-Path (`UDP :5050`) & WebSocket (`/ws`) Binary Protocol

Both transports share the same compact binary layout. Native clients default to **UDP `:5050`** with `IP_TOS = 0xC0` (WMM Voice `AC_VO`) to eliminate TCP head-of-line blocking; `/ws` remains available over `TCP_NODELAY = 1` for browsers.

### Client → Device: Sequenced UDP Controller Frame (`0x54`, 12 or 20 bytes)

| Byte | Field | Description |
|---|---|---|
| `0` | Magic | `0x54` (`'T'`) |
| `1..2` | `seq` | `uint16_t` LE sequence number (stale out-of-order packets dropped via signed wraparound) |
| `3` | `btn0` | `Select/Back`, `L3/LS`, `R3/RS`, `Start`, `Up`, `Right`, `Down`, `Left` |
| `4` | `btn1` | `L2/LT`, `R2/RT`, `L1/LB`, `R1/RB`, `Tri/Y`, `Cir/B`, `Cross/A`, `Sqr/X` |
| `5` | `btn2` | Bit 0 = `PS / Xbox Guide` button |
| `6..9` | `lx, ly, rx, ry` | Stick axes (`0..255`, center `128`, 8% radial deadzone + DS3 outer scaling) |
| `10..11` | `l2, r2` | Analog triggers (`0..255`) |
| `12..19` | `ax, ay, az, gz` | *(Optional)* Sixaxis 10-bit IMU (`uint16_t` LE, `0..1023`, flat neutral `512, 512, 399, 512`) |

*(Unsequenced `0x53` 10/18-byte frames without the 2-byte `seq` field are accepted on both `/ws` and `UDP :5050`.)*

### Client → Device: Status Ping (`0x50`, 1 or 5 bytes) & Clean Disconnect (`0x55`, 1 byte)

- `[0x50]` (WS) or `[0x50, tok0..tok3]` (UDP): Immediately triggers a `0x44` reply (echoing the 4-byte token on UDP for exact RTT).
- `[0x55]` (UDP): Clean disconnect — immediately clears remote sticks/buttons without waiting for the 500 ms timeout.

### Device → Client: Async Status & Dual-Motor Rumble (`0x44`, 5 or 9 bytes)

Pushed immediately at up to **60 Hz** (with zero-delay stops) whenever USB status, Player LEDs, or either rumble motor changes:

| Byte | Field | Description |
|---|---|---|
| `0` | Magic | `0x44` (`'D'`) |
| `1` | Flags | Bit 0 = `1` if USB mounted & active |
| `2` | `player_leds` | Bits 0..3 = `P1`..`P4` |
| `3` | `rumble_large` | Large / left / strong rumble motor (`0..255`) |
| `4` | `rumble_small` | Small / right / weak rumble motor (`0..255`) |
| `5..8` | `ping_token` | *(Optional, UDP ping replies only)* Echoed 4-byte token from `0x50` |
