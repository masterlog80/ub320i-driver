# SPDX-License-Identifier: GPL-2.0-or-later
"""UB320-i control-request sequences, as pure generators (no USB here).

Each function is a generator that yields ``Req`` / ``Delay`` / ``Action`` items
and receives the device's response bytes (or None for a soft failure) from the
runner via ``send``. Sequences are ports of the verified Linux kernel driver
(kernel/ub320i_*.h); every request encoding was checked against the committed
Windows capture by tests/test_ub320i_userspace_protocol.py.

All requests are vendor control IN transfers (bmRequestType 0xC0).
"""
from __future__ import annotations

from typing import Callable, Generator, NamedTuple, Optional

VENDOR_IN = 0xC0

REQ_I2C_READ = 0x02
REQ_I2C_WRITE = 0x03
REQ_BRIDGE_READ = 0x04
REQ_BRIDGE_WRITE = 0x05
REQ_CHANNEL_START = 0x06
REQ_CHANNEL_STOP = 0x07
REQ_GPIO = 0x08
REQ_FILTER_RESET = 0x09
REQ_OPAQUE_0A = 0x0A
REQ_OPAQUE_12 = 0x12
REQ_PARAMETER = 0x13
REQ_I2C_WRITE_NO_STOP = 0x14
REQ_REGISTER_READ = 0x17

RETRY_ATTEMPTS = 10
RETRY_DELAY_MS = 10

# Transport timing taken from the kernel driver.
ARM_VALUE = 0xFFFF
ARM_COUNT = 3
ARM_GAP_MS = 16
TUNER_SETTLE_MS = 30


class Req(NamedTuple):
    name: str
    request: int
    value: int
    index: int
    length: int


class Delay(NamedTuple):
    ms: int


class Action(NamedTuple):
    name: str


Seq = Generator[object, Optional[bytes], object]


class DeviceGone(Exception):
    """The device disappeared; never retried."""


# --------------------------------------------------------------------- runner
def drive(gen: Seq, ctrl_in: Callable[[Req], Optional[bytes]],
          sleep: Callable[[float], None],
          on_action: Optional[Callable[[str], None]] = None):
    """Run a sequence generator against a transport; return its return value."""
    resp: Optional[bytes] = None
    try:
        item = gen.send(None)
        while True:
            if isinstance(item, Req):
                resp = ctrl_in(item)
            elif isinstance(item, Delay):
                sleep(item.ms / 1000.0)
                resp = None
            elif isinstance(item, Action):
                if on_action:
                    on_action(item.name)
                resp = None
            else:
                raise TypeError(f"unknown sequence item {item!r}")
            item = gen.send(resp)
    except StopIteration as stop:
        return stop.value


# ------------------------------------------------------------ request builders
def gpio_req(value: int, mask: int) -> Req:
    return Req(f"gpio {value:02x}/{mask:02x}", REQ_GPIO,
               (mask << 8) | value, 0, 1)


def i2c_read_req(addr: int, reg: int, index: int = 0, length: int = 1) -> Req:
    return Req(f"i2c read {addr:02x}:{reg:02x}", REQ_I2C_READ,
               (reg << 8) | addr, index, length + 1)


def i2c_write_req(request: int, addr: int, reg: int, data: bytes) -> Req:
    index = data[0] | ((data[1] << 8) if len(data) > 1 else 0)
    return Req(f"i2c write {addr:02x}:{reg:02x}", request,
               (reg << 8) | addr, index, len(data) + 1)


def bridge_read_req(reg: int, length: int = 1) -> Req:
    return Req(f"bridge read {reg:02x}", REQ_BRIDGE_READ, reg, 0, length + 1)


def bridge_write_req(reg: int, data: bytes) -> Req:
    index = data[1] if len(data) > 1 else 0
    return Req(f"bridge write {reg:02x}", REQ_BRIDGE_WRITE,
               (data[0] << 8) | reg, index, len(data) + 1)


def parameter_req(value: int) -> Req:
    return Req(f"param {value:04x}", REQ_PARAMETER, value, 0, 1)


def parameter_low_byte(slot: int) -> int:
    """Slot ids on the wire: 4-bit bit-reversal of the slot, shifted left by 1."""
    rev = int(f"{slot:04b}"[::-1], 2)
    return rev << 1


# ------------------------------------------------------------- generic pieces
def _ok(resp: Optional[bytes], length: int) -> bool:
    return resp is not None and len(resp) == length and resp[0] == 1


