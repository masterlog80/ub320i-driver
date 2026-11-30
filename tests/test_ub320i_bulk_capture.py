#!/usr/bin/env python3
"""Extract the captured UB320-i bulk-IN payload and test the C record framer.

Only the Python standard library is used. The C harness receives the exact
concatenation of successful USBPcap bulk-IN completion payloads on stdin.
"""

from __future__ import annotations

import pathlib
import struct
import subprocess

from ub320i_capture_crypto import validate_decrypted_capture
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
CAPTURE = ROOT / "capture" / "ub320i-full-session.pcapng"
HARNESS = ROOT / "tests" / "test_ub320i_bulk_framer_capture"

DLT_USBPCAP = 249
USBPCAP_TRANSFER_BULK = 3
USBPCAP_INFO_PDO_TO_FDO = 1
TARGET_BUS = 1
TARGET_DEVICE_ADDRESS = 8
TARGET_ENDPOINT_IN = 0x81

EXPECTED_COMPLETIONS = 866
EXPECTED_4096_COMPLETIONS = 865
EXPECTED_2048_COMPLETIONS = 1
EXPECTED_SUCCESS_COMPLETIONS = 865
EXPECTED_CANCELLED_COMPLETIONS_WITH_DATA = 1
EXPECTED_BYTES = 3_545_088


def iter_pcapng(path: pathlib.Path):
    with path.open("rb") as capture:
        endian = None
        interfaces = []
        block_index = 0

        while True:
            header = capture.read(8)
            if not header:
                break
            if len(header) != 8:
                raise ValueError(f"truncated pcapng block header at block {block_index}")

            block_type_raw = header[:4]
            if block_type_raw == b"\x0a\x0d\x0d\x0a":
                body_prefix = capture.read(4)
                if len(body_prefix) != 4:
                    raise ValueError("truncated Section Header Block byte-order magic")
                if body_prefix == b"\x4d\x3c\x2b\x1a":
                    endian = "<"
                elif body_prefix == b"\x1a\x2b\x3c\x4d":
                    endian = ">"
                else:
                    raise ValueError(f"unsupported pcapng byte-order magic: {body_prefix.hex()}")

                block_type = 0x0A0D0D0A
                total_length = struct.unpack(endian + "I", header[4:8])[0]
                remaining = total_length - 16
                if remaining < 0:
                    raise ValueError("invalid Section Header Block length")
                body_rest = capture.read(remaining)
                trailer = capture.read(4)
                if len(body_rest) != remaining or len(trailer) != 4:
                    raise ValueError("truncated Section Header Block")
                if struct.unpack(endian + "I", trailer)[0] != total_length:
                    raise ValueError("Section Header Block length trailer mismatch")
                block_index += 1
                continue

            if endian is None:
                raise ValueError("capture does not start with a Section Header Block")

            block_type, total_length = struct.unpack(endian + "II", header)
            if total_length < 12:
                raise ValueError(f"invalid pcapng block length {total_length}")

            body_length = total_length - 12
            body = capture.read(body_length)
            trailer = capture.read(4)
            if len(body) != body_length or len(trailer) != 4:
                raise ValueError(f"truncated pcapng block {block_index}")
            if struct.unpack(endian + "I", trailer)[0] != total_length:
                raise ValueError(f"pcapng block length trailer mismatch at block {block_index}")

            if block_type == 1:  # Interface Description Block
                if len(body) < 8:
                    raise ValueError("short Interface Description Block")
                link_type = struct.unpack_from(endian + "H", body, 0)[0]
                interfaces.append(link_type)
            elif block_type == 6:  # Enhanced Packet Block
                if len(body) < 20:
                    raise ValueError("short Enhanced Packet Block")
                interface_id, _ts_hi, _ts_lo, captured_len, original_len = (
                    struct.unpack_from(endian + "IIIII", body, 0)
                )
                packet = body[20:20 + captured_len]
                if len(packet) != captured_len:
                    raise ValueError(f"truncated captured packet in block {block_index}")
                yield interface_id, captured_len, original_len, packet, interfaces
            block_index += 1


