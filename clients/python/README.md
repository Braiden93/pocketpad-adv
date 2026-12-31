# PocketPad-ADV Python Bridge (Linux)

Low-latency desktop companion script for Linux (`evdev` + kernel `hid-playstation` Motion Sensors). Streams DualSense / DualSense Edge / DualShock 4 / Xbox buttons, sticks (8% radial deadzone + DS3 outer scaling), triggers, **live Sixaxis gyro/accelerometer**, and **rumble** directly to PocketPad-ADV over plain LAN WebSocket (`TCP_NODELAY = 1`) — no browser flags or HTTPS needed.

## Requirements

- Python 3.10+
- `python-evdev` (already packaged on Arch/CachyOS as `python-evdev`, Debian/Ubuntu as `python3-evdev`, or `pip install evdev`)
- Zero other external packages (uses a built-in stdlib RFC 6455 binary WebSocket client).

## Usage

```bash
# List detected gamepads and Motion Sensors devices
python3 pocketpad_bridge.py --list

# Connect to your PocketPad-ADV LAN IP (auto-detects controller + DualSense/DS4 gyro)
python3 pocketpad_bridge.py 192.168.1.142

# Switch PocketPad-ADV USB mode remotely (ps3 or x360)
python3 pocketpad_bridge.py 192.168.1.142 --switch-mode x360
```

### Options

- `--deadzone 0.08` — radial stick deadzone (default `0.08`)
- `--no-square` — disable circular-to-DS3-square outer scaling
- `--no-gyro` — disable Sixaxis motion sensor forwarding
- `--rate 250` — max polling/send rate in Hz (default `250`)
- `--device /dev/input/eventX` / `--motion /dev/input/eventY` — pick devices manually