def i2c_write(request: int, addr: int, reg: int, data: bytes) -> Seq:
    """10-attempt, 10 ms retry wrapper; returns True on success."""
    req = i2c_write_req(request, addr, reg, data)
    for attempt in range(RETRY_ATTEMPTS):
        resp = yield req
        if _ok(resp, req.length):
            return True
        if attempt + 1 < RETRY_ATTEMPTS:
            yield Delay(RETRY_DELAY_MS)
    return False


def i2c_write_gated(addr: int, reg: int, data: bytes) -> Seq:
    """Write behind the 0xEE:02 gate (open = 0x14, close = 0x03)."""
    if not (yield from i2c_write(REQ_I2C_WRITE_NO_STOP, 0xEE, 0x02, b"\x01")):
        return False
    wrote = yield from i2c_write(REQ_I2C_WRITE, addr, reg, data)
    closed = yield from i2c_write(REQ_I2C_WRITE, 0xEE, 0x02, b"\x00")
    return bool(wrote and closed)


def i2c_read_retry(addr: int, reg: int, index: int = 0, length: int = 1) -> Seq:
    """Returns the data bytes (status stripped) or None."""
    req = i2c_read_req(addr, reg, index, length)
    for attempt in range(RETRY_ATTEMPTS):
        resp = yield req
        if _ok_read(resp, req.length):
            return bytes(resp[1:])
        if attempt + 1 < RETRY_ATTEMPTS:
            yield Delay(RETRY_DELAY_MS)
    return None


def _ok_read(resp: Optional[bytes], length: int) -> bool:
    return resp is not None and len(resp) == length and resp[0] == 1


# -------------------------------------------------------------------- startup
def read_chip_id() -> Seq:
    """Returns the device type byte (0x11 for the UB320-i) or None."""
    resp = yield Req("chip id", REQ_REGISTER_READ, 0x0002, 0, 3)
    if resp is not None and len(resp) == 3 and resp[0] == 1:
        return resp[1]
    return None


def gpio(value: int, mask: int) -> Seq:
    resp = yield gpio_req(value, mask)
    return None if resp is None or len(resp) != 1 else resp[0]


def gpio_mode(nonzero: bool) -> Seq:
    if nonzero:
        yield from gpio(0x00, 0x0C)
        yield Delay(80)
        yield from gpio(0xF4, 0xF4)
        yield Delay(100)
    else:
        yield from gpio(0x00, 0x04)
        yield Delay(30)
        yield from gpio(0x00, 0xF0)


def type11_pulse() -> Seq:
    for value in (0xFF, 0x00, 0xFF):
        yield from gpio(value, 0x10)
        yield Delay(50)


def capability_probe() -> Seq:
    """Expected to fail on this chip (reply 00 11); never aborts startup."""
    data = yield from i2c_read_retry(0x5A, 0x09)
    return data is not None


EE_INIT = (
    (0x01, 0x01), (0x05, 0x01), (0x06, 0x70), (0x4D, 0x08), (0xA1, 0x40),
    (0xA5, 0x4C), (0xAC, 0x01), (0xAD, 0x00), (0xAE, 0x43), (0xAF, 0x03),
    (0xB9, 0xD9), (0xBD, 0xE9), (0xC0, 0x1C), (0xC4, 0x20), (0xC5, 0x03),
    (0x08, 0x29), (0x09, 0x11), (0x01, 0x02), (0x15, 0x00),
)
TUNER_INIT = (
    (0x00, 0x10), (0x01, 0xF1), (0x02, 0xD8), (0x03, 0x9D),
    (0x04, 0x09), (0x05, 0x70), (0x06, 0x67), (0x07, 0xA0),
)
TUNER_ADDR = 0xC0


def secondary_helper() -> Seq:
    """19 EE writes (sleeps after the 1st and 18th), then 8 gated tuner writes."""
    for i, (reg, value) in enumerate(EE_INIT):
        if not (yield from i2c_write(REQ_I2C_WRITE, 0xEE, reg, bytes([value]))):
            return False
        if i in (0, 17):
            yield Delay(10)
    for reg, value in TUNER_INIT:
        if not (yield from i2c_write_gated(TUNER_ADDR, reg, bytes([value]))):
            return False
    return True


def startup() -> Seq:
    """The captured GPIO/capability/helper startup; returns a small report."""
    report = {"helper_calls": 0, "recovery": False, "capability": False,
              "ok": False}
    yield from gpio_mode(True)
    yield from type11_pulse()
    report["capability"] = yield from capability_probe()
    report["helper_calls"] = 1
    if (yield from secondary_helper()):
        report["ok"] = True
        return report
    report["recovery"] = True
    yield from gpio_mode(False)
    yield from gpio(0x08, 0x08)
    yield Delay(200)
    yield from gpio_mode(True)
    report["helper_calls"] = 2
    if (yield from secondary_helper()):
        report["ok"] = True
        return report
    yield from gpio_mode(False)
    return report


