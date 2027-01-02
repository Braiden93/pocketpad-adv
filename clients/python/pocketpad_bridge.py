#!/usr/bin/env python3
"""
PocketPad-ADV Python Companion Bridge (Linux evdev + Sixaxis Gyro + Rumble)

Reads any Linux evdev controller (DualSense, DualSense Edge, DualShock 4, Xbox, etc.)
plus its kernel Motion Sensors device (DualSense / DS4 IMU over USB or Bluetooth)
and streams low-latency 18-byte binary WebSocket frames (TCP_NODELAY) to PocketPad-ADV.

Zero external pip dependencies on systems with python-evdev installed.
"""

import argparse
import base64
import hashlib
import json
import math
import os
import select
import signal
import socket
import struct
import sys
import threading
import time
import urllib.request

IS_WINDOWS = sys.platform == "win32"

if not IS_WINDOWS:
    try:
        import evdev
        from evdev import ecodes, ff
    except ImportError:
        print("Error: python-evdev is required on Linux (e.g. `sudo pacman -S python-evdev` or `pip install evdev`).", file=sys.stderr)
        sys.exit(1)
else:
    evdev = None  # type: ignore[assignment]
    ecodes = None  # type: ignore[assignment]
    ff = None  # type: ignore[assignment]

# DS3 button bitmasks (matches main/ds3_state.h)
BTN_SELECT   = 1 << 0
BTN_L3       = 1 << 1
BTN_R3       = 1 << 2
BTN_START    = 1 << 3
BTN_UP       = 1 << 4
BTN_RIGHT    = 1 << 5
BTN_DOWN     = 1 << 6
BTN_LEFT     = 1 << 7
BTN_L2       = 1 << 8
BTN_R2       = 1 << 9
BTN_L1       = 1 << 10
BTN_R1       = 1 << 11
BTN_TRIANGLE = 1 << 12
BTN_CIRCLE   = 1 << 13
BTN_CROSS    = 1 << 14
BTN_SQUARE   = 1 << 15
BTN_PS       = 1 << 16

IMU_NEUTRAL = 512
IMU_Z_FLAT = 399  # Resting -1g on Z when flat face-up (512 - 113)


def clamp(v: float, lo: int, hi: int) -> int:
    iv = int(round(v))
    if iv < lo:
        return lo
    if iv > hi:
        return hi
    return iv


def map_stick(x: float, y: float, deadzone: float = 0.08, square_scale: bool = True) -> tuple[int, int]:
    """Radial deadzone + optional soft circular-to-DS3-square outer scaling."""
    mag = math.hypot(x, y)
    if mag < deadzone:
        return 128, 128
    outer = 0.92 if square_scale else 1.0
    norm = min(1.0, (mag - deadzone) / max(0.01, outer - deadzone))
    sx = (x / mag) * norm
    sy = (y / mag) * norm
    if square_scale:
        ma = max(abs(sx), abs(sy))
        boost = min(1.28, norm / ma) if ma > 0.001 else 1.0
        f = 1.0 + (boost - 1.0) * 0.7
        ox = max(-1.0, min(1.0, sx * f))
        oy = max(-1.0, min(1.0, sy * f))
    else:
        ox, oy = sx, sy
    return clamp((ox + 1.0) * 127.5, 0, 255), clamp((oy + 1.0) * 127.5, 0, 255)


