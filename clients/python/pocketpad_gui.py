#!/usr/bin/env python3
"""
PocketPad-ADV Desktop Companion GUI (Lightweight PyQt6 / PySide6)

Zero-CLI desktop interface for streaming Linux evdev controllers (DualSense,
DualShock 4, Xbox, etc.) + Sixaxis IMU + dual-motor rumble to PocketPad-ADV
over UDP :5050 (WMM Voice) or WebSocket :80, with embedded first-time Wi-Fi
provisioning so users never need to open a browser.
"""

from __future__ import annotations

import json
import os
import select
import struct
import sys
import threading
import time
import urllib.error
import urllib.request
from pathlib import Path
from typing import Any

# Support both PySide6 and PyQt6 seamlessly (CachyOS/Arch ships PyQt6 natively)
try:
    from PySide6.QtCore import QObject, QPointF, QRectF, Qt, QTimer, Signal
    from PySide6.QtGui import QBrush, QColor, QFont, QPainter, QPen
    from PySide6.QtWidgets import (
        QAbstractItemView,
        QApplication,
        QCheckBox,
        QComboBox,
        QDialog,
        QFrame,
        QHBoxLayout,
        QHeaderView,
        QLabel,
        QLineEdit,
        QMainWindow,
        QPushButton,
        QSlider,
        QTableWidget,
        QTableWidgetItem,
        QVBoxLayout,
        QWidget,
    )
    QT_LIB = "PySide6"
except ImportError:
    from PyQt6.QtCore import QObject, QPointF, QRectF, Qt, QTimer, pyqtSignal as Signal
    from PyQt6.QtGui import QBrush, QColor, QFont, QPainter, QPen
    from PyQt6.QtWidgets import (
        QAbstractItemView,
        QApplication,
        QCheckBox,
        QComboBox,
        QDialog,
        QFrame,
        QHBoxLayout,
        QHeaderView,
        QLabel,
        QLineEdit,
        QMainWindow,
        QPushButton,
        QSlider,
        QTableWidget,
        QTableWidgetItem,
        QVBoxLayout,
        QWidget,
    )
    QT_LIB = "PyQt6"

IS_WINDOWS = sys.platform == "win32"
if not IS_WINDOWS:
    import evdev
else:
    evdev = None  # type: ignore[assignment]

# Import core protocol & evdev engine from pocketpad_bridge.py in the same folder
SCRIPT_DIR = Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from pocketpad_bridge import (  # noqa: E402
    ControllerState,
    IMU_NEUTRAL,
    IMU_Z_FLAT,
    RawUdpClient,
    RawWebSocket,
    discover_devices,
    match_motion_device,
    switch_mode,
)

SETTINGS_PATH = Path.home() / ".config" / "pocketpad-adv" / "settings.json"
ASSETS_DIR = SCRIPT_DIR / "assets"


def load_settings() -> dict[str, Any]:
    defaults = {
        "host": "192.168.1.156",
        "transport": "udp",
        "gyro_enabled": True,
        "rumble_enabled": True,
        "rumble_scale": 100,
        "deadzone": 8,
    }
    try:
        if SETTINGS_PATH.exists():
            data = json.loads(SETTINGS_PATH.read_text(encoding="utf-8"))
            if isinstance(data, dict):
                defaults.update(data)
    except Exception:
        pass
    return defaults


def save_settings(cfg: dict[str, Any]) -> None:
    try:
        SETTINGS_PATH.parent.mkdir(parents=True, exist_ok=True)
        SETTINGS_PATH.write_text(json.dumps(cfg, indent=2), encoding="utf-8")
    except Exception:
        pass


def fetch_device_status(host: str, port: int = 80, timeout: float = 2.0) -> dict[str, Any] | None:
    url = f"http://{host}:{port}/api/status"
    try:
        with urllib.request.urlopen(url, timeout=timeout) as resp:
            return json.loads(resp.read().decode("utf-8", errors="replace"))
    except Exception:
        return None


def scan_device_wifi(host: str, port: int = 80, timeout: float = 8.0) -> list[dict[str, Any]]:
    url = f"http://{host}:{port}/api/scan"
    with urllib.request.urlopen(url, timeout=timeout) as resp:
        data = json.loads(resp.read().decode("utf-8", errors="replace"))
        return data if isinstance(data, list) else []


def connect_device_wifi(host: str, ssid: str, password: str, port: int = 80, timeout: float = 4.0) -> bool:
    url = f"http://{host}:{port}/api/connect"
    body = json.dumps({"ssid": ssid, "pass": password}).encode("utf-8")
    req = urllib.request.Request(
        url, data=body, headers={"Content-Type": "application/json"}, method="POST"
    )
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return 200 <= resp.status < 300