# ---------------------------------------------------------------------- tuner
CHANNEL_FIRST, CHANNEL_LAST = 13, 68


def channel_khz(channel: int) -> int:
    return 473000 + 6000 * (channel - CHANNEL_FIRST)


def channel_registers(channel: int):
    """(reg5, reg6, reg7) for a UHF channel (formula verified against all 56
    table entries of the Windows driver)."""
    if not CHANNEL_FIRST <= channel <= CHANNEL_LAST:
        raise ValueError(f"channel must be {CHANNEL_FIRST}-{CHANNEL_LAST}")
    divider = 0x67A0 + 336 * (channel - CHANNEL_FIRST)
    return 0x70, divider >> 8, divider & 0xFF


def tune(channel: int) -> Seq:
    """Program one channel; returns True when all writes were accepted."""
    for reg, value in zip((0x05, 0x06, 0x07), channel_registers(channel)):
        if not (yield from i2c_write_gated(TUNER_ADDR, reg, bytes([value]))):
            return False
    yield Delay(TUNER_SETTLE_MS)
    return (yield from i2c_write(REQ_I2C_WRITE, 0xEE, 0x01, b"\x02"))


def lock_status() -> Seq:
    """Returns the raw EE:32 byte, or None. Lock means (raw & 0x0A) == 0x0A."""
    data = yield from i2c_read_retry(0xEE, 0x32)
    return None if data is None else data[0]


def has_lock(raw: Optional[int]) -> bool:
    return raw is not None and (raw & 0x0A) == 0x0A


# --------------------------------------------------------------- signal quality
_Q0_THRESHOLDS = (0x32, 0x37, 0x3B, 0x3E, 0x47, 0x51, 0x55, 0x5D, 0x63, 0x65,
                  0x6F, 0x74, 0x7D, 0x83, 0x89, 0x92, 0x9A, 0xA1, 0xA5, 0xAD,
                  0xB1, 0xBA, 0xBD)
_Q0_VALUES = (0x58, 0x52, 0x4C, 0x46, 0x40, 0x3A, 0x34, 0x2E, 0x28, 0x22, 0x1C,
              0x16, 0x10, 0x0A, 0x09, 0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02)
_Q1_THRESHOLDS = (0x21, 0x24, 0x26, 0x28, 0x2A, 0x2C, 0x2D, 0x2E, 0x30, 0x31,
                  0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3A)
_Q1_VALUES = (0x58, 0x52, 0x4C, 0x46, 0x40, 0x3A, 0x34, 0x2E, 0x28, 0x22, 0x1C,
              0x16, 0x10, 0x0A, 0x08, 0x07, 0x06, 0x05)


def quality_from_raw(alternate_mode: bool, raw: int) -> int:
    """0..100 value from the Windows driver's calibration tables (not dB)."""
    thresholds = _Q1_THRESHOLDS if alternate_mode else _Q0_THRESHOLDS
    values = _Q1_VALUES if alternate_mode else _Q0_VALUES
    if raw < thresholds[0]:
        return 100
    if raw >= thresholds[-1]:
        return 0
    for i, value in enumerate(values):
        if thresholds[i] <= raw < thresholds[i + 1]:
            return value
    return 0


def quality() -> Seq:
    """Returns (locked, quality 0..100, lock_raw); quality is 0 when not locked."""
    raw = yield from lock_status()
    if not has_lock(raw):
        return (False, 0, raw)
    status = []
    for reg in (0x20, 0x21, 0x22, 0xD8, 0xD9):
        data = yield from i2c_read_retry(0xEE, reg)
        if data is None:
            return (True, 0, raw)
        status.append(data[0])
    alternate = bool(status[1] & 0x04)
    value = ((status[3] & 0x03) << 8) | status[4]
    return (True, quality_from_raw(alternate, value), raw)


# --------------------------------------------------------------------- stream
def _status_ok(resp: Optional[bytes]) -> bool:
    return resp is not None and len(resp) >= 1 and resp[0] == 1


def bridge_update_control(set_mask: int, clear_mask: int) -> Seq:
    """Read-modify-write of bridge register 0x40."""
    resp = yield bridge_read_req(0x40)
    if not (resp is not None and len(resp) == 2 and resp[0] == 1):
        return False
    new = (resp[1] & ~clear_mask & 0xFF) | set_mask
    resp = yield bridge_write_req(0x40, bytes([new]))
    return resp is not None and len(resp) == 2 and resp[0] == 1