class RawWebSocket:
    """Minimal RFC 6455 binary WebSocket client over TCP_NODELAY (stdlib only)."""

    def __init__(self, host: str, port: int = 80, path: str = "/ws", timeout: float = 3.0):
        self.host = host
        self.port = port
        self.path = path
        self.timeout = timeout
        self.sock: socket.socket | None = None
        self._lock = threading.Lock()
        self._rx_buf = bytearray()

    def connect(self) -> None:
        self.close()
        s = socket.create_connection((self.host, self.port), timeout=self.timeout)
        s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        s.settimeout(self.timeout)

        key = base64.b64encode(os.urandom(16)).decode("ascii")
        req = (
            f"GET {self.path} HTTP/1.1\r\n"
            f"Host: {self.host}:{self.port}\r\n"
            f"Upgrade: websocket\r\n"
            f"Connection: Upgrade\r\n"
            f"Sec-WebSocket-Key: {key}\r\n"
            f"Sec-WebSocket-Version: 13\r\n\r\n"
        ).encode("ascii")
        s.sendall(req)

        resp = b""
        while b"\r\n\r\n" not in resp:
            chunk = s.recv(1024)
            if not chunk:
                s.close()
                raise ConnectionError("WebSocket handshake closed early")
            resp += chunk

        header, rest = resp.split(b"\r\n\r\n", 1)
        first_line = header.split(b"\r\n", 1)[0]
        if b"101" not in first_line:
            s.close()
            raise ConnectionError(f"WebSocket handshake failed: {first_line!r}")

        expected = base64.b64encode(
            hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode("ascii")).digest()
        )
        if expected not in header:
            s.close()
            raise ConnectionError("Invalid Sec-WebSocket-Accept")

        s.setblocking(False)
        self.sock = s
        self._rx_buf = bytearray(rest)

    def close(self) -> None:
        with self._lock:
            if self.sock is not None:
                try:
                    self.sock.close()
                except OSError:
                    pass
                self.sock = None

    def send_binary(self, payload: bytes) -> None:
        mask = os.urandom(4)
        n = len(payload)
        if n < 126:
            hdr = bytes([0x82, 0x80 | n]) + mask
        elif n < 65536:
            hdr = struct.pack("!BBH", 0x82, 0x80 | 126, n) + mask
        else:
            hdr = struct.pack("!BBQ", 0x82, 0x80 | 127, n) + mask
        masked = bytes(payload[i] ^ mask[i & 3] for i in range(n))
        with self._lock:
            if self.sock is None:
                raise ConnectionError("Not connected")
            self.sock.sendall(hdr + masked)

    def poll_frames(self) -> list[bytes]:
        if self.sock is None:
            return []
        try:
            chunk = self.sock.recv(1024)
            if chunk == b"":
                raise ConnectionError("Peer closed connection")
            self._rx_buf.extend(chunk)
        except BlockingIOError:
            pass

        frames: list[bytes] = []
        while len(self._rx_buf) >= 2:
            b0, b1 = self._rx_buf[0], self._rx_buf[1]
            opcode = b0 & 0x0F
            masked = (b1 & 0x80) != 0
            plen = b1 & 0x7F
            pos = 2
            if plen == 126:
                if len(self._rx_buf) < 4:
                    break
                plen = struct.unpack("!H", self._rx_buf[2:4])[0]
                pos = 4
            elif plen == 127:
                if len(self._rx_buf) < 10:
                    break
                plen = struct.unpack("!Q", self._rx_buf[2:10])[0]
                pos = 10
            mkey = b""
            if masked:
                if len(self._rx_buf) < pos + 4:
                    break
                mkey = bytes(self._rx_buf[pos:pos + 4])
                pos += 4
            if len(self._rx_buf) < pos + plen:
                break
            data = bytes(self._rx_buf[pos:pos + plen])
            del self._rx_buf[:pos + plen]
            if masked:
                data = bytes(data[i] ^ mkey[i & 3] for i in range(len(data)))
            if opcode == 0x8:
                raise ConnectionError("WS close frame received")
            elif opcode == 0x9:
                # Ping -> Pong
                self._send_pong(data)
            elif opcode in (0x1, 0x2):
                frames.append(data)
        return frames

    def _send_pong(self, payload: bytes) -> None:
        mask = os.urandom(4)
        n = min(len(payload), 125)
        hdr = bytes([0x8A, 0x80 | n]) + mask
        masked = bytes(payload[i] ^ mask[i & 3] for i in range(n))
        with self._lock:
            if self.sock is not None:
                self.sock.sendall(hdr + masked)


class RawUdpClient:
    """Zero-head-of-line-blocking UDP fast-path client (port 5050, WMM Voice QoS)."""

    def __init__(self, host: str, port: int = 5050):
        self.host = host
        self.port = port
        self.sock: socket.socket | None = None

    def connect(self) -> None:
        self.close()
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            # DSCP CS6 (0xC0) -> WMM Voice (AC_VO) for lowest Wi-Fi airtime latency
            s.setsockopt(socket.IPPROTO_IP, socket.IP_TOS, 0xC0)
        except OSError:
            pass
        s.setblocking(False)
        s.connect((self.host, self.port))
        self.sock = s

    def close(self) -> None:
        if self.sock is not None:
            try:
                # Notify Cardputer-ADV to immediately release sticks/buttons
                self.sock.send(b"\x55")
            except OSError:
                pass
            try:
                self.sock.close()
            except OSError:
                pass
            self.sock = None

    def send_binary(self, payload: bytes) -> None:
        if self.sock is None:
            raise ConnectionError("Not connected")
        try:
            self.sock.send(payload)
        except BlockingIOError:
            pass

    def poll_frames(self) -> list[bytes]:
        if self.sock is None:
            return []
        frames: list[bytes] = []
        while True:
            try:
                data = self.sock.recv(128)
                if data:
                    frames.append(data)
            except BlockingIOError:
                break
            except ConnectionRefusedError:
                # Transient ICMP port unreachable if Cardputer is rebooting
                break
        return frames