def build_stylesheet() -> str:
    chev = (ASSETS_DIR / "chevron_down.svg").as_posix()
    chk = (ASSETS_DIR / "check.svg").as_posix()
    return f"""
    QMainWindow, QDialog, QWidget {{
        background-color: #090D1A;
        color: #E2E8F0;
        font-family: "Inter", "Noto Sans", "Segoe UI", sans-serif;
        font-size: 13px;
    }}
    QFrame#Card {{
        background-color: #111827;
        border: 1px solid #1E293B;
        border-radius: 12px;
    }}
    QLabel#Title {{
        color: #38BDF8;
        font-size: 18px;
        font-weight: 700;
        background: transparent;
    }}
    QLabel#Subtitle {{
        color: #64748B;
        font-size: 11px;
        background: transparent;
    }}
    QLabel#SectionLabel {{
        color: #94A3B8;
        font-size: 11px;
        font-weight: 600;
        letter-spacing: 0.5px;
        background: transparent;
    }}
    QLabel#Muted {{
        color: #94A3B8;
        font-size: 12px;
        background: transparent;
    }}
    QLabel#Mono {{
        color: #94A3B8;
        font-family: "JetBrains Mono", "Fira Code", monospace;
        font-size: 11px;
        background: transparent;
    }}
    QLabel[pill="idle"] {{
        background-color: #1E293B;
        color: #94A3B8;
        border: 1px solid #334155;
        border-radius: 6px;
        padding: 3px 8px;
        font-size: 11px;
        font-weight: 600;
    }}
    QLabel[pill="ok"] {{
        background-color: #064E3B;
        color: #6EE7B7;
        border: 1px solid #059669;
        border-radius: 6px;
        padding: 3px 8px;
        font-size: 11px;
        font-weight: 600;
    }}
    QLabel[pill="warn"] {{
        background-color: #451A03;
        color: #FCD34D;
        border: 1px solid #B45309;
        border-radius: 6px;
        padding: 3px 8px;
        font-size: 11px;
        font-weight: 600;
    }}
    QLabel[led="off"] {{
        background-color: #1E293B;
        color: #64748B;
        border: 1px solid #334155;
        border-radius: 4px;
        font-size: 10px;
        font-weight: 700;
    }}
    QLabel[led="on"] {{
        background-color: #DC2626;
        color: #FFFFFF;
        border: 1px solid #F87171;
        border-radius: 4px;
        font-size: 10px;
        font-weight: 700;
    }}
    QLineEdit {{
        background-color: #0B1020;
        color: #F8FAFC;
        border: 1px solid #334155;
        border-radius: 8px;
        padding: 6px 10px;
        selection-background-color: #2563EB;
    }}
    QLineEdit:focus {{
        border: 1px solid #38BDF8;
    }}
    QComboBox {{
        background-color: #0B1020;
        color: #F8FAFC;
        border: 1px solid #334155;
        border-radius: 8px;
        padding: 6px 22px 6px 10px;
    }}
    QComboBox:hover {{
        border: 1px solid #475569;
    }}
    QComboBox::drop-down {{
        subcontrol-origin: padding;
        subcontrol-position: top right;
        width: 20px;
        border: none;
    }}
    QComboBox::down-arrow {{
        image: url({chev});
        width: 12px;
        height: 12px;
    }}
    QComboBox QAbstractItemView {{
        background-color: #0F172A;
        color: #E2E8F0;
        border: 1px solid #334155;
        selection-background-color: #1D4ED8;
        outline: 0;
    }}
    QPushButton {{
        background-color: #1E293B;
        color: #E2E8F0;
        border: 1px solid #334155;
        border-radius: 8px;
        padding: 6px 12px;
        font-weight: 600;
    }}
    QPushButton:hover {{
        background-color: #273549;
        border-color: #475569;
    }}
    QPushButton:pressed {{
        background-color: #0F172A;
    }}
    QPushButton:disabled {{
        color: #475569;
        background-color: #111827;
        border-color: #1E293B;
    }}
    QPushButton#Primary {{
        background-color: #2563EB;
        color: #FFFFFF;
        border: 1px solid #3B82F6;
    }}
    QPushButton#Primary:hover {{
        background-color: #1D4ED8;
    }}
    QPushButton#Danger {{
        background-color: #991B1B;
        color: #FEE2E2;
        border: 1px solid #DC2626;
    }}
    QPushButton#Danger:hover {{
        background-color: #B91C1C;
    }}
    QPushButton#Teal {{
        background-color: #0F766E;
        color: #CCFBF1;
        border: 1px solid #14B8A6;
    }}
    QPushButton#Teal:hover {{
        background-color: #115E59;
    }}
    QCheckBox {{
        spacing: 6px;
        color: #CBD5E1;
        background: transparent;
    }}
    QCheckBox::indicator {{
        width: 16px;
        height: 16px;
        border-radius: 4px;
        border: 1px solid #475569;
        background-color: #0B1020;
    }}
    QCheckBox::indicator:checked {{
        background-color: #38BDF8;
        border: 1px solid #38BDF8;
        image: url({chk});
    }}
    QSlider {{
        background: transparent;
        min-height: 22px;
    }}
    QSlider::groove:horizontal {{
        height: 4px;
        margin: 0 6px;
        background: #1E293B;
        border-radius: 2px;
    }}
    QSlider::sub-page:horizontal {{
        background: #38BDF8;
        border-radius: 2px;
    }}
    QSlider::handle:horizontal {{
        background: #F8FAFC;
        border: 2px solid #38BDF8;
        width: 12px;
        height: 12px;
        margin: -6px -6px;
        border-radius: 8px;
    }}
    QTableWidget, QAbstractScrollArea {{
        background-color: #0B1020;
        alternate-background-color: #0F172A;
        color: #E2E8F0;
        border: 1px solid #1E293B;
        border-radius: 8px;
        gridline-color: transparent;
        selection-background-color: #1E3A8A;
        selection-color: #FFFFFF;
    }}
    QTableWidget::item {{
        padding: 4px 8px;
    }}
    QHeaderView, QHeaderView::section, QTableCornerButton::section {{
        background-color: #111827;
        color: #94A3B8;
        border: none;
        border-bottom: 1px solid #1E293B;
        padding: 4px 8px;
        font-size: 11px;
        font-weight: 600;
    }}
    """


