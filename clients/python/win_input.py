"""
Windows Native Controller Backend for PocketPad-ADV (XInput + optional DualSense/DS4 HID)

- Zero-dependency XInput via ctypes (xinput1_4.dll / xinput1_3.dll / xinput9_1_0.dll):
  Supports Xbox controllers, DS4Windows, DualSenseX, 8BitDo (XInput mode) with
  full 250 Hz sticks/triggers/buttons (incl. Guide via XInputGetStateEx) and
  independent dual-motor rumble (XInputSetState).
- Optional raw DualSense / DS4 HID via `hidapi` (`pip install hidapi`):
  Direct USB/Bluetooth DualSense & DS4 buttons, sticks, triggers, and live
  Sixaxis accelerometer + yaw gyroscope without needing DS4Windows.
"""

from __future__ import annotations

import ctypes
import struct
import threading
import time
from dataclasses import dataclass

from pocketpad_bridge import (
    BTN_CIRCLE,
    BTN_CROSS,
    BTN_DOWN,
    BTN_L1,
    BTN_L2,
    BTN_L3,
    BTN_LEFT,
    BTN_PS,
    BTN_R1,
    BTN_R2,
    BTN_R3,
    BTN_RIGHT,
    BTN_SELECT,
    BTN_SQUARE,
    BTN_START,
    BTN_TRIANGLE,
    BTN_UP,
    IMU_NEUTRAL,
    IMU_Z_FLAT,
    clamp,
    map_stick,
)

# ---- Windows XInput ctypes definitions ----

class _XINPUT_GAMEPAD(ctypes.Structure):
    _fields_ = [
        ("wButtons", ctypes.c_ushort),
        ("bLeftTrigger", ctypes.c_ubyte),
        ("bRightTrigger", ctypes.c_ubyte),
        ("sThumbLX", ctypes.c_short),
        ("sThumbLY", ctypes.c_short),
        ("sThumbRX", ctypes.c_short),
        ("sThumbRY", ctypes.c_short),
    ]


class _XINPUT_STATE(ctypes.Structure):
    _fields_ = [
        ("dwPacketNumber", ctypes.c_uint32),
        ("Gamepad", _XINPUT_GAMEPAD),
    ]


class _XINPUT_VIBRATION(ctypes.Structure):
    _fields_ = [
        ("wLeftMotorSpeed", ctypes.c_ushort),
        ("wRightMotorSpeed", ctypes.c_ushort),
    ]


def _load_xinput():
    for dll_name in ("xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll"):
        try:
            lib = ctypes.WinDLL(dll_name)
            # Try ordinal 100 (XInputGetStateEx) first for Guide button support (0x0400)
            try:
                get_state = lib[100]
                get_state.argtypes = [ctypes.c_uint32, ctypes.POINTER(_XINPUT_STATE)]
                get_state.restype = ctypes.c_uint32
            except Exception:
                get_state = lib.XInputGetState
                get_state.argtypes = [ctypes.c_uint32, ctypes.POINTER(_XINPUT_STATE)]
                get_state.restype = ctypes.c_uint32
            set_state = lib.XInputSetState
            set_state.argtypes = [ctypes.c_uint32, ctypes.POINTER(_XINPUT_VIBRATION)]
            set_state.restype = ctypes.c_uint32
            return get_state, set_state
        except OSError:
            continue
    return None, None


_XINPUT_GET, _XINPUT_SET = _load_xinput()

try:
    import hid as _hid  # optional: pip install hidapi
except ImportError:
    _hid = None

SONY_VID = 0x054C
SONY_PIDS = {
    0x0CE6: ("DualSense", True),
    0x0DF2: ("DualSense Edge", True),
    0x05C4: ("DualShock 4 v1", False),
    0x09CC: ("DualShock 4 v2", False),
}


@dataclass
class WinDeviceInfo:
    path: str          # e.g. "xinput:0" or "hid:<path>"
    name: str
    has_imu: bool
    kind: str          # "xinput" or "hid"
    index: int = 0
    vid: int = 0
    pid: int = 0
    raw_path: bytes = b""


def discover_windows_devices() -> list[WinDeviceInfo]:
    out: list[WinDeviceInfo] = []

    # 1. Optional native Sony DualSense / DS4 via hidapi (gives direct Sixaxis IMU on Windows)
    if _hid is not None:
        try:
            for d in _hid.enumerate(SONY_VID):
                pid = int(d.get("product_id", 0))
                if pid in SONY_PIDS:
                    label, _ = SONY_PIDS[pid]
                    raw_path = d.get("path", b"")
                    path_str = raw_path.decode("utf-8", errors="ignore") if isinstance(raw_path, bytes) else str(raw_path)
                    out.append(
                        WinDeviceInfo(
                            path=f"hid:{path_str}",
                            name=f"{label} (HID + Sixaxis IMU)",
                            has_imu=True,
                            kind="hid",
                            vid=SONY_VID,
                            pid=pid,
                            raw_path=raw_path if isinstance(raw_path, bytes) else path_str.encode("utf-8"),
                        )
                    )
        except Exception:
            pass

    # 2. Native Windows XInput slots 0..3 (zero external dependencies)
    if _XINPUT_GET is not None:
        st = _XINPUT_STATE()
        for slot in range(4):
            if _XINPUT_GET(slot, ctypes.byref(st)) == 0:
                out.append(
                    WinDeviceInfo(
                        path=f"xinput:{slot}",
                        name=f"XInput Controller #{slot + 1} (Rumble)",
                        has_imu=False,
                        kind="xinput",
                        index=slot,
                    )
                )

    return out