def prepare_filter() -> Seq:
    """Channel-0 filter preparation (reset, TS input, PID masks, opaque 0x0A)."""
    resp = yield Req("filter reset ch0 mode1", REQ_FILTER_RESET, 0x0100, 0, 1)
    if not _status_ok(resp):
        return False
    if not (yield from bridge_update_control(0x03, 0x00)):
        return False
    for reg in (0x41, 0x43):
        resp = yield bridge_write_req(reg, b"\x1f\xff")
        if not (resp is not None and len(resp) == 3 and resp[0] == 1):
            return False
    resp = yield Req("opaque 0x0a", REQ_OPAQUE_0A, 0, 0, 1)
    return _status_ok(resp)


def write_parameters(high_bytes: bytes) -> Seq:
    """16 slot writes (wValue = value << 8 | slot id) plus 4 repeats of the last."""
    if len(high_bytes) != 16:
        raise ValueError("need exactly 16 parameter bytes")
    for slot in range(16):
        resp = yield parameter_req((high_bytes[slot] << 8) | parameter_low_byte(slot))
        if not _status_ok(resp):
            return False
    for _ in range(4):
        resp = yield parameter_req((high_bytes[15] << 8) | parameter_low_byte(15))
        if not _status_ok(resp):
            return False
    return True


def arm() -> Seq:
    """Captured post-start arming: 3 x 0x13 0xFFFF, 16 ms apart."""
    for i in range(ARM_COUNT):
        if i:
            yield Delay(ARM_GAP_MS)
        resp = yield parameter_req(ARM_VALUE)
        if not _status_ok(resp):
            return False
    return True


class StreamStartError(Exception):
    pass


def stream_start(high_bytes: bytes) -> Seq:
    """Full start sequence in the captured order. The reader thread must be
    running before channel start, signalled by Action('start_reader')."""
    if not (yield from prepare_filter()):
        raise StreamStartError("filter preparation failed")
    resp = yield Req("opaque 0x12", REQ_OPAQUE_12, 0, 0, 1)
    if not _status_ok(resp):
        raise StreamStartError("opaque 0x12 failed")
    if not (yield from write_parameters(high_bytes)):
        raise StreamStartError("session parameter write failed")
    yield Action("start_reader")
    resp = yield Req("channel start", REQ_CHANNEL_START, 0, 0, 1)
    if not _status_ok(resp):
        raise StreamStartError("channel start failed")
    if not (yield from bridge_update_control(0x08, 0x00)):
        raise StreamStartError("filter run enable failed")
    if not (yield from arm()):
        raise StreamStartError("stream arming failed")


def stream_stop() -> Seq:
    """Best-effort stop: channel stop (0x07), then the reader is stopped."""
    yield Req("channel stop", REQ_CHANNEL_STOP, 0, 0, 1)
    yield Action("stop_reader")


# ---------------------------------------------------------------- fake device
class FakeDevice:
    """Canned responses for dry runs and tests; records every request."""

    def __init__(self, lock_after: int = 1):
        self.requests: list[Req] = []
        self.regs = {0x40: 0x04}
        # EE-register values for the signal-quality reads (D8/D9 = raw measure).
        self.ee_regs = {0x20: 0x00, 0x21: 0x00, 0x22: 0x00, 0xD8: 0x00, 0xD9: 0x20}
        self.lock_after = lock_after
        self._lock_reads = 0

    def __call__(self, req: Req) -> Optional[bytes]:
        self.requests.append(req)
        r, v, n = req.request, req.value, req.length
        if r == REQ_REGISTER_READ:
            return bytes([1, 0x11, 0x52])
        if r == REQ_GPIO:
            return bytes([0xF7])
        if r == REQ_I2C_READ:
            if v == 0x095A:  # capability probe fails on this chip: 00 11
                return bytes([0x00, 0x11])
            if v == 0x32EE:
                self._lock_reads += 1
                return bytes([1, 0x0A if self._lock_reads >= self.lock_after else 0x02])
            if (v & 0xFF) == 0xEE and (v >> 8) in self.ee_regs:
                return bytes([1, self.ee_regs[v >> 8]])
            return bytes([1] + [0] * (n - 1))
        if r == REQ_BRIDGE_READ:
            return bytes([1, self.regs.get(v & 0xFF, 0)])
        if r == REQ_BRIDGE_WRITE:
            reg, data0 = v & 0xFF, v >> 8
            if n == 2:
                self.regs[reg] = data0
                return bytes([1, data0])
            return bytes([1, data0, req.index & 0xFF])
        return bytes([1] + [0] * (n - 1))