class TelemetryCanvas(QWidget):
    """Compact custom-painted dual-stick, trigger, and dual-motor rumble visualizer."""

    def __init__(self, parent: QWidget | None = None):
        super().__init__(parent)
        self.setFixedHeight(96)
        self.setAttribute(Qt.WidgetAttribute.WA_TranslucentBackground)
        self.lx = 128
        self.ly = 128
        self.rx = 128
        self.ry = 128
        self.l2 = 0
        self.r2 = 0
        self.rumble_l = 0
        self.rumble_s = 0

    def update_state(
        self, lx: int, ly: int, rx: int, ry: int, l2: int, r2: int, rl: int, rs: int
    ) -> None:
        if (
            self.lx == lx
            and self.ly == ly
            and self.rx == rx
            and self.ry == ry
            and self.l2 == l2
            and self.r2 == r2
            and self.rumble_l == rl
            and self.rumble_s == rs
        ):
            return
        self.lx, self.ly, self.rx, self.ry = lx, ly, rx, ry
        self.l2, self.r2 = l2, r2
        self.rumble_l, self.rumble_s = rl, rs
        self.update()

    def paintEvent(self, _event) -> None:
        p = QPainter(self)
        p.setRenderHint(QPainter.RenderHint.Antialiasing)

        w = self.width()
        h = self.height()
        p.setPen(QPen(QColor("#1E293B"), 1))
        p.setBrush(QBrush(QColor("#0B1020")))
        p.drawRoundedRect(QRectF(0.5, 0.5, w - 1, h - 1), 8, 8)

        # Left & Right Sticks (labels sit cleanly below the circles)
        self._draw_stick(p, 52, 39, 25, self.lx, self.ly, "L")
        self._draw_stick(p, 134, 39, 25, self.rx, self.ry, "R")

        # Triggers & Rumble bars on the right half
        bx = 204
        bw = max(80, w - bx - 16)
        self._draw_bar(p, bx, 14, bw, 11, self.l2 / 255.0, "L2", QColor("#F59E0B"))
        self._draw_bar(p, bx, 33, bw, 11, self.r2 / 255.0, "R2", QColor("#F59E0B"))
        self._draw_bar(p, bx, 52, bw, 11, self.rumble_l / 255.0, "RL", QColor("#EC4899"))
        self._draw_bar(p, bx, 71, bw, 11, self.rumble_s / 255.0, "RS", QColor("#A855F7"))

    def _draw_stick(
        self, p: QPainter, cx: float, cy: float, r: float, ax: int, ay: int, label: str
    ) -> None:
        p.setPen(QPen(QColor("#334155"), 1.5))
        p.setBrush(QBrush(QColor("#111827")))
        p.drawEllipse(QPointF(cx, cy), r, r)

        # Crosshair
        p.setPen(QPen(QColor("#1E293B"), 1))
        p.drawLine(QPointF(cx - r + 4, cy), QPointF(cx + r - 4, cy))
        p.drawLine(QPointF(cx, cy - r + 4), QPointF(cx, cy + r - 4))

        dx = ((ax - 128) / 128.0) * (r - 6)
        dy = ((ay - 128) / 128.0) * (r - 6)
        active = abs(ax - 128) > 3 or abs(ay - 128) > 3
        p.setPen(Qt.PenStyle.NoPen)
        p.setBrush(QBrush(QColor("#38BDF8" if active else "#64748B")))
        p.drawEllipse(QPointF(cx + dx, cy + dy), 5.5, 5.5)

        p.setPen(QColor("#94A3B8"))
        font = QFont("Inter", 8)
        font.setBold(True)
        p.setFont(font)
        p.drawText(QRectF(cx - 12, cy + r + 3, 24, 14), Qt.AlignmentFlag.AlignCenter, label)

    def _draw_bar(
        self,
        p: QPainter,
        x: int,
        y: int,
        w: int,
        h: int,
        frac: float,
        label: str,
        color: QColor,
    ) -> None:
        p.setPen(QColor("#94A3B8"))
        font = QFont("JetBrains Mono", 8)
        font.setBold(True)
        p.setFont(font)
        p.drawText(QRectF(x - 24, y - 1, 20, h + 2), Qt.AlignmentFlag.AlignRight | Qt.AlignmentFlag.AlignVCenter, label)

        p.setPen(Qt.PenStyle.NoPen)
        p.setBrush(QBrush(QColor("#1E293B")))
        p.drawRoundedRect(QRectF(x, y, w, h), 4, 4)

        fw = max(0.0, min(1.0, frac)) * w
        if fw >= 2.0:
            p.setBrush(QBrush(color))
            p.drawRoundedRect(QRectF(x, y, fw, h), 4, 4)


class BridgeSignals(QObject):
    status_changed = Signal(str, bool, int, bool, int, int)  # text, ok, rtt, usb_ok, leds, hz
    telemetry_changed = Signal(int, int, int, int, int, int, int, int, int, int, int, int, bool)
    error_occurred = Signal(str)