def discover_devices() -> tuple[list[evdev.InputDevice], list[evdev.InputDevice]]:
    gamepads: list[evdev.InputDevice] = []
    motions: list[evdev.InputDevice] = []
    for path in sorted(evdev.list_devices()):
        try:
            dev = evdev.InputDevice(path)
        except OSError:
            continue
        caps = dev.capabilities()
        keys = set(caps.get(ecodes.EV_KEY, []))
        abs_codes = {code for code, _ in caps.get(ecodes.EV_ABS, [])}
        props = set(dev.input_props())
        name_l = dev.name.lower()

        is_motion = (
            ecodes.INPUT_PROP_ACCELEROMETER in props
            or "motion sensor" in name_l
            or (
                {ecodes.ABS_X, ecodes.ABS_Y, ecodes.ABS_Z, ecodes.ABS_RX, ecodes.ABS_RY, ecodes.ABS_RZ}.issubset(abs_codes)
                and ecodes.BTN_SOUTH not in keys
            )
        )
        is_gamepad = (
            ecodes.BTN_SOUTH in keys
            and ecodes.ABS_X in abs_codes
            and ecodes.ABS_Y in abs_codes
            and not is_motion
        )
        if is_motion:
            motions.append(dev)
        elif is_gamepad:
            gamepads.append(dev)
        else:
            dev.close()
    return gamepads, motions


def match_motion_device(gp: evdev.InputDevice, motions: list[evdev.InputDevice]) -> evdev.InputDevice | None:
    if not motions:
        return None
    # Prefer same vendor/product and matching uniq/phys
    for m in motions:
        if m.info.vendor == gp.info.vendor and m.info.product == gp.info.product:
            if gp.uniq and m.uniq == gp.uniq:
                return m
    for m in motions:
        if m.info.vendor == gp.info.vendor and m.info.product == gp.info.product:
            return m
    return motions[0]


