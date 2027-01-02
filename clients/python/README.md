# PocketPad-ADV Python Companion (Linux Desktop GUI & CLI)

Low-latency Linux companion for **PocketPad-ADV** (`evdev` + kernel `hid-playstation` Motion Sensors + `FF_RUMBLE`). Streams DualSense / DualSense Edge / DualShock 4 / Xbox buttons, sticks (8% radial deadzone + DS3 outer scaling), triggers, **live Sixaxis gyro/accelerometer**, and **independent dual-motor rumble** over **UDP `:5050` (WMM Voice QoS)** or WebSocket `:80` — with **embedded first-time Wi-Fi setup** right inside the app.

## Requirements

- Python 3.10+
- `python-evdev` (Arch/CachyOS: `sudo pacman -S python-evdev`)
- For the Desktop GUI: `python-pyqt6` (or `PySide6`)

## Desktop GUI (Recommended — no CLI flags needed)

```bash
python3 pocketpad_gui.py
```

Features:
- One-click **Connect / Disconnect** with saved IP and **UDP :5050 / WS :80** selector
- Live **dual-stick, trigger, rumble, Sixaxis IMU, battery, and P1–P4 LED** monitor
- Built-in **PS3 DS3 / Xbox 360** USB mode switcher
- Inline **Sixaxis Gyro**, **Rumble**, **Rumble Strength**, and **Stick Deadzone** controls
- Embedded **Wi-Fi Setup** dialog (scans 2.4 GHz networks via `192.168.4.1` or LAN IP and saves credentials without opening a browser)

## Headless CLI (`pocketpad_bridge.py`)

```bash
python3 pocketpad_bridge.py --list
python3 pocketpad_bridge.py 192.168.1.156                  # UDP :5050 (default)
python3 pocketpad_bridge.py 192.168.1.156 --transport ws   # WebSocket :80 fallback
python3 pocketpad_bridge.py 192.168.1.156 --rumble-scale 0.7
python3 pocketpad_bridge.py 192.168.1.156 --switch-mode x360
```