class BridgeWorker:
    """Runs the 250 Hz evdev + UDP/WS bridge in background threads without touching Qt widgets."""

    def __init__(self, signals: BridgeSignals):
        self.signals = signals
        self._stop = threading.Event()
        self._thread: threading.Thread | None = None
        self._in_thread: threading.Thread | None = None
        self.state: ControllerState | None = None

        self.host = "192.168.1.156"
        self.use_udp = True
        self.gp_path = ""
        self.motion_path: str | None = None
        self.gyro_enabled = True
        self.rumble_scale = 1.0
        self.deadzone = 0.08

    @property
    def is_running(self) -> bool:
        return self._thread is not None and self._thread.is_alive()

    def update_live_options(self, gyro_enabled: bool, rumble_scale: float, deadzone: float) -> None:
        self.gyro_enabled = gyro_enabled
        self.rumble_scale = rumble_scale
        self.deadzone = deadzone
        st = self.state
        if st is not None:
            st.deadzone = deadzone
            st.rumble_scale = rumble_scale
            if rumble_scale <= 0.0:
                st.set_rumble(0, 0)
            if not gyro_enabled:
                with st.lock:
                    st.accel_x = IMU_NEUTRAL
                    st.accel_y = IMU_NEUTRAL
                    st.accel_z = IMU_Z_FLAT
                    st.gyro_z = IMU_NEUTRAL
                    st.imu_active = False

    def start(
        self,
        host: str,
        use_udp: bool,
        gp_path: str,
        motion_path: str | None,
        gyro_enabled: bool,
        rumble_scale: float,
        deadzone: float,
    ) -> None:
        self.stop()
        self.host = host
        self.use_udp = use_udp
        self.gp_path = gp_path
        self.motion_path = motion_path
        self.gyro_enabled = gyro_enabled
        self.rumble_scale = rumble_scale
        self.deadzone = deadzone
        self._stop.clear()
        self._thread = threading.Thread(target=self._run, name="PocketPad-Bridge", daemon=True)
        self._thread.start()

    def stop(self) -> None:
        self._stop.set()
        if self._thread is not None and self._thread.is_alive():
            self._thread.join(timeout=1.5)
        self._thread = None
        self._in_thread = None
        self.state = None

    def _run(self) -> None:
        gp = None
        motion = None
        if IS_WINDOWS:
            from win_input import WinControllerState, discover_windows_devices

            win_devs = discover_windows_devices()
            chosen = next((d for d in win_devs if d.path == self.gp_path), None)
            if chosen is None:
                self.signals.error_occurred.emit("Selected Windows controller is no longer connected.")
                return
            try:
                state = WinControllerState(
                    chosen,
                    deadzone=self.deadzone,
                    square_scale=True,
                    rumble_scale=self.rumble_scale,
                )
            except Exception as exc:
                self.signals.error_occurred.emit(f"Cannot open controller: {exc}")
                return
            self.state = state

            def input_loop() -> None:
                while not self._stop.is_set():
                    try:
                        state.poll_input()
                    except OSError:
                        self.signals.error_occurred.emit("Controller disconnected")
                        self._stop.set()
                        return
                    time.sleep(0.004)
        else:
            try:
                gp = evdev.InputDevice(self.gp_path)
                motion = evdev.InputDevice(self.motion_path) if self.motion_path else None
            except OSError as exc:
                self.signals.error_occurred.emit(f"Cannot open gamepad: {exc}")
                return

            state = ControllerState(
                gp,
                motion,
                deadzone=self.deadzone,
                square_scale=True,
                rumble_scale=self.rumble_scale,
            )
            self.state = state

            def input_loop() -> None:
                fds = {gp.fd: gp}
                if motion is not None:
                    fds[motion.fd] = motion
                while not self._stop.is_set():
                    try:
                        r, _, _ = select.select(list(fds.keys()), [], [], 0.05)
                    except (OSError, ValueError):
                        break
                    for fd in r:
                        dev = fds[fd]
                        try:
                            for ev in dev.read():
                                if dev is gp:
                                    state.handle_gamepad_event(ev)
                                elif self.gyro_enabled:
                                    state.handle_motion_event(ev)
                        except OSError:
                            self.signals.error_occurred.emit("Controller disconnected")
                            self._stop.set()
                            return

        self._in_thread = threading.Thread(target=input_loop, name="PocketPad-Evdev", daemon=True)
        self._in_thread.start()

        proto = "UDP" if self.use_udp else "WS"
        client: RawUdpClient | RawWebSocket = (
            RawUdpClient(self.host, 5050) if self.use_udp else RawWebSocket(self.host, 80)
        )
        period = 1.0 / 250.0
        last_body = b""
        last_sent = 0.0
        last_ping = 0.0
        last_ui = 0.0
        ping_sent = 0.0
        ping_token = 0
        udp_seq = 0
        rtt_ms = -1
        usb_ok = False
        leds = 0
        cur_rl = 0
        cur_rs = 0
        tx_count = 0
        hz_time = time.monotonic()

        try:
            while not self._stop.is_set():
                try:
                    self.signals.status_changed.emit(f"{proto}: Connecting...", False, -1, False, 0, 0)
                    client.connect()
                    self.signals.status_changed.emit(f"{proto}: Active", True, rtt_ms, usb_ok, leds, 0)
                    last_body = b""
                    while not self._stop.is_set():
                        now = time.monotonic()
                        pkt, body, lx, ly, rx, ry = state.build_packet(udp_seq if self.use_udp else None)
                        if body != last_body or (now - last_sent) >= 0.04:
                            client.send_binary(pkt)
                            if self.use_udp:
                                udp_seq = (udp_seq + 1) & 0xFFFF
                            last_body = body
                            last_sent = now
                            tx_count += 1

                        if (now - last_ping) >= 1.0:
                            ping_token = (ping_token + 1) & 0xFFFFFFFF
                            ping_sent = now
                            last_ping = now
                            if self.use_udp:
                                client.send_binary(struct.pack("<BI", 0x50, ping_token))
                            else:
                                client.send_binary(b"\x50")

                        latest_rumble: tuple[int, int] | None = None
                        for frame in client.poll_frames():
                            if len(frame) >= 4 and frame[0] == 0x44:
                                if self.use_udp and len(frame) >= 9:
                                    tok = struct.unpack("<I", frame[5:9])[0]
                                    if tok == ping_token and ping_sent > 0:
                                        rtt_ms = int(round((time.monotonic() - ping_sent) * 1000))
                                        ping_sent = 0.0
                                elif not self.use_udp and ping_sent > 0:
                                    rtt_ms = int(round((time.monotonic() - ping_sent) * 1000))
                                    ping_sent = 0.0
                                usb_ok = (frame[1] & 1) != 0
                                leds = frame[2]
                                cur_rl = frame[3]
                                cur_rs = frame[4] if len(frame) >= 5 else 0
                                latest_rumble = (cur_rl, cur_rs)

                        if latest_rumble is not None:
                            state.set_rumble(latest_rumble[0], latest_rumble[1])
                        elif state._last_rumble != (0, 0):
                            state.set_rumble(state._last_rumble[0], state._last_rumble[1])

                        if (now - last_ui) >= 0.05:
                            l2 = body[7]
                            r2 = body[8]
                            self.signals.telemetry_changed.emit(
                                lx,
                                ly,
                                rx,
                                ry,
                                l2,
                                r2,
                                cur_rl,
                                cur_rs,
                                state.accel_x,
                                state.accel_y,
                                state.accel_z,
                                state.gyro_z,
                                state.imu_active and self.gyro_enabled,
                            )
                            last_ui = now

                        if (now - hz_time) >= 1.0:
                            label = f"{proto}: {rtt_ms} ms" if rtt_ms >= 0 else f"{proto}: Active"
                            self.signals.status_changed.emit(label, True, rtt_ms, usb_ok, leds, tx_count)
                            tx_count = 0
                            hz_time = now

                        time.sleep(period)
                except (OSError, ConnectionError) as exc:
                    state.set_rumble(0, 0)
                    client.close()
                    if not self._stop.is_set():
                        self.signals.status_changed.emit(f"{proto}: Reconnecting...", False, -1, False, 0, 0)
                        time.sleep(1.0)
        finally:
            state.set_rumble(0, 0)
            client.close()
            if hasattr(state, "close"):
                try:
                    state.close()
                except Exception:
                    pass
            if gp is not None:
                try:
                    gp.close()
                except Exception:
                    pass
            if motion is not None:
                try:
                    motion.close()
                except Exception:
                    pass


class WifiSetupSignals(QObject):
    scan_done = Signal(list, str)  # networks, error
    connect_done = Signal(bool, str)