class ControllerState:
    def __init__(
        self,
        gp: evdev.InputDevice,
        motion: evdev.InputDevice | None,
        deadzone: float,
        square_scale: bool,
        rumble_scale: float = 1.0,
    ):
        self.gp = gp
        self.motion = motion
        self.deadzone = deadzone
        self.square_scale = square_scale
        self.rumble_scale = max(0.0, min(1.0, rumble_scale))
        self.lock = threading.Lock()

        self.buttons = 0
        self.raw_axes: dict[int, int] = {}
        self.axis_info: dict[int, evdev.AbsInfo] = {}
        for code, info in gp.capabilities().get(ecodes.EV_ABS, []):
            self.axis_info[code] = info
            self.raw_axes[code] = info.value

        # Determine right stick axis mapping (DualSense/DS4 use RX/RY; some pads use Z/RZ)
        self.rs_x_code = ecodes.ABS_RX if ecodes.ABS_RX in self.axis_info else ecodes.ABS_Z
        self.rs_y_code = ecodes.ABS_RY if ecodes.ABS_RY in self.axis_info else ecodes.ABS_RZ
        # Determine trigger axis mapping (DualSense/DS4 use Z/RZ; Xbox uses Z/RZ too when RX/RY are right stick)
        self.l2_code = ecodes.ABS_Z if ecodes.ABS_Z in self.axis_info and self.rs_x_code != ecodes.ABS_Z else ecodes.ABS_BRAKE
        self.r2_code = ecodes.ABS_RZ if ecodes.ABS_RZ in self.axis_info and self.rs_y_code != ecodes.ABS_RZ else ecodes.ABS_GAS

        self.accel_x = IMU_NEUTRAL
        self.accel_y = IMU_NEUTRAL
        self.accel_z = IMU_Z_FLAT
        self.gyro_z = IMU_NEUTRAL
        self.imu_active = False

        self.acc_res = {ecodes.ABS_X: 8192.0, ecodes.ABS_Y: 8192.0, ecodes.ABS_Z: 8192.0}
        self.gyro_res_y = 1024.0
        self.raw_imu: dict[int, int] = {
            ecodes.ABS_X: 0, ecodes.ABS_Y: 0, ecodes.ABS_Z: 0,
            ecodes.ABS_RX: 0, ecodes.ABS_RY: 0, ecodes.ABS_RZ: 0,
        }
        if motion is not None:
            for code, info in motion.capabilities().get(ecodes.EV_ABS, []):
                if code in (ecodes.ABS_X, ecodes.ABS_Y, ecodes.ABS_Z) and info.resolution > 0:
                    self.acc_res[code] = float(info.resolution)
                elif code == ecodes.ABS_RY and info.resolution > 0:
                    self.gyro_res_y = float(info.resolution)

        # Rumble support via FF_RUMBLE (independent strong + weak motors)
        self.ff_id = -1
        self.has_rumble = ecodes.FF_RUMBLE in gp.capabilities().get(ecodes.EV_FF, [])
        self._last_rumble = (0, 0)
        self._last_rumble_ts = 0.0

        self.btn_map = {
            ecodes.BTN_SELECT: BTN_SELECT,
            ecodes.BTN_THUMBL: BTN_L3,
            ecodes.BTN_THUMBR: BTN_R3,
            ecodes.BTN_START:  BTN_START,
            ecodes.BTN_DPAD_UP:    BTN_UP,
            ecodes.BTN_DPAD_RIGHT: BTN_RIGHT,
            ecodes.BTN_DPAD_DOWN:  BTN_DOWN,
            ecodes.BTN_DPAD_LEFT:  BTN_LEFT,
            ecodes.BTN_TL2:    BTN_L2,
            ecodes.BTN_TR2:    BTN_R2,
            ecodes.BTN_TL:     BTN_L1,
            ecodes.BTN_TR:     BTN_R1,
            ecodes.BTN_NORTH:  BTN_TRIANGLE,
            ecodes.BTN_EAST:   BTN_CIRCLE,
            ecodes.BTN_SOUTH:  BTN_CROSS,
            ecodes.BTN_WEST:   BTN_SQUARE,
            ecodes.BTN_MODE:   BTN_PS,
        }

        # Seed currently held keys
        for k in gp.active_keys():
            bit = self.btn_map.get(k)
            if bit:
                self.buttons |= bit

    def _norm_axis(self, code: int) -> float:
        info = self.axis_info.get(code)
        if not info or info.max == info.min:
            return 0.0
        val = self.raw_axes.get(code, (info.min + info.max) // 2)
        return max(-1.0, min(1.0, 2.0 * (val - info.min) / (info.max - info.min) - 1.0))

    def _norm_trigger(self, code: int) -> int:
        info = self.axis_info.get(code)
        if not info or info.max == info.min:
            return 0
        val = self.raw_axes.get(code, info.min)
        return clamp(255.0 * (val - info.min) / (info.max - info.min), 0, 255)

    def handle_gamepad_event(self, ev: evdev.InputEvent) -> None:
        with self.lock:
            if ev.type == ecodes.EV_KEY:
                bit = self.btn_map.get(ev.code)
                if bit:
                    if ev.value:
                        self.buttons |= bit
                    else:
                        self.buttons &= ~bit
            elif ev.type == ecodes.EV_ABS:
                self.raw_axes[ev.code] = ev.value
                if ev.code == ecodes.ABS_HAT0X:
                    self.buttons &= ~(BTN_LEFT | BTN_RIGHT)
                    if ev.value < 0:
                        self.buttons |= BTN_LEFT
                    elif ev.value > 0:
                        self.buttons |= BTN_RIGHT
                elif ev.code == ecodes.ABS_HAT0Y:
                    self.buttons &= ~(BTN_UP | BTN_DOWN)
                    if ev.value < 0:
                        self.buttons |= BTN_UP
                    elif ev.value > 0:
                        self.buttons |= BTN_DOWN

    def handle_motion_event(self, ev: evdev.InputEvent) -> None:
        if ev.type != ecodes.EV_ABS:
            return
        with self.lock:
            self.raw_imu[ev.code] = ev.value
            ax = self.raw_imu[ecodes.ABS_X]
            ay = self.raw_imu[ecodes.ABS_Y]
            az = self.raw_imu[ecodes.ABS_Z]
            gy = self.raw_imu[ecodes.ABS_RY]
            # Convert Linux hid-playstation IMU (+X right, +Y up, +Z toward player; RY=yaw) -> PS3 Sixaxis wire 10-bit
            # Genuine DS3 wire frame: X=+1g left-grip down, Y=-1g front down / +1g back down, Z=-1g flat face-up
            self.accel_x = clamp(512.0 + (ax / self.acc_res[ecodes.ABS_X]) * 113.0, 0, 1023)
            self.accel_y = clamp(512.0 - (az / self.acc_res[ecodes.ABS_Z]) * 113.0, 0, 1023)
            self.accel_z = clamp(512.0 - (ay / self.acc_res[ecodes.ABS_Y]) * 113.0, 0, 1023)
            self.gyro_z  = clamp(512.0 + (gy / self.gyro_res_y) * (123.0 / 90.0), 0, 1023)
            self.imu_active = True

    def build_packet(self, udp_seq: int | None = None) -> tuple[bytes, bytes, int, int, int, int]:
        with self.lock:
            lx, ly = map_stick(self._norm_axis(ecodes.ABS_X), self._norm_axis(ecodes.ABS_Y), self.deadzone, self.square_scale)
            rx, ry = map_stick(self._norm_axis(self.rs_x_code), self._norm_axis(self.rs_y_code), self.deadzone, self.square_scale)
            l2 = self._norm_trigger(self.l2_code)
            r2 = self._norm_trigger(self.r2_code)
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
        if not self.has_rumble or self.rumble_scale <= 0.0:
            return
        now = time.monotonic()
        pair = (large_0_255, small_0_255)
        if pair == self._last_rumble:
            if pair == (0, 0) or (now - self._last_rumble_ts) < 0.8:
                return
        self._last_rumble = pair
        self._last_rumble_ts = now
        try:
            if large_0_255 == 0 and small_0_255 == 0:
                if self.ff_id >= 0:
                    self.gp.write(ecodes.EV_FF, self.ff_id, 0)
                return
            strong = min(65535, int(large_0_255 * 65535 * self.rumble_scale / 255))
            weak = min(65535, int(small_0_255 * 65535 * self.rumble_scale / 255))
            rumble = ff.Rumble(strong_magnitude=strong, weak_magnitude=weak)
            eff = ff.Effect(
                ecodes.FF_RUMBLE, self.ff_id, 0,
                ff.Trigger(0, 0),
                ff.Replay(1500, 0),
                ff.EffectType(ff_rumble_effect=rumble),
            )
            self.ff_id = self.gp.upload_effect(eff)
            self.gp.write(ecodes.EV_FF, self.ff_id, 1)
        except OSError:
            pass


def switch_mode(host: str, port: int, mode: str) -> None:
    url = f"http://{host}:{port}/api/mode"
    body = json.dumps({"mode": mode}).encode("utf-8")
    req = urllib.request.Request(url, data=body, headers={"Content-Type": "application/json"}, method="POST")
    with urllib.request.urlopen(req, timeout=3.0) as resp:
        print(f"Switched PocketPad-ADV mode -> {mode} ({resp.status})")


def main() -> int:
    ap = argparse.ArgumentParser(description="PocketPad-ADV low-latency controller + Sixaxis gyro bridge")
    ap.add_argument("host", nargs="?", help="PocketPad-ADV IP address (e.g. 192.168.1.142)")
    ap.add_argument("--transport", choices=["udp", "ws"], default="udp", help="Transport: udp (default, lowest latency) or ws")
    ap.add_argument("--port", type=int, default=80, help="HTTP/WS port (default: 80)")
    ap.add_argument("--udp-port", type=int, default=5050, help="UDP fast-path port (default: 5050)")
    ap.add_argument("--device", help="Explicit gamepad evdev path (e.g. /dev/input/event15)")
    ap.add_argument("--motion", help="Explicit motion sensor evdev path")
    ap.add_argument("--no-gyro", action="store_true", help="Disable Sixaxis IMU/gyro forwarding")
    ap.add_argument("--no-rumble", action="store_true", help="Disable controller vibration/rumble feedback")
    ap.add_argument("--rumble-scale", type=float, default=1.0, help="Rumble intensity scale 0.0..1.0 (default: 1.0)")
    ap.add_argument("--deadzone", type=float, default=0.08, help="Radial stick deadzone 0..0.4 (default: 0.08)")
    ap.add_argument("--no-square", action="store_true", help="Disable circular-to-DS3-square outer scaling")
    ap.add_argument("--rate", type=int, default=250, help="Max poll/send rate in Hz (default: 250)")
    ap.add_argument("--list", action="store_true", help="List detected gamepads & motion sensors and exit")
    ap.add_argument("--switch-mode", choices=["ps3", "x360"], help="Switch PocketPad-ADV USB mode and exit")
    args = ap.parse_args()

    if IS_WINDOWS:
        from win_input import WinControllerState, discover_windows_devices

        win_devs = discover_windows_devices()
        if args.list:
            print("Windows Controllers:")
            for d in win_devs:
                print(f"  {d.path}  {d.name}")
            return 0
        if not args.host:
            ap.error("host IP is required (or pass --list)")
        if args.switch_mode:
            switch_mode(args.host, args.port, args.switch_mode)
            return 0
        if not win_devs:
            print("No XInput or DualSense/DS4 controller detected on Windows.", file=sys.stderr)
            return 1
        chosen = win_devs[0]
        if args.device:
            for d in win_devs:
                if d.path == args.device:
                    chosen = d
                    break
        print(f"Gamepad : {chosen.name} ({chosen.path})")
        use_udp = (args.transport == "udp")
        print(f"Target  : {'udp' if use_udp else 'ws'}://{args.host}:{args.udp_port if use_udp else args.port} @ {args.rate} Hz")
        rumble_scale = 0.0 if args.no_rumble else args.rumble_scale
        state = WinControllerState(chosen, args.deadzone, not args.no_square, rumble_scale=rumble_scale)
        stop_ev = threading.Event()
        signal.signal(signal.SIGINT, lambda *_: stop_ev.set())
        signal.signal(signal.SIGTERM, lambda *_: stop_ev.set())

        def win_input_loop() -> None:
            while not stop_ev.is_set():
                try:
                    state.poll_input()
                except OSError as exc:
                    print(f"\n{exc}", file=sys.stderr)
                    stop_ev.set()
                    return
                time.sleep(0.004)

        t_in = threading.Thread(target=win_input_loop, daemon=True)
        t_in.start()
    else:
        gamepads, motions = discover_devices()
        if args.list:
            print("Gamepads:")
            for d in gamepads:
                print(f"  {d.path}  [{d.info.vendor:04x}:{d.info.product:04x}]  {d.name}")
            print("Motion Sensors:")
            for d in motions:
                print(f"  {d.path}  [{d.info.vendor:04x}:{d.info.product:04x}]  {d.name}")
            return 0

        if not args.host:
            ap.error("host IP is required (or pass --list)")

        if args.switch_mode:
            switch_mode(args.host, args.port, args.switch_mode)
            return 0

        if args.device:
            gp = evdev.InputDevice(args.device)
        else:
            if not gamepads:
                print("No gamepad found in /dev/input/event*. Pair or plug in a controller first.", file=sys.stderr)
                return 1
            gp = gamepads[0]

        motion = None
        if not args.no_gyro:
            if args.motion:
                motion = evdev.InputDevice(args.motion)
            else:
                motion = match_motion_device(gp, motions)

        print(f"Gamepad : {gp.path} ({gp.name})")
        if motion:
            print(f"Motion  : {motion.path} ({motion.name})")
        else:
            print("Motion  : None (buttons + sticks only)")
        use_udp = (args.transport == "udp")
        if use_udp:
            print(f"Target  : udp://{args.host}:{args.udp_port} @ {args.rate} Hz (deadzone={args.deadzone:.2f}, WMM VO)")
        else:
            print(f"Target  : ws://{args.host}:{args.port}/ws @ {args.rate} Hz (deadzone={args.deadzone:.2f})")

        rumble_scale = 0.0 if args.no_rumble else args.rumble_scale
        state = ControllerState(gp, motion, args.deadzone, not args.no_square, rumble_scale=rumble_scale)
        stop_ev = threading.Event()
        signal.signal(signal.SIGINT, lambda *_: stop_ev.set())
        signal.signal(signal.SIGTERM, lambda *_: stop_ev.set())

        # Background evdev reader thread
        def input_loop() -> None:
            fds = {gp.fd: gp}
            if motion is not None:
                fds[motion.fd] = motion
            while not stop_ev.is_set():
                r, _, _ = select.select(list(fds.keys()), [], [], 0.05)
                for fd in r:
                    dev = fds[fd]
                    try:
                        for ev in dev.read():
                            if dev is gp:
                                state.handle_gamepad_event(ev)
                            else:
                                state.handle_motion_event(ev)
                    except OSError:
                        stop_ev.set()
                        return

        t_in = threading.Thread(target=input_loop, daemon=True)
        t_in.start()

    client: RawUdpClient | RawWebSocket = RawUdpClient(args.host, args.udp_port) if use_udp else RawWebSocket(args.host, args.port)
    period = 1.0 / max(10, min(1000, args.rate))
    last_body = b""
    last_sent = 0.0
    last_ping = 0.0
    ping_sent = 0.0
    ping_token = 0
    udp_seq = 0
    rtt_ms = -1
    usb_ok = False
    leds = 0
    tx_count = 0
    hz_time = time.monotonic()

    while not stop_ev.is_set():
        try:
            client.connect()
            print(f"Connected to PocketPad-ADV ({'UDP' if use_udp else 'WS'})!")
            last_body = b""
            while not stop_ev.is_set():
                now = time.monotonic()
                pkt, body, lx, ly, rx, ry = state.build_packet(udp_seq if use_udp else None)
                if body != last_body or (now - last_sent) >= 0.04:
                    client.send_binary(pkt)
                    if use_udp:
                        udp_seq = (udp_seq + 1) & 0xFFFF
                    last_body = body
                    last_sent = now
                    tx_count += 1

                if (now - last_ping) >= 1.0:
                    ping_token = (ping_token + 1) & 0xFFFFFFFF
                    ping_sent = now
                    last_ping = now
                    if use_udp:
                        client.send_binary(struct.pack("<BI", 0x50, ping_token))
                    else:
                        client.send_binary(b"\x50")

                latest_rumble: tuple[int, int] | None = None
                for frame in client.poll_frames():
                    if len(frame) >= 4 and frame[0] == 0x44:
                        if use_udp and len(frame) >= 9:
                            tok = struct.unpack("<I", frame[5:9])[0]
                            if tok == ping_token and ping_sent > 0:
                                rtt_ms = int(round((time.monotonic() - ping_sent) * 1000))
                                ping_sent = 0.0
                        elif not use_udp and ping_sent > 0:
                            rtt_ms = int(round((time.monotonic() - ping_sent) * 1000))
                            ping_sent = 0.0
                        usb_ok = (frame[1] & 1) != 0
                        leds = frame[2]
                        r_large = frame[3]
                        r_small = frame[4] if len(frame) >= 5 else 0
                        latest_rumble = (r_large, r_small)

                if latest_rumble is not None:
                    state.set_rumble(latest_rumble[0], latest_rumble[1])
                elif state._last_rumble != (0, 0):
                    # Keep sustained rumble refreshed while active
                    state.set_rumble(state._last_rumble[0], state._last_rumble[1])

                if (now - hz_time) >= 1.0:
                    p_str = "".join(f"P{i+1}" for i in range(4) if leds & (1 << i)) or "--"
                    imu_str = f"X:{state.accel_x} Y:{state.accel_y} Z:{state.accel_z} G:{state.gyro_z}" if state.imu_active else "OFF"
                    proto = "UDP" if use_udp else "WS"
                    sys.stdout.write(
                        f"\r{proto}:{rtt_ms:2d}ms | USB:{'OK' if usb_ok else 'NO'} | {p_str:4s} | {tx_count:3d} Hz | "
                        f"L:{lx:3d},{ly:3d} R:{rx:3d},{ry:3d} | IMU:{imu_str:24s}"
                    )
                    sys.stdout.flush()
                    tx_count = 0
                    hz_time = now

                time.sleep(period)
        except (OSError, ConnectionError) as exc:
            state.set_rumble(0, 0)
            client.close()
            if not stop_ev.is_set():
                sys.stdout.write(f"\rDisconnected ({exc}); retrying in 1s...                    ")
                sys.stdout.flush()
                time.sleep(1.0)

    state.set_rumble(0, 0)
    client.close()
    print("\nStopped.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
