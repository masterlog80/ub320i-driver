# SPDX-License-Identifier: GPL-2.0-or-later
"""pyusb transport for the UB320-i (control requests and the bulk reader)."""
from __future__ import annotations

import errno
import importlib
import queue
import sys
import threading
from pathlib import Path
from typing import Optional

from .protocol import VENDOR_IN, DeviceGone, Req

WARM = (0x1B80, 0xB320)
COLD = (0x1738, 0x5211)
BULK_IN = 0x81
BULK_SIZE = 4096
CONTROL_TIMEOUT_MS = 2000
READ_TIMEOUT_MS = 500
READ_ERROR_PAUSE_S = 0.02   # between failed reads: 50 in a row then take ~1 s, not microseconds

REPO_ROOT = Path(__file__).resolve().parents[2]


def _usb():
    try:
        import usb.core
        import usb.util
    except ImportError as exc:  # pragma: no cover - environment dependent
        raise SystemExit("pyusb is required: apt install python3-usb  or  pip install pyusb") from exc
    return usb.core, usb.util


def ensure_warm(firmware: Optional[Path] = None, wait: float = 20.0,
                log=print) -> None:
    """Make sure the tuner runs its firmware (1b80:b320), uploading it if cold."""
    usb_core, _ = _usb()
    if usb_core.find(idVendor=WARM[0], idProduct=WARM[1]) is not None:
        return
    firmware = Path(firmware) if firmware else REPO_ROOT / "firmware" / "ub320i.fw"
    if not firmware.is_file():
        raise SystemExit(f"firmware image not found: {firmware}")
    sys.path.insert(0, str(REPO_ROOT))
    try:
        loader = importlib.import_module("load_firmware")
    except ImportError as exc:
        raise SystemExit("load_firmware.py not found next to the repository root") from exc
    log(f"cold tuner: uploading {firmware}")
    if loader.main([str(firmware), "--wait", str(wait)]) != 0:
        raise SystemExit("firmware upload failed")


class UsbDevice:
    def __init__(self, detach: bool = False, log=print):
        self.detach = detach
        self.log = log
        self.dev = None
        self._thread: Optional[threading.Thread] = None
        self._stop = threading.Event()
        self.chunks: "queue.Queue[bytes]" = queue.Queue(maxsize=2048)
        self.bulk_bytes = 0
        self.bulk_errors = 0
        self.gone = False

    # -------------------------------------------------------------- lifecycle
    def open(self) -> None:
        usb_core, usb_util = _usb()
        dev = usb_core.find(idVendor=WARM[0], idProduct=WARM[1])
        if dev is None:
            raise SystemExit("warm UB320-i (1b80:b320) not found")
        try:
            if dev.is_kernel_driver_active(0):
                if not self.detach:
                    raise SystemExit(
                        "the kernel driver (ub320i_fw) is bound to the tuner. Stop it first "
                        "(systemctl stop ub320i-dvb && rmmod ub320i_fw) or pass --detach.")
                dev.detach_kernel_driver(0)
        except NotImplementedError:  # pragma: no cover - platform specific
            pass
        try:
            dev.set_configuration()
        except usb_core.USBError:
            pass  # already configured
        usb_util.claim_interface(dev, 0)
        self.dev = dev

    def close(self) -> None:
        self.stop_reader()
        if self.dev is not None:
            _, usb_util = _usb()
            try:
                usb_util.release_interface(self.dev, 0)
                usb_util.dispose_resources(self.dev)
            except Exception:  # noqa: BLE001 - best effort on shutdown
                pass
            self.dev = None

    # ---------------------------------------------------------------- control
    def ctrl_in(self, req: Req) -> Optional[bytes]:
        usb_core, _ = _usb()
        try:
            data = self.dev.ctrl_transfer(VENDOR_IN, req.request, req.value,
                                          req.index, req.length,
                                          timeout=CONTROL_TIMEOUT_MS)
            return bytes(data)
        except usb_core.USBError as exc:
            if exc.errno in (errno.ENODEV, errno.ESHUTDOWN):
                self.gone = True
                raise DeviceGone() from exc
            return None  # soft failure: timeout, stall, babble

    # ------------------------------------------------------------------- bulk
    def start_reader(self) -> None:
        if self._thread is not None:
            return
        self._stop.clear()
        self._thread = threading.Thread(target=self._read_loop, daemon=True)
        self._thread.start()

    def stop_reader(self) -> None:
        self._stop.set()
        if self._thread is not None:
            self._thread.join(timeout=READ_TIMEOUT_MS / 1000.0 + 2.0)
            self._thread = None

    def _read_loop(self) -> None:
        usb_core, _ = _usb()
        failures = 0                    # consecutive; bulk_errors keeps the total
        while not self._stop.is_set():
            try:
                data = self.dev.read(BULK_IN, BULK_SIZE, timeout=READ_TIMEOUT_MS)
            except usb_core.USBError as exc:
                if exc.errno in (errno.ETIMEDOUT, 110):
                    continue
                if exc.errno in (errno.ENODEV, errno.ESHUTDOWN):
                    self.gone = True
                    return
                self.bulk_errors += 1
                failures += 1
                if failures > 50:       # unusable: let the service restart
                    self.gone = True
                    return
                # Pause so a brief USB hiccup (a reset, a babble) can pass before we give up;
                # Event.wait keeps shutdown prompt.
                self._stop.wait(READ_ERROR_PAUSE_S)
                continue
            failures = 0
            if len(data):
                self.bulk_bytes += len(data)
                try:
                    self.chunks.put(bytes(data), timeout=1.0)
                except queue.Full:
                    self.bulk_errors += 1