class WifiSetupDialog(QDialog):
    """Embedded first-time Wi-Fi provisioning dialog (no browser needed)."""

    def __init__(self, current_host: str, parent: QWidget | None = None):
        super().__init__(parent)
        self.setWindowTitle("PocketPad-ADV Wi-Fi Setup")
        self.setMinimumSize(460, 440)
        self.current_host = current_host
        self.signals = WifiSetupSignals()
        self.signals.scan_done.connect(self._on_scan_done)
        self.signals.connect_done.connect(self._on_connect_done)

        layout = QVBoxLayout(self)
        layout.setContentsMargins(16, 16, 16, 16)
        layout.setSpacing(10)

        hdr = QLabel("First-Time Wi-Fi Setup")
        hdr.setObjectName("Title")
        layout.addWidget(hdr)

        hint = QLabel(
            "1. Hold Fn+W on Cardputer-ADV (or boot fresh) and join the "
            "<b>Cardputer-SixAxis-Setup</b> Wi-Fi network.<br>"
            "2. Scan 2.4 GHz networks below, pick your router, and save."
        )
        hint.setWordWrap(True)
        hint.setObjectName("Muted")
        layout.addWidget(hint)

        # Target row (Setup AP 192.168.4.1 vs current LAN IP)
        target_row = QHBoxLayout()
        target_row.setSpacing(8)
        self.target_combo = QComboBox()
        self.target_combo.addItem("Setup AP (192.168.4.1)", "192.168.4.1")
        if current_host and current_host != "192.168.4.1":
            self.target_combo.addItem(f"Current LAN IP ({current_host})", current_host)
        self.btn_scan = QPushButton("Scan 2.4 GHz")
        self.btn_scan.setObjectName("Teal")
        self.btn_scan.clicked.connect(self._start_scan)
        target_row.addWidget(self.target_combo, 1)
        target_row.addWidget(self.btn_scan)
        layout.addLayout(target_row)

        # Scanned networks table
        self.table = QTableWidget(0, 3)
        self.table.setHorizontalHeaderLabels(["SSID", "Signal", "Security"])
        self.table.setShowGrid(False)
        self.table.setAlternatingRowColors(True)
        self.table.setSelectionBehavior(QAbstractItemView.SelectionBehavior.SelectRows)
        self.table.setSelectionMode(QAbstractItemView.SelectionMode.SingleSelection)
        self.table.setEditTriggers(QAbstractItemView.EditTrigger.NoEditTriggers)
        self.table.verticalHeader().setVisible(False)
        hh = self.table.horizontalHeader()
        hh.setFixedHeight(28)
        hh.setDefaultAlignment(Qt.AlignmentFlag.AlignLeft | Qt.AlignmentFlag.AlignVCenter)
        hh.setSectionResizeMode(0, QHeaderView.ResizeMode.Stretch)
        hh.setSectionResizeMode(1, QHeaderView.ResizeMode.Fixed)
        hh.setSectionResizeMode(2, QHeaderView.ResizeMode.Fixed)
        hh.setStretchLastSection(True)
        self.table.setColumnWidth(1, 80)
        self.table.setColumnWidth(2, 100)
        self.table.itemSelectionChanged.connect(self._on_row_selected)
        layout.addWidget(self.table, 1)

        # SSID + Password inputs
        self.ssid_input = QLineEdit()
        self.ssid_input.setPlaceholderText("2.4 GHz Wi-Fi SSID")
        layout.addWidget(self.ssid_input)

        pw_row = QHBoxLayout()
        pw_row.setSpacing(8)
        self.pass_input = QLineEdit()
        self.pass_input.setPlaceholderText("Wi-Fi Password (leave blank if Open)")
        self.pass_input.setEchoMode(QLineEdit.EchoMode.Password)
        self.btn_show_pw = QPushButton("Show")
        self.btn_show_pw.setCheckable(True)
        self.btn_show_pw.setFixedWidth(64)
        self.btn_show_pw.toggled.connect(self._toggle_pw)
        pw_row.addWidget(self.pass_input, 1)
        pw_row.addWidget(self.btn_show_pw)
        layout.addLayout(pw_row)

        self.status_lbl = QLabel("Ready to scan.")
        self.status_lbl.setWordWrap(True)
        self.status_lbl.setObjectName("Muted")
        layout.addWidget(self.status_lbl)

        # Footer buttons
        foot = QHBoxLayout()
        foot.addStretch(1)
        self.btn_close = QPushButton("Close")
        self.btn_close.clicked.connect(self.reject)
        self.btn_save = QPushButton("Save && Connect")
        self.btn_save.setObjectName("Primary")
        self.btn_save.clicked.connect(self._start_connect)
        foot.addWidget(self.btn_close)
        foot.addWidget(self.btn_save)
        layout.addLayout(foot)

    def _toggle_pw(self, checked: bool) -> None:
        self.pass_input.setEchoMode(
            QLineEdit.EchoMode.Normal if checked else QLineEdit.EchoMode.Password
        )
        self.btn_show_pw.setText("Hide" if checked else "Show")

    def _target_ip(self) -> str:
        return str(self.target_combo.currentData())

    def _start_scan(self) -> None:
        target = self._target_ip()
        self.btn_scan.setEnabled(False)
        self.status_lbl.setText(f"Scanning 2.4 GHz networks via {target}...")

        def work() -> None:
            try:
                nets = scan_device_wifi(target)
                self.signals.scan_done.emit(nets, "")
            except Exception as exc:
                self.signals.scan_done.emit([], str(exc))

        threading.Thread(target=work, daemon=True).start()

    def _on_scan_done(self, nets: list[dict[str, Any]], err: str) -> None:
        self.btn_scan.setEnabled(True)
        if err:
            self.status_lbl.setText(
                f"Scan failed ({err}). Make sure you're connected to Cardputer-SixAxis-Setup or the Cardputer's IP."
            )
            return
        self.table.setRowCount(len(nets))
        for i, n in enumerate(nets):
            ssid = str(n.get("ssid", ""))
            rssi = int(n.get("rssi", -99))
            auth = str(n.get("auth", "SEC"))
            self.table.setItem(i, 0, QTableWidgetItem(ssid))
            self.table.setItem(i, 1, QTableWidgetItem(f"{rssi} dBm"))
            self.table.setItem(i, 2, QTableWidgetItem(auth))
        self.status_lbl.setText(f"Found {len(nets)} 2.4 GHz network(s). Click one to select.")

    def _on_row_selected(self) -> None:
        rows = self.table.selectionModel().selectedRows()
        if not rows:
            return
        r = rows[0].row()
        item = self.table.item(r, 0)
        if item is not None:
            self.ssid_input.setText(item.text())
            self.pass_input.setFocus()

    def _start_connect(self) -> None:
        ssid = self.ssid_input.text().strip()
        if not ssid:
            self.status_lbl.setText("Enter or select a Wi-Fi SSID first.")
            return
        pw = self.pass_input.text()
        target = self._target_ip()
        self.btn_save.setEnabled(False)
        self.status_lbl.setText(f"Sending credentials for '{ssid}' to {target}...")

        def work() -> None:
            try:
                ok = connect_device_wifi(target, ssid, pw)
                self.signals.connect_done.emit(ok, "" if ok else "HTTP error")
            except Exception as exc:
                self.signals.connect_done.emit(False, str(exc))

        threading.Thread(target=work, daemon=True).start()

    def _on_connect_done(self, ok: bool, err: str) -> None:
        self.btn_save.setEnabled(True)
        if ok:
            ssid = self.ssid_input.text().strip()
            self.status_lbl.setText(
                f"Saved! Cardputer-ADV is joining '{ssid}'. Reconnect your PC to your home Wi-Fi and enter the IP shown on the Cardputer screen."
            )
        else:
            self.status_lbl.setText(f"Failed to send credentials: {err}")


