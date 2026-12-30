# USB HID & WebSocket Protocol Reference

## 1. Genuine Sony DualShock 3 / Sixaxis USB HID (`054C:0268`)

A real PlayStation 3 console (and Linux's `hid-sony` kernel driver) identifies a genuine DualShock 3 by its exact VID/PID, descriptors, and control-transfer feature handshake — not by parsing the HID report descriptor alone.

### USB Descriptors (`main/ds3_usb.c`)

- **Device Descriptor:**
  - `idVendor`: `0x054C` (Sony Corp.)
  - `idProduct`: `0x0268` (PLAYSTATION(R)3 Controller)
  - `bcdUSB`: `0x0200`, `bcdDevice`: `0x0100`
  - Manufacturer: `"Sony"` (`iManufacturer = 1`)
  - Product: `"PLAYSTATION(R)3 Controller"` (`iProduct = 2`)
  - Serial Number: none (`iSerialNumber = 0`)
- **Configuration Descriptor (`0x0029` / 41 bytes):**
  - 1 HID interface (`bInterfaceClass = 0x03`, `SubClass = 0`, `Protocol = 0`)
  - `EP 0x81 IN`: Interrupt, 64 bytes, 1 ms polling interval
  - `EP 0x02 OUT`: Interrupt, 64 bytes, 1 ms polling interval
  - `bMaxPower`: 500 mA (`0xFA`), Remote Wakeup enabled
- **HID Report Descriptor:** Verbatim 148-byte Sony Sixaxis / DualShock 3 descriptor declaring Input `0x01`, Output `0x01`, and Feature `0x01`/`0x02`/`0xEE`/`0xEF`.

### Control-Transfer Handshake (`EP0`)

- **`GET_REPORT (Feature)`:**
  - `0x01`: Controller calibration/status block (64 B).
  - `0xF2`: Device info + 6-byte controller Bluetooth MAC at bytes `[4..9]` (derived from the ESP32-S3's eFuse MAC with Sony OUI `00:1B:DC`). Required by both PS3 and Linux `hid-sony`.
  - `0xF5`: Host pairing MAC at bytes `[2..7]` (echoes whatever host MAC was learned via `SET_REPORT 0xF5`).
  - `0xEF` / `0xF8`: Calibration echo (byte `[7]` echoes byte `[6]` from the last `SET_REPORT 0xEF`).
  - `0xF7`: Status block.
  - **TinyUSB wire-format note:** TinyUSB pre-writes `report_id` at `buffer[-1]` and passes `buffer` pointing to byte 1 when `report_id != 0`. Because genuine Sixaxis feature reports do *not* always start with `report_id` on the wire (e.g. `GET 0xF5` starts with `0x01 0x00`, `GET 0xEF` starts with `0x00 0xEF`), `emit_feature()` overwrites `buffer[-1] = arr[0]` when `reqlen >= 2` to match genuine hardware byte-for-byte.
- **`SET_REPORT (Feature)`:**
  - `0xEF`: Stores `buffer[6]` for the `0xEF`/`0xF8` handshake.
  - `0xF5`: Stores host Bluetooth MAC from `buffer[2..7]`.
  - `0xF4`: Operational enable command (`0x42 0x0C 0x00 0x00`) — marks host enabled.
- **`SET_REPORT (Output 0x01)` & `EP 0x02 OUT`:**
  - Decodes right/small motor (`p[2]`), left/large motor (`p[4]`), and Player LED bitmask (`p[9]`: `0x02`=P1, `0x04`=P2, `0x08`=P3, `0x10`=P4).

### 49-Byte Input Report (`Report ID 0x01`)

`tud_hid_report(0x01, payload, 48)` sends `0x01` followed by 48 payload bytes (`payload[0..47]`, wire bytes `[1..48]`):

| Wire Byte | Payload Index | Content |
|---|---|---|
| `0` | *(prepended)* | Report ID `0x01` |
| `1` | `0` | Reserved (`0x00`) |
| `2` | `1` | Bits 0..7: `Select`, `L3`, `R3`, `Start`, `Up`, `Right`, `Down`, `Left` |
| `3` | `2` | Bits 0..7: `L2`, `R2`, `L1`, `R1`, `Triangle`, `Circle`, `Cross`, `Square` |
| `4` | `3` | Bit 0: **PS Button** (`0x01`) |
| `5` | `4` | Reserved (`0x00`) |
| `6..9` | `5..8` | Analog sticks: `LX`, `LY`, `RX`, `RY` (`0x00`..`0xFF`, center `0x80`) |
| `14..25` | `13..24` | 12 analog button pressures (`Up`, `Right`, `Down`, `Left`, `L2`, `R2`, `L1`, `R1`, `Tri`, `Cir`, `Cross`, `Sqr`) |
| `29..31` | `28..30` | Wired power/link state (`0x02` plugged, `0x05` full battery, `0x10` wired + rumble) |
| `41..48` | `40..47` | Sixaxis IMU (`Accel X/Z/Y`, `Gyro Z`), 10-bit little-endian neutral `511` (`0xFF 0x01`) |

---

## 2. WebSocket Binary Protocol (`/ws`)

To keep LAN latency around **1–2 ms** at up to **250 Hz**, the web UI exchanges compact binary frames instead of JSON.

### Client → Cardputer: Controller State (10 bytes)

| Byte | Field | Description |
|---|---|---|
| `0` | Magic | `0x53` (`'S'`) |
| `1` | `btn0` | `Select`, `L3`, `R3`, `Start`, `Up`, `Right`, `Down`, `Left` |
| `2` | `btn1` | `L2`, `R2`, `L1`, `R1`, `Triangle`, `Circle`, `Cross`, `Square` |
| `3` | `btn2` | Bit 0 = `PS` button |
| `4..7` | `lx, ly, rx, ry` | Stick axes (`0..255`, center `128`) |
| `8..9` | `l2, r2` | Analog trigger pressures (`0..255`) |

The browser sends a frame immediately on any state change, plus a 40 ms keepalive while connected.

### Client → Cardputer: Status Ping (1 byte)

- `[0x50]` (`'P'`) — sent once per second to request host status.

### Cardputer → Client: Host Status (4 bytes)

| Byte | Field | Description |
|---|---|---|
| `0` | Magic | `0x44` (`'D'`) |
| `1` | Flags | Bit 0 = `1` if USB mounted & not suspended |
| `2` | `player_leds` | Bits 0..3 = `P1`..`P4` |
| `3` | `rumble_large` | Left rumble motor magnitude (`0..255`) |
