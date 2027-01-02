# PocketPad-ADV Android Companion (Kotlin)

Native Android companion app for **PocketPad-ADV** over plain LAN **UDP `:5050` (WMM Voice QoS)** or WebSocket `:80` — zero HTTPS overhead, no browser WebHID restrictions, and **embedded first-time Wi-Fi setup** right inside the app.

## Features

- **UDP `:5050` Fast-Path + WS `:80` Toggle:** Defaults to zero-head-of-line-blocking UDP (`IP_TOS = 0xC0`) with a one-tap **`UDP` / `WS`** toggle in the header.
- **Embedded First-Time Wi-Fi Setup:** Tap **`Wi-Fi`** in the header to scan 2.4 GHz networks via `192.168.4.1` (Setup AP) or your current LAN IP and save Wi-Fi credentials without opening a browser.
- **Full Gamepad Bridge (250 Hz):** DualSense, DualSense Edge, DualShock 4, Xbox, and standard Android controllers over Bluetooth or USB-C, with **8% radial deadzone + DS3 outer scaling**.
- **Native Controller Sixaxis Gyro (Android 12+ / API 31+):** Reads the paired **DualSense / DS4's internal accelerometer & gyroscope** via `InputDevice.getSensorManager()` (including separate Motion Sensors `InputDevice` scanning) — with one-tap toggle to **Phone IMU** or **Off**.
- **Independent Dual-Motor Rumble (Android 12+):** Drives both controller motors via `CombinedVibration.startParallel()` from async 60 Hz `0x44` pushes.
- **On-Screen `SELECT` / `PS (Guide)` / `START` & Mode Switcher:** Hold `PS / GUIDE` for the PS3 shutdown menu, and switch between **PS3 DS3** and **Xbox 360** directly from the header.

## Building

Requires JDK 17+ and Android SDK (`platforms;android-35`, `build-tools;35.0.0`):

```bash
export ANDROID_HOME=/opt/android-sdk
gradle assembleDebug
# APK output: app/build/outputs/apk/debug/app-debug.apk
```