class StatusPollSignals(QObject):
    got_status = Signal(object)
    mode_switched = Signal(bool, str)


class MainWindow(QMainWindow):
    def __init__(self):
        super().__init__()
        self.setWindowTitle("PocketPad-ADV")
        self.setMinimumWidth(500)
        self.resize(520, 480)

        self.cfg = load_settings()
        self.cur_mode = "ps3"
        self.detected_pairs: list[tuple[str, str | None, str]] = []  # (gp_path, motion_path, label)

        self.bridge_signals = BridgeSignals()
        self.bridge_signals.status_changed.connect(self._on_bridge_status)
        self.bridge_signals.telemetry_changed.connect(self._on_telemetry)
        self.bridge_signals.error_occurred.connect(self._on_bridge_error)
        self.worker = BridgeWorker(self.bridge_signals)

        self.poll_signals = StatusPollSignals()
        self.poll_signals.got_status.connect(self._on_http_status)
        self.poll_signals.mode_switched.connect(self._on_mode_switched)

        self._build_ui()
        self._refresh_controllers()
        self._poll_device_http()

        # Refresh battery + mode over HTTP every 15s while connected
        self.http_timer = QTimer(self)
        self.http_timer.setInterval(15000)
        self.http_timer.timeout.connect(self._poll_device_http)
        self.http_timer.start()

    def _build_ui(self) -> None:
        central = QWidget()
        self.setCentralWidget(central)
        root = QVBoxLayout(central)
        root.setContentsMargins(16, 14, 16, 14)
        root.setSpacing(12)

        # ---- Header ----
        hdr = QHBoxLayout()
        hdr.setSpacing(8)
        title_col = QVBoxLayout()
        title_col.setSpacing(0)
        lbl_title = QLabel("PocketPad-ADV")
        lbl_title.setObjectName("Title")
        lbl_sub = QLabel("Low-Latency PS3 / Xbox 360 Bridge")
        lbl_sub.setObjectName("Subtitle")
        title_col.addWidget(lbl_title)
        title_col.addWidget(lbl_sub)

        self.btn_wifi = QPushButton("Wi-Fi Setup")
        self.btn_wifi.setObjectName("Teal")
        self.btn_wifi.clicked.connect(self._open_wifi_setup)

        self.btn_mode = QPushButton("PS3 DS3")
        self.btn_mode.clicked.connect(self._toggle_mode)

        hdr.addLayout(title_col, 1)
        hdr.addWidget(self.btn_wifi)
        hdr.addWidget(self.btn_mode)
        root.addLayout(hdr)

        # ---- Connection Card ----
        conn_card = QFrame()
        conn_card.setObjectName("Card")
        conn_lay = QVBoxLayout(conn_card)
        conn_lay.setContentsMargins(12, 12, 12, 12)
        conn_lay.setSpacing(10)

        row1 = QHBoxLayout()
        row1.setSpacing(8)
        self.ip_input = QLineEdit(str(self.cfg.get("host", "192.168.1.156")))
        self.ip_input.setPlaceholderText("Cardputer IP (e.g. 192.168.1.156)")
        self.ip_input.returnPressed.connect(self._toggle_connect)

        self.proto_combo = QComboBox()
        self.proto_combo.addItem("UDP :5050", "udp")
        self.proto_combo.addItem("WS :80", "ws")
        if self.cfg.get("transport") == "ws":
            self.proto_combo.setCurrentIndex(1)
        self.proto_combo.setFixedWidth(124)
        self.proto_combo.currentIndexChanged.connect(self._on_setting_changed)

        self.btn_connect = QPushButton("Connect")
        self.btn_connect.setObjectName("Primary")
        self.btn_connect.setMinimumWidth(104)
        self.btn_connect.clicked.connect(self._toggle_connect)

        row1.addWidget(self.ip_input, 1)
        row1.addWidget(self.proto_combo)
        row1.addWidget(self.btn_connect)
        conn_lay.addLayout(row1)

        # Status pills + Player LEDs
        pills = QHBoxLayout()
        pills.setSpacing(6)
        self.pill_link = self._make_pill("UDP: Idle")
        self.pill_usb = self._make_pill("USB: --")
        self.pill_batt = self._make_pill("Batt: --")
        self.pill_hz = self._make_pill("0 Hz")
        pills.addWidget(self.pill_link)
        pills.addWidget(self.pill_usb)
        pills.addWidget(self.pill_batt)
        pills.addWidget(self.pill_hz)
        pills.addStretch(1)

        self.led_labels: list[QLabel] = []
        for i in range(4):
            led = QLabel(f"P{i + 1}")
            led.setAlignment(Qt.AlignmentFlag.AlignCenter)
            led.setFixedSize(24, 22)
            led.setProperty("led", "off")
            self.led_labels.append(led)
            pills.addWidget(led)
        conn_lay.addLayout(pills)
        root.addWidget(conn_card)

        # ---- Controller & Telemetry Card ----
        pad_card = QFrame()
        pad_card.setObjectName("Card")
        pad_lay = QVBoxLayout(pad_card)
        pad_lay.setContentsMargins(12, 12, 12, 12)
        pad_lay.setSpacing(10)

        dev_row = QHBoxLayout()
        dev_row.setSpacing(8)
        self.pad_combo = QComboBox()
        self.btn_rescan = QPushButton("Rescan")
        self.btn_rescan.clicked.connect(self._refresh_controllers)
        dev_row.addWidget(self.pad_combo, 1)
        dev_row.addWidget(self.btn_rescan)
        pad_lay.addLayout(dev_row)

        self.canvas = TelemetryCanvas()
        pad_lay.addWidget(self.canvas)

        self.imu_label = QLabel("Sixaxis IMU: Waiting for DualSense / DS4...")
        self.imu_label.setObjectName("Mono")
        pad_lay.addWidget(self.imu_label)

        # Compact tuning row (Gyro, Rumble, Scale, Deadzone)
        toggles = QHBoxLayout()
        toggles.setSpacing(14)
        self.chk_gyro = QCheckBox("Sixaxis Gyro")
        self.chk_gyro.setChecked(bool(self.cfg.get("gyro_enabled", True)))
        self.chk_gyro.toggled.connect(self._on_setting_changed)

        self.chk_rumble = QCheckBox("Rumble")
        self.chk_rumble.setChecked(bool(self.cfg.get("rumble_enabled", True)))
        self.chk_rumble.toggled.connect(self._on_setting_changed)

        toggles.addWidget(self.chk_gyro)
        toggles.addWidget(self.chk_rumble)
        toggles.addStretch(1)
        pad_lay.addLayout(toggles)

        sliders = QHBoxLayout()
        sliders.setSpacing(14)

        # Rumble intensity slider
        r_col = QVBoxLayout()
        r_col.setSpacing(4)
        self.lbl_rumble_val = QLabel(f"Rumble Strength: {int(self.cfg.get('rumble_scale', 100))}%")
        self.lbl_rumble_val.setObjectName("Muted")
        self.sld_rumble = QSlider(Qt.Orientation.Horizontal)
        self.sld_rumble.setRange(0, 100)
        self.sld_rumble.setValue(int(self.cfg.get("rumble_scale", 100)))
        self.sld_rumble.valueChanged.connect(self._on_setting_changed)
        r_col.addWidget(self.lbl_rumble_val)
        r_col.addWidget(self.sld_rumble)

        # Deadzone slider
        d_col = QVBoxLayout()
        d_col.setSpacing(4)
        self.lbl_dz_val = QLabel(f"Stick Deadzone: {int(self.cfg.get('deadzone', 8))}%")
        self.lbl_dz_val.setObjectName("Muted")
        self.sld_dz = QSlider(Qt.Orientation.Horizontal)
        self.sld_dz.setRange(0, 20)
        self.sld_dz.setValue(int(self.cfg.get("deadzone", 8)))
        self.sld_dz.valueChanged.connect(self._on_setting_changed)
        d_col.addWidget(self.lbl_dz_val)
        d_col.addWidget(self.sld_dz)

        sliders.addLayout(r_col, 1)
        sliders.addLayout(d_col, 1)
        pad_lay.addLayout(sliders)

        root.addWidget(pad_card)

        self.footer_lbl = QLabel("Ready — pair or plug in a controller and click Connect.")
        self.footer_lbl.setObjectName("Muted")
        root.addWidget(self.footer_lbl)

    def _make_pill(self, text: str) -> QLabel:
        lbl = QLabel(text)
        lbl.setProperty("pill", "idle")
        return lbl

    def _set_pill(self, lbl: QLabel, text: str, state: str) -> None:
        lbl.setText(text)
        if lbl.property("pill") != state:
            lbl.setProperty("pill", state)
            lbl.style().unpolish(lbl)
            lbl.style().polish(lbl)

    def _set_btn_text(self, btn: QPushButton, text: str) -> None:
        btn.setText(text)
        btn.setMinimumWidth(max(btn.minimumWidth(), btn.sizeHint().width() + 10))
        btn.updateGeometry()

    def _refresh_controllers(self) -> None:
        self.pad_combo.clear()
        self.detected_pairs.clear()
        if IS_WINDOWS:
            try:
                from win_input import discover_windows_devices

                win_devs = discover_windows_devices()
            except Exception:
                win_devs = []
            for d in win_devs:
                self.detected_pairs.append((d.path, "hid" if d.has_imu else None, d.name))
                self.pad_combo.addItem(d.name)
                self.pad_combo.setItemData(self.pad_combo.count() - 1, f"{d.name} — {d.path}", Qt.ItemDataRole.ToolTipRole)
        else:
            try:
                gamepads, motions = discover_devices()
            except Exception:
                gamepads, motions = [], []

            for gp in gamepads:
                mot = match_motion_device(gp, motions)
                tag = " + IMU" if mot is not None else ""
                short_name = gp.name.replace("Sony Interactive Entertainment ", "").replace("Wireless Controller", "Controller")
                label = f"{short_name} ({Path(gp.path).name}{tag})"
                self.detected_pairs.append((gp.path, mot.path if mot else None, label))
                self.pad_combo.addItem(label)
                self.pad_combo.setItemData(self.pad_combo.count() - 1, f"{gp.name} — {gp.path}", Qt.ItemDataRole.ToolTipRole)
                try:
                    gp.close()
                except Exception:
                    pass
            for m in motions:
                try:
                    m.close()
                except Exception:
                    pass

        if not self.detected_pairs:
            self.pad_combo.addItem("No controller detected — plug in or pair via Bluetooth")
            self.footer_lbl.setText("No controller found. Plug in or pair a gamepad and click Rescan.")
        else:
            has_imu = self.detected_pairs[0][1] is not None
            self.imu_label.setText(
                "Sixaxis IMU: DualSense / DS4 Motion Sensors ready"
                if has_imu
                else "Sixaxis IMU: Not available on selected controller"
            )
            self.footer_lbl.setText(f"Detected {len(self.detected_pairs)} controller(s). Ready to connect.")

    def _current_host(self) -> str:
        return self.ip_input.text().strip().replace("http://", "").split("/")[0]

    def _on_setting_changed(self) -> None:
        gyro = self.chk_gyro.isChecked()
        rumble_on = self.chk_rumble.isChecked()
        r_pct = self.sld_rumble.value()
        dz_pct = self.sld_dz.value()
        self.lbl_rumble_val.setText(f"Rumble Strength: {r_pct}%")
        self.lbl_dz_val.setText(f"Stick Deadzone: {dz_pct}%")

        self.cfg.update(
            {
                "host": self._current_host(),
                "transport": str(self.proto_combo.currentData()),
                "gyro_enabled": gyro,
                "rumble_enabled": rumble_on,
                "rumble_scale": r_pct,
                "deadzone": dz_pct,
            }
        )
        save_settings(self.cfg)
        self.worker.update_live_options(
            gyro_enabled=gyro,
            rumble_scale=(r_pct / 100.0) if rumble_on else 0.0,
            deadzone=dz_pct / 100.0,
        )

    def _toggle_connect(self) -> None:
        if self.worker.is_running:
            self.worker.stop()
            self.btn_connect.setObjectName("Primary")
            self.btn_connect.style().unpolish(self.btn_connect)
            self.btn_connect.style().polish(self.btn_connect)
            self._set_btn_text(self.btn_connect, "Connect")
            proto = "UDP" if self.proto_combo.currentData() == "udp" else "WS"
            self._set_pill(self.pill_link, f"{proto}: Idle", "idle")
            self._set_pill(self.pill_usb, "USB: --", "idle")
            self._set_pill(self.pill_hz, "0 Hz", "idle")
            self._update_leds(0)
            self.ip_input.setEnabled(True)
            self.proto_combo.setEnabled(True)
            self.pad_combo.setEnabled(True)
            self.footer_lbl.setText("Disconnected.")
            return

        host = self._current_host()
        if not host:
            self.footer_lbl.setText("Enter the Cardputer-ADV IP address (or open Wi-Fi Setup).")
            return
        if not self.detected_pairs:
            self._refresh_controllers()
            if not self.detected_pairs:
                return

        idx = max(0, self.pad_combo.currentIndex())
        gp_path, motion_path, _ = self.detected_pairs[idx]
        use_udp = self.proto_combo.currentData() == "udp"
        self._on_setting_changed()

        self.ip_input.setEnabled(False)
        self.proto_combo.setEnabled(False)
        self.pad_combo.setEnabled(False)
        self.btn_connect.setObjectName("Danger")
        self.btn_connect.style().unpolish(self.btn_connect)
        self.btn_connect.style().polish(self.btn_connect)
        self._set_btn_text(self.btn_connect, "Disconnect")

        self.worker.start(
            host=host,
            use_udp=use_udp,
            gp_path=gp_path,
            motion_path=motion_path,
            gyro_enabled=self.chk_gyro.isChecked(),
            rumble_scale=(self.sld_rumble.value() / 100.0) if self.chk_rumble.isChecked() else 0.0,
            deadzone=self.sld_dz.value() / 100.0,
        )
        self.footer_lbl.setText(f"Streaming to {host} ({'UDP :5050' if use_udp else 'WS :80'})...")
        self._poll_device_http()

    def _on_bridge_status(
        self, text: str, ok: bool, rtt_ms: int, usb_ok: bool, leds: int, hz: int
    ) -> None:
        self._set_pill(self.pill_link, text, "ok" if ok else "warn")
        self._set_pill(self.pill_usb, "USB: OK" if usb_ok else "USB: NO", "ok" if usb_ok else "idle")
        self._set_pill(self.pill_hz, f"{hz} Hz", "ok" if hz > 0 else "idle")
        self._update_leds(leds)

    def _on_telemetry(
        self,
        lx: int,
        ly: int,
        rx: int,
        ry: int,
        l2: int,
        r2: int,
        rl: int,
        rs: int,
        ax: int,
        ay: int,
        az: int,
        gz: int,
        imu_on: bool,
    ) -> None:
        self.canvas.update_state(lx, ly, rx, ry, l2, r2, rl, rs)
        if imu_on:
            self.imu_label.setText(f"Sixaxis IMU: X:{ax:4d}  Y:{ay:4d}  Z:{az:4d}  Gyro:{gz:4d}")
        else:
            self.imu_label.setText("Sixaxis IMU: Inactive")

    def _on_bridge_error(self, msg: str) -> None:
        self.footer_lbl.setText(msg)
        if self.worker.is_running:
            self._toggle_connect()

    def _update_leds(self, mask: int) -> None:
        for i, lbl in enumerate(self.led_labels):
            state = "on" if (mask & (1 << i)) else "off"
            if lbl.property("led") != state:
                lbl.setProperty("led", state)
                lbl.style().unpolish(lbl)
                lbl.style().polish(lbl)

    def _poll_device_http(self) -> None:
        host = self._current_host()
        if not host:
            return

        def work() -> None:
            st = fetch_device_status(host)
            self.poll_signals.got_status.emit(st)

        threading.Thread(target=work, daemon=True).start()

    def _on_http_status(self, st: Any) -> None:
        if not isinstance(st, dict):
            return
        mode = str(st.get("mode", "ps3"))
        self.cur_mode = mode
        self._set_btn_text(self.btn_mode, "XBOX 360" if mode == "x360" else "PS3 DS3")
        if "batt" in st:
            batt = int(st.get("batt", 0))
            chg = bool(st.get("charging", False))
            prefix = "⚡" if chg else "Batt:"
            state = "ok" if batt > 25 else "warn"
            self._set_pill(self.pill_batt, f"{prefix} {batt}%", state)

    def _toggle_mode(self) -> None:
        host = self._current_host()
        if not host:
            return
        next_mode = "ps3" if self.cur_mode == "x360" else "x360"
        self.btn_mode.setEnabled(False)
        self.footer_lbl.setText(f"Switching Cardputer-ADV to {next_mode.upper()} (rebooting)...")

        def work() -> None:
            try:
                switch_mode(host, 80, next_mode)
                self.poll_signals.mode_switched.emit(True, next_mode)
            except Exception as exc:
                self.poll_signals.mode_switched.emit(False, str(exc))

        threading.Thread(target=work, daemon=True).start()

    def _on_mode_switched(self, ok: bool, info: str) -> None:
        self.btn_mode.setEnabled(True)
        if ok:
            self.cur_mode = info
            self._set_btn_text(self.btn_mode, "XBOX 360" if info == "x360" else "PS3 DS3")
            self.footer_lbl.setText(f"Switched to {info.upper()}. Cardputer-ADV is rebooting (~3s)...")
        else:
            self.footer_lbl.setText(f"Mode switch failed: {info}")

    def _open_wifi_setup(self) -> None:
        dlg = WifiSetupDialog(self._current_host(), self)
        dlg.exec()

    def closeEvent(self, event) -> None:
        self.worker.stop()
        super().closeEvent(event)


def main() -> int:
    app = QApplication(sys.argv)
    app.setApplicationName("PocketPad-ADV")
    app.setStyleSheet(build_stylesheet())
    win = MainWindow()
    win.show()
    return app.exec()


if __name__ == "__main__":
    raise SystemExit(main())