def extract_bulk_payload(path: pathlib.Path) -> tuple[bytes, int, int]:
    raw = bytearray()
    completion_count = 0
    lengths: dict[int, int] = {}
    statuses: dict[int, int] = {}

    for interface_id, captured_len, _original_len, packet, interfaces in iter_pcapng(path):
        if interface_id >= len(interfaces):
            raise ValueError(f"packet references unknown interface {interface_id}")
        if interfaces[interface_id] != DLT_USBPCAP:
            continue
        if len(packet) < 27:
            continue

        header_len = struct.unpack_from("<H", packet, 0)[0]
        status = struct.unpack_from("<I", packet, 10)[0]
        info = packet[16]
        bus = struct.unpack_from("<H", packet, 17)[0]
        device_address = struct.unpack_from("<H", packet, 19)[0]
        endpoint = packet[21]
        transfer = packet[22]
        data_length = struct.unpack_from("<I", packet, 23)[0]

        is_target_completion = (
            transfer == USBPCAP_TRANSFER_BULK
            and info & USBPCAP_INFO_PDO_TO_FDO
            and bus == TARGET_BUS
            and device_address == TARGET_DEVICE_ADDRESS
            and endpoint == TARGET_ENDPOINT_IN
            and data_length > 0
        )
        if not is_target_completion:
            continue

        if header_len < 27 or header_len + data_length > len(packet):
            raise ValueError(
                f"invalid bulk header/data length: header={header_len}, "
                f"data={data_length}, packet={len(packet)}"
            )
        payload = packet[header_len:header_len + data_length]
        if len(payload) != data_length:
            raise ValueError("bulk payload is shorter than USBPcap dataLength")

        raw.extend(payload)
        completion_count += 1
        lengths[data_length] = lengths.get(data_length, 0) + 1
        statuses[status] = statuses.get(status, 0) + 1

    if completion_count != EXPECTED_COMPLETIONS:
        raise ValueError(f"expected {EXPECTED_COMPLETIONS} bulk completions, got {completion_count}")
    if lengths.get(4096, 0) != EXPECTED_4096_COMPLETIONS:
        raise ValueError(f"expected {EXPECTED_4096_COMPLETIONS} 4096-byte completions, got {lengths}")
    if lengths.get(2048, 0) != EXPECTED_2048_COMPLETIONS:
        raise ValueError(f"expected one 2048-byte completion, got {lengths}")
    if statuses.get(0, 0) != EXPECTED_SUCCESS_COMPLETIONS:
        raise ValueError(f"expected {EXPECTED_SUCCESS_COMPLETIONS} successful completions, got {statuses}")
    if statuses.get(0xC0010000, 0) != EXPECTED_CANCELLED_COMPLETIONS_WITH_DATA:
        raise ValueError(f"expected one cancelled completion with recorded payload, got {statuses}")
    if len(raw) != EXPECTED_BYTES:
        raise ValueError(f"expected {EXPECTED_BYTES} bulk bytes, got {len(raw)}")

    return bytes(raw), completion_count, len(raw), statuses


def main() -> int:
    if not CAPTURE.is_file():
        print(f"missing capture fixture: {CAPTURE}", file=sys.stderr)
        return 2
    if not HARNESS.is_file():
        print(f"missing compiled framer harness: {HARNESS}", file=sys.stderr)
        return 2

    try:
        raw, completions, byte_count, statuses = extract_bulk_payload(CAPTURE)
    except (OSError, ValueError, struct.error) as exc:
        print(f"USBPcap extraction failed: {exc}", file=sys.stderr)
        return 1

    result = subprocess.run(
        [str(HARNESS)],
        input=raw,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        check=False,
    )
    if result.returncode:
        sys.stderr.write(result.stderr.decode("utf-8", errors="replace"))
        sys.stderr.write(result.stdout.decode("utf-8", errors="replace"))
        return result.returncode

    try:
        crypto_stats = validate_decrypted_capture(raw)
    except (AssertionError, ValueError) as exc:
        print(f"Captured type-0x11 decrypt/TS validation failed: {exc}", file=sys.stderr)
        return 1

    print(f"USBPcap payload extraction: PASS ({completions} completions, {byte_count} bytes; statuses={statuses})")
    sys.stdout.write(result.stdout.decode("utf-8", errors="replace"))
    print(f"Captured type-0x11 decrypt/TS validation: PASS ({crypto_stats})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
