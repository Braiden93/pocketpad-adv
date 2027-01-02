# PocketPad-ADV Desktop Companion (Linux & Windows)

Low-latency desktop companion for **PocketPad-ADV** supporting both **Linux** and **Windows**, with a lightweight **PyQt6 / PySide6 GUI**, **UDP `:5050` (WMM Voice QoS)** fast-path, **independent dual-motor rumble**, **Sixaxis gyro/accelerometer**, and **embedded first-time Wi-Fi setup** (no browser needed).

## Platform Support

- **Linux (`evdev` + kernel `hid-playstation`):**
  - Full DualSense, DualSense Edge, DualShock 4, Xbox, and 8BitDo support over USB or Bluetooth.
  - Native kernel Motion Sensors (`Sixaxis IMU`) + `FF_RUMBLE` dual-motor vibration.
  - Install: `sudo pacman -S python-evdev python-pyqt6` (Arch/CachyOS) or `pip install -r requirements.txt`.
- **Windows (Native XInput + optional DualSense/DS4 HID):**
  - **Zero-dependency XInput** (`xinput1_4.dll` via `ctypes`): Xbox controllers, DS4Windows, DualSenseX, 8BitDo (XInput) with 250 Hz input + dual-motor rumble out of the box.
  - **Optional direct DualSense / DS4 Sixaxis IMU:** `pip install hidapi` enables direct USB/Bluetooth DualSense & DS4 buttons, sticks, triggers, and live Sixaxis gyro without DS4Windows.
  - Install GUI: `pip install PyQt6` (or `PySide6`).

## Launch Desktop GUI (Recommended)

- **Linux:** `./launch_linux.sh` (or `python3 pocketpad_gui.py`)
- **Windows:** Double-click **`launch_windows.bat`** (or `python pocketpad_gui.py`)

Features:
- One-click **Connect / Disconnect** with saved IP and **UDP :5050 / WS :80** selector
- Live **dual-stick, trigger, rumble, Sixaxis IMU, Cardputer battery %, RTT, Hz, and P1–P4 LED** monitor
- Built-in **PS3 DS3 / Xbox 360** USB mode switcher
- Inline **Sixaxis Gyro**, **Rumble**, **Rumble Strength**, and **Stick Deadzone** controls
- Embedded **Wi-Fi Setup** dialog (scans 2.4 GHz networks via `192.168.4.1` or LAN IP and saves credentials)

## Headless CLI (`pocketpad_bridge.py`)

```bash
python3 pocketpad_bridge.py --list
python3 pocketpad_bridge.py 192.168.1.156                  # UDP :5050 (default)
python3 pocketpad_bridge.py 192.168.1.156 --transport ws   # WebSocket :80 fallback
python3 pocketpad_bridge.py 192.168.1.156 --rumble-scale 0.7
python3 pocketpad_bridge.py 192.168.1.156 --switch-mode x360
```
