# PocketPad-ADV Android Companion (Kotlin)

Native Android companion app for **PocketPad-ADV** that connects over plain LAN WebSocket (`ws://<cardputer-ip>/ws`, `TCP_NODELAY = 1`) — no HTTPS overhead, no browser WebHID restrictions.

## Features

- **Full Gamepad Bridge (250 Hz):** DualSense, DualSense Edge, DualShock 4, Xbox, and standard Android controllers over Bluetooth or USB-C, with **8% radial deadzone + DS3 outer scaling**.
- **Native Controller Sixaxis Gyro (Android 12+ / API 31+):** Reads the paired **DualSense / DS4's own internal accelerometer & gyroscope** via `InputDevice.getSensorManager()` — with one-tap toggle to **Phone IMU** or **Off**.
- **DualSense Rumble Feedback (Android 12+):** Forwards console rumble via `InputDevice.getVibratorManager()`.
- **On-Screen `SELECT` / `PS (Guide)` / `START`:** Hold `PS / GUIDE` for the PS3 shutdown menu even when Android intercepts the hardware PS button.
- **Mode Switcher:** Toggle PocketPad-ADV between **PS3 DS3** and **Xbox 360** modes directly from the header.

## Building

Requires JDK 17+ and Android SDK (`platforms;android-35`, `build-tools;35.0.0`):

```bash
export ANDROID_HOME=/opt/android-sdk
gradle assembleDebug
# APK output: app/build/outputs/apk/debug/app-debug.apk
```