class WinControllerState:
    """Unified Windows controller state matching Linux ControllerState interface."""

    def __init__(
        self,
        dev_info: WinDeviceInfo,
        deadzone: float = 0.08,
        square_scale: bool = True,
        rumble_scale: float = 1.0,
    ):
        self.dev_info = dev_info
        self.deadzone = deadzone
        self.square_scale = square_scale
        self.rumble_scale = max(0.0, min(1.0, rumble_scale))
        self.lock = threading.Lock()

        self.buttons = 0
        self.lx_f = 0.0
        self.ly_f = 0.0
        self.rx_f = 0.0
        self.ry_f = 0.0
        self.l2 = 0
        self.r2 = 0

        self.accel_x = IMU_NEUTRAL
        self.accel_y = IMU_NEUTRAL
        self.accel_z = IMU_Z_FLAT
        self.gyro_z = IMU_NEUTRAL
        self.imu_active = False

        self._last_rumble = (0, 0)
        self._hid_dev = None
        self._is_ds5 = dev_info.pid in (0x0CE6, 0x0DF2)

        if dev_info.kind == "hid" and _hid is not None:
            hd = _hid.device()
            hd.open_path(dev_info.raw_path)
            hd.set_nonblocking(True)
            # Trigger Bluetooth full-IMU report mode (0x31 on DS5, 0x11 on DS4)
            try:
                hd.get_feature_report(0x05 if self._is_ds5 else 0x02, 64)
            except Exception:
                pass
            self._hid_dev = hd

    def close(self) -> None:
        self.set_rumble(0, 0)
        if self._hid_dev is not None:
            try:
                self._hid_dev.close()
            except Exception:
                pass
            self._hid_dev = None

    def poll_input(self) -> None:
        if self.dev_info.kind == "xinput":
            self._poll_xinput()
        elif self._hid_dev is not None:
            self._poll_sony_hid()

    def _poll_xinput(self) -> None:
        if _XINPUT_GET is None:
            return
        st = _XINPUT_STATE()
        res = _XINPUT_GET(self.dev_info.index, ctypes.byref(st))
        if res != 0:
            raise OSError(f"XInput controller #{self.dev_info.index + 1} disconnected")
        gp = st.Gamepad
        wb = gp.wButtons
        mask = 0
        if wb & 0x0001: mask |= BTN_UP
        if wb & 0x0002: mask |= BTN_DOWN
        if wb & 0x0004: mask |= BTN_LEFT
        if wb & 0x0008: mask |= BTN_RIGHT
        if wb & 0x0010: mask |= BTN_START
        if wb & 0x0020: mask |= BTN_SELECT
        if wb & 0x0040: mask |= BTN_L3
        if wb & 0x0080: mask |= BTN_R3
        if wb & 0x0100: mask |= BTN_L1
        if wb & 0x0200: mask |= BTN_R1
        if wb & 0x0400: mask |= BTN_PS
        if wb & 0x1000: mask |= BTN_CROSS     # A -> Cross
        if wb & 0x2000: mask |= BTN_CIRCLE    # B -> Circle
        if wb & 0x4000: mask |= BTN_SQUARE    # X -> Square
        if wb & 0x8000: mask |= BTN_TRIANGLE  # Y -> Triangle

        with self.lock:
            self.buttons = mask
            self.lx_f = max(-1.0, min(1.0, gp.sThumbLX / 32767.0))
            self.ly_f = max(-1.0, min(1.0, -gp.sThumbLY / 32767.0))  # XInput Y is inverted vs DS3
            self.rx_f = max(-1.0, min(1.0, gp.sThumbRX / 32767.0))
            self.ry_f = max(-1.0, min(1.0, -gp.sThumbRY / 32767.0))
            self.l2 = int(gp.bLeftTrigger)
            self.r2 = int(gp.bRightTrigger)

    def _poll_sony_hid(self) -> None:
        latest = None
        while True:
            pkt = self._hid_dev.read(78)
            if not pkt:
                break
            latest = bytes(pkt)
        if not latest:
            return

        rid = latest[0]
        # Determine payload offsets for DS5/DS4 USB vs Bluetooth
        if self._is_ds5:
            if rid == 0x01 and len(latest) >= 28:
                o = 1  # USB
                go, ao = 16, 22
            elif rid == 0x31 and len(latest) >= 29:
                o = 2  # Bluetooth
                go, ao = 17, 23
            else:
                return
            lx, ly, rx, ry = latest[o], latest[o + 1], latest[o + 2], latest[o + 3]
            l2, r2 = latest[o + 4], latest[o + 5]
            b0, b1, b2 = latest[o + 7], latest[o + 8], latest[o + 9]
        else:
            if rid == 0x01 and len(latest) >= 25:
                o = 1  # DS4 USB
                go, ao = 13, 19
            elif rid == 0x11 and len(latest) >= 27:
                o = 3  # DS4 Bluetooth
                go, ao = 15, 21
            else:
                return
            lx, ly, rx, ry = latest[o], latest[o + 1], latest[o + 2], latest[o + 3]
            b0, b1, b2 = latest[o + 4], latest[o + 5], latest[o + 6]
            l2, r2 = latest[o + 7], latest[o + 8]

        hat = b0 & 0x0F
        mask = 0
        if hat in (0, 1, 7): mask |= BTN_UP
        if hat in (1, 2, 3): mask |= BTN_RIGHT
        if hat in (3, 4, 5): mask |= BTN_DOWN
        if hat in (5, 6, 7): mask |= BTN_LEFT
        if b0 & 0x10: mask |= BTN_SQUARE
        if b0 & 0x20: mask |= BTN_CROSS
        if b0 & 0x40: mask |= BTN_CIRCLE
        if b0 & 0x80: mask |= BTN_TRIANGLE
        if b1 & 0x01: mask |= BTN_L1
        if b1 & 0x02: mask |= BTN_R1
        if b1 & 0x04: mask |= BTN_L2
        if b1 & 0x08: mask |= BTN_R2
        if b1 & 0x10: mask |= BTN_SELECT
        if b1 & 0x20: mask |= BTN_START
        if b1 & 0x40: mask |= BTN_L3
        if b1 & 0x80: mask |= BTN_R3
        if b2 & 0x01: mask |= BTN_PS

        gy = struct.unpack_from("<h", latest, go + 2)[0]
        ax, ay, az = struct.unpack_from("<hhh", latest, ao)

        with self.lock:
            self.buttons = mask
            self.lx_f = (lx - 127.5) / 127.5
            self.ly_f = (ly - 127.5) / 127.5
            self.rx_f = (rx - 127.5) / 127.5
            self.ry_f = (ry - 127.5) / 127.5
            self.l2 = l2
            self.r2 = r2
            self.accel_x = clamp(512.0 + (ax * 113.0) / 8192.0, 0, 1023)
            self.accel_y = clamp(512.0 - (az * 113.0) / 8192.0, 0, 1023)
            self.accel_z = clamp(512.0 - (ay * 113.0) / 8192.0, 0, 1023)
            self.gyro_z = clamp(512.0 + gy / 12.0, 0, 1023)
            self.imu_active = True

    def build_packet(self, udp_seq: int | None = None) -> tuple[bytes, bytes, int, int, int, int]:
        with self.lock:
            lx, ly = map_stick(self.lx_f, self.ly_f, self.deadzone, self.square_scale)
            rx, ry = map_stick(self.rx_f, self.ry_f, self.deadzone, self.square_scale)
            l2, r2 = self.l2, self.r2
            mask = self.buttons
            if l2 > 5:
                mask |= BTN_L2
            elif mask & BTN_L2:
                l2 = 255
            if r2 > 5:
                mask |= BTN_R2
            elif mask & BTN_R2:
                r2 = 255
            body = struct.pack(
                "<BBBBBBBBBHHHH",
                mask & 0xFF,
                (mask >> 8) & 0xFF,
                (mask >> 16) & 0x01,
                lx, ly, rx, ry,
                l2, r2,
                self.accel_x & 0x3FF,
                self.accel_y & 0x3FF,
                self.accel_z & 0x3FF,
                self.gyro_z & 0x3FF,
            )
            if udp_seq is not None:
                pkt = struct.pack("<BH", 0x54, udp_seq & 0xFFFF) + body
            else:
                pkt = b"\x53" + body
            return pkt, body, lx, ly, rx, ry

    def set_rumble(self, large_0_255: int, small_0_255: int = 0) -> None:
        if self.rumble_scale <= 0.0:
            large_0_255, small_0_255 = 0, 0
        pair = (large_0_255, small_0_255)
        if pair == self._last_rumble:
            return
        self._last_rumble = pair
        if self.dev_info.kind == "xinput" and _XINPUT_SET is not None:
            vib = _XINPUT_VIBRATION(
                wLeftMotorSpeed=min(65535, int(large_0_255 * 65535 * self.rumble_scale / 255)),
                wRightMotorSpeed=min(65535, int(small_0_255 * 65535 * self.rumble_scale / 255)),
            )
            try:
                _XINPUT_SET(self.dev_info.index, ctypes.byref(vib))
            except Exception:
                pass
