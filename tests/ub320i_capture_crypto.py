#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Offline type-0x11 decrypt and MPEG-TS validation for the Windows capture.

The mixed AES key is recovered by bit-reversing the first 16 captured 0x13
parameter high bytes. The test deliberately uses the captured session key,
not the synthetic key used by the CPU-only crypto KAT.
"""

from collections import Counter

RECORD_SIZE = 188
RECORD_MARKER = 0xC7
CAPTURED_PARAMETER_WORDS = (
    0x8600, 0xB110, 0x9008, 0x8018,
    0x2C04, 0x5D14, 0x7D0C, 0x401C,
    0x7A02, 0x5412, 0xE20A, 0x921A,
    0x7A06, 0x3116, 0x3B0E, 0x391E,
    0x391E, 0x391E, 0x391E, 0x391E,
)
EXPECTED_RECORDS = 18856
MPEG2_CRC_POLY = 0x04C11DB7


def _reverse_bits8(value):
    result = 0
    for bit in range(8):
        result = (result << 1) | ((value >> bit) & 1)
    return result


CAPTURED_MIXED_SEED = bytes(
    _reverse_bits8(parameter >> 8)
    for parameter in CAPTURED_PARAMETER_WORDS[:16]
)
if CAPTURED_PARAMETER_WORDS[16:] != (0x391E,) * 4:
    raise AssertionError("captured 0x13 final-parameter repetitions changed")
if CAPTURED_MIXED_SEED != bytes.fromhex(
    "61 8d 09 01 34 ba be 02 5e 2a 47 49 5e 8c dc 9c"
):
    raise AssertionError("captured 0x13 parameters do not reproduce mixed AES key")


def _xtime(value):
    value <<= 1
    if value & 0x100:
        value ^= 0x11B
    return value & 0xFF


def _gf_mul(a, b):
    result = 0
    while b:
        if b & 1:
            result ^= a
        a = _xtime(a)
        b >>= 1
    return result


def _gf_pow(value, power):
    result = 1
    while power:
        if power & 1:
            result = _gf_mul(result, value)
        value = _gf_mul(value, value)
        power >>= 1
    return result


def _rot8(value, count):
    return ((value << count) | (value >> (8 - count))) & 0xFF


def _make_aes_tables():
    sbox = []
    for value in range(256):
        inverse = 0 if value == 0 else _gf_pow(value, 254)
        sbox.append(
            inverse
            ^ _rot8(inverse, 1)
            ^ _rot8(inverse, 2)
            ^ _rot8(inverse, 3)
            ^ _rot8(inverse, 4)
            ^ 0x63
        )

    t0 = []
    for value in sbox:
        doubled = _xtime(value)
        tripled = doubled ^ value
        t0.append(
            (doubled << 24) | (value << 16) | (value << 8) | tripled
        )

    mask = 0xFFFFFFFF
    t1 = [((value >> 8) | (value << 24)) & mask for value in t0]
    t2 = [((value >> 16) | (value << 16)) & mask for value in t0]
    t3 = [((value >> 24) | (value << 8)) & mask for value in t0]
    return sbox, t0, t1, t2, t3


_SBOX, _T0, _T1, _T2, _T3 = _make_aes_tables()


def _sub_word(word):
    return (
        (_SBOX[(word >> 24) & 0xFF] << 24)
        | (_SBOX[(word >> 16) & 0xFF] << 16)
        | (_SBOX[(word >> 8) & 0xFF] << 8)
        | _SBOX[word & 0xFF]
    )


def _expand_aes128_key(key):
    if len(key) != 16:
        raise ValueError("AES-128 key must be 16 bytes")

    words = [
        int.from_bytes(key[index:index + 4], "big")
        for index in range(0, 16, 4)
    ]
    rcon = 1
    for index in range(4, 44):
        temp = words[index - 1]
        if index % 4 == 0:
            temp = ((temp << 8) | (temp >> 24)) & 0xFFFFFFFF
            temp = _sub_word(temp) ^ (rcon << 24)
            rcon = _xtime(rcon)
        words.append(words[index - 4] ^ temp)
    return words


def aes128_encrypt_block(key_words, block):
    if len(block) != 16:
        raise ValueError("AES block must be 16 bytes")

    s0 = int.from_bytes(block[0:4], "big") ^ key_words[0]
    s1 = int.from_bytes(block[4:8], "big") ^ key_words[1]
    s2 = int.from_bytes(block[8:12], "big") ^ key_words[2]
    s3 = int.from_bytes(block[12:16], "big") ^ key_words[3]

    for round_index in range(1, 10):
        key_offset = round_index * 4
        t0 = (
            _T0[(s0 >> 24) & 0xFF]
            ^ _T1[(s1 >> 16) & 0xFF]
            ^ _T2[(s2 >> 8) & 0xFF]
            ^ _T3[s3 & 0xFF]
            ^ key_words[key_offset]
        )
        t1 = (
            _T0[(s1 >> 24) & 0xFF]
            ^ _T1[(s2 >> 16) & 0xFF]
            ^ _T2[(s3 >> 8) & 0xFF]
            ^ _T3[s0 & 0xFF]
            ^ key_words[key_offset + 1]
        )
        t2 = (
            _T0[(s2 >> 24) & 0xFF]
            ^ _T1[(s3 >> 16) & 0xFF]
            ^ _T2[(s0 >> 8) & 0xFF]
            ^ _T3[s1 & 0xFF]
            ^ key_words[key_offset + 2]
        )
        t3 = (
            _T0[(s3 >> 24) & 0xFF]
            ^ _T1[(s0 >> 16) & 0xFF]
            ^ _T2[(s1 >> 8) & 0xFF]
            ^ _T3[s2 & 0xFF]
            ^ key_words[key_offset + 3]
        )
        s0, s1, s2, s3 = t0, t1, t2, t3

    offset = 40
    t0 = (
        (_SBOX[(s0 >> 24) & 0xFF] << 24)
        | (_SBOX[(s1 >> 16) & 0xFF] << 16)
        | (_SBOX[(s2 >> 8) & 0xFF] << 8)
        | _SBOX[s3 & 0xFF]
    ) ^ key_words[offset]
    t1 = (
        (_SBOX[(s1 >> 24) & 0xFF] << 24)
        | (_SBOX[(s2 >> 16) & 0xFF] << 16)
        | (_SBOX[(s3 >> 8) & 0xFF] << 8)
        | _SBOX[s0 & 0xFF]
    ) ^ key_words[offset + 1]
    t2 = (
        (_SBOX[(s2 >> 24) & 0xFF] << 24)
        | (_SBOX[(s3 >> 16) & 0xFF] << 16)
        | (_SBOX[(s0 >> 8) & 0xFF] << 8)
        | _SBOX[s1 & 0xFF]
    ) ^ key_words[offset + 2]
    t3 = (
        (_SBOX[(s3 >> 24) & 0xFF] << 24)
        | (_SBOX[(s0 >> 16) & 0xFF] << 16)
        | (_SBOX[(s1 >> 8) & 0xFF] << 8)
        | _SBOX[s2 & 0xFF]
    ) ^ key_words[offset + 3]

    return (
        t0.to_bytes(4, "big")
        + t1.to_bytes(4, "big")
        + t2.to_bytes(4, "big")
        + t3.to_bytes(4, "big")
    )


_INV_SBOX = [0] * 256
for _index, _value in enumerate(_SBOX):
    _INV_SBOX[_value] = _index


def aes128_decrypt_block(key_words, block):
    if len(block) != 16:
        raise ValueError("AES block must be 16 bytes")

    state = bytearray(block)

    def add_round_key(round_index):
        key_bytes = b"".join(
            word.to_bytes(4, "big")
            for word in key_words[round_index * 4:round_index * 4 + 4]
        )
        for index in range(16):
            state[index] ^= key_bytes[index]

    def inv_shift_rows():
        for row in range(1, 4):
            values = [state[4 * column + row] for column in range(4)]
            values = values[-row:] + values[:-row]
            for column, value in enumerate(values):
                state[4 * column + row] = value

    def inv_sub_bytes():
        for index, value in enumerate(state):
            state[index] = _INV_SBOX[value]

    def inv_mix_columns():
        for column in range(4):
            offset = column * 4
            a0, a1, a2, a3 = state[offset:offset + 4]
            state[offset] = (
                _gf_mul(a0, 14) ^ _gf_mul(a1, 11)
                ^ _gf_mul(a2, 13) ^ _gf_mul(a3, 9)
            )
            state[offset + 1] = (
                _gf_mul(a0, 9) ^ _gf_mul(a1, 14)
                ^ _gf_mul(a2, 11) ^ _gf_mul(a3, 13)
            )
            state[offset + 2] = (
                _gf_mul(a0, 13) ^ _gf_mul(a1, 9)
                ^ _gf_mul(a2, 14) ^ _gf_mul(a3, 11)
            )
            state[offset + 3] = (
                _gf_mul(a0, 11) ^ _gf_mul(a1, 13)
                ^ _gf_mul(a2, 9) ^ _gf_mul(a3, 14)
            )

    add_round_key(10)
    for round_index in range(9, 0, -1):
        inv_shift_rows()
        inv_sub_bytes()
        add_round_key(round_index)
        inv_mix_columns()
    inv_shift_rows()
    inv_sub_bytes()
    add_round_key(0)
    return bytes(state)


def transform_type11_record(record, key_words, decrypt=False):
    if len(record) != RECORD_SIZE or record[0] != RECORD_MARKER:
        raise ValueError("invalid type-0x11 record")

    output = bytearray(record)
    output[0] &= 0x7F

    # Twelve AES blocks overlap by one byte, matching the Windows transform.
    for block_index in range(12):
        offset = 7 + (15 * block_index)
        if block_index == 0:
            aes_input = bytes(record[offset:offset + 16])
        else:
            # The first byte is the previous output block's final byte.
            aes_input = bytes([output[offset]]) + bytes(
                record[offset + 1:offset + 16]
            )
        block_transform = (
            aes128_decrypt_block if decrypt else aes128_encrypt_block
        )
        output[offset:offset + 16] = block_transform(key_words, aes_input)

    return bytes(output)


def iter_vendor_records(data):
    """Resynchronize on three 0xC7 markers 188 bytes apart."""
    def find_sync(start):
        last = len(data) - (2 * RECORD_SIZE) - 1
        for offset in range(start, last + 1):
            if (
                data[offset] == RECORD_MARKER
                and data[offset + RECORD_SIZE] == RECORD_MARKER
                and data[offset + 2 * RECORD_SIZE] == RECORD_MARKER
            ):
                return offset
        return None

    offset = find_sync(0)
    while offset is not None and offset + RECORD_SIZE <= len(data):
        yield data[offset:offset + RECORD_SIZE]
        next_offset = offset + RECORD_SIZE
        if (
            next_offset + RECORD_SIZE <= len(data)
            and data[next_offset] == RECORD_MARKER
        ):
            offset = next_offset
        else:
            offset = find_sync(next_offset + 1)


def _parse_ts_packet(packet):
    if len(packet) != RECORD_SIZE or packet[0] != 0x47:
        return None

    b1, b2, b3 = packet[1], packet[2], packet[3]
    pid = ((b1 & 0x1F) << 8) | b2
    adaptation_control = (b3 >> 4) & 0x03
    if adaptation_control == 0:
        return None

    has_payload = adaptation_control in (1, 3)
    payload_offset = 4
    discontinuity = False

    if adaptation_control in (2, 3):
        adaptation_length = packet[4]
        payload_offset = 5 + adaptation_length
        if payload_offset > RECORD_SIZE:
            return None
        if adaptation_length:
            discontinuity = bool(packet[5] & 0x80)
        if adaptation_control == 3 and payload_offset >= RECORD_SIZE:
            return None

    payload = packet[payload_offset:] if has_payload else b""
    return {
        "pid": pid,
        "cc": b3 & 0x0F,
        "tei": (b1 >> 7) & 1,
        "scrambling": (b3 >> 6) & 0x03,
        "has_payload": has_payload,
        "discontinuity": discontinuity,
        "pusi": bool(b1 & 0x40),
        "payload": payload,
    }


def _mpeg2_crc32(data):
    crc = 0xFFFFFFFF
    for value in data:
        crc ^= value << 24
        for _ in range(8):
            if crc & 0x80000000:
                crc = ((crc << 1) ^ MPEG2_CRC_POLY) & 0xFFFFFFFF
            else:
                crc = (crc << 1) & 0xFFFFFFFF
    return crc


def _psi_section(packet, table_id):
    if not packet["has_payload"] or not packet["pusi"]:
        return None

    payload = packet["payload"]
    if not payload:
        return None
    start = 1 + payload[0]
    if start + 3 > len(payload) or payload[start] != table_id:
        return None

    section_length = ((payload[start + 1] & 0x0F) << 8) | payload[start + 2]
    total_length = 3 + section_length
    if start + total_length > len(payload):
        return None

    section = payload[start:start + total_length]
    if _mpeg2_crc32(section) != 0:
        return None
    return section


def _collect_psi_sections(packets):
    """Reassemble PSI/private sections by PID, including pointer-field tails."""
    partial = {}
    sections = []

    def consume_new(pid, data):
        data = bytes(data)
        while data:
            if data[0] == 0xFF:
                return
            if len(data) < 3:
                partial[pid] = bytearray(data)
                return
            section_length = ((data[1] & 0x0F) << 8) | data[2]
            total_length = 3 + section_length
            if total_length < 3 or total_length > 4096:
                partial.pop(pid, None)
                return
            if len(data) < total_length:
                partial[pid] = bytearray(data)
                return
            sections.append((pid, data[:total_length]))
            data = data[total_length:]

    for packet in packets:
        if not packet["has_payload"]:
            continue
        pid = packet["pid"]
        payload = packet["payload"]
        if not payload:
            continue

        if packet["pusi"]:
            pointer = payload[0]
            if pointer > len(payload) - 1:
                partial.pop(pid, None)
                continue

            prefix = payload[1:1 + pointer]
            previous = partial.pop(pid, None)
            if previous is not None and prefix:
                previous.extend(prefix)
                if len(previous) >= 3:
                    previous_length = 3 + (
                        ((previous[1] & 0x0F) << 8) | previous[2]
                    )
                    if previous_length <= 4096 and len(previous) >= previous_length:
                        sections.append((pid, bytes(previous[:previous_length])))
            consume_new(pid, payload[1 + pointer:])
        elif pid in partial:
            current = partial[pid]
            current.extend(payload)
            if len(current) >= 3:
                total_length = 3 + (
                    ((current[1] & 0x0F) << 8) | current[2]
                )
                if total_length > 4096:
                    partial.pop(pid, None)
                elif len(current) >= total_length:
                    completed = bytes(current[:total_length])
                    remainder = bytes(current[total_length:])
                    partial.pop(pid, None)
                    sections.append((pid, completed))
                    consume_new(pid, remainder)

    return sections


def _parse_pat(section):
    if len(section) < 12 or section[0] != 0x00:
        return set()

    pmt_pids = set()
    offset = 8
    end = len(section) - 4
    while offset + 4 <= end:
        program_number = (section[offset] << 8) | section[offset + 1]
        pid = ((section[offset + 2] & 0x1F) << 8) | section[offset + 3]
        if program_number:
            pmt_pids.add(pid)
        offset += 4
    return pmt_pids


def _parse_pmt(section):
    if len(section) < 16 or section[0] != 0x02:
        return None

    program_number = (section[3] << 8) | section[4]
    pcr_pid = ((section[8] & 0x1F) << 8) | section[9]
    program_info_length = ((section[10] & 0x0F) << 8) | section[11]
    offset = 12 + program_info_length
    end = len(section) - 4
    streams = []

    while offset + 5 <= end:
        stream_type = section[offset]
        elementary_pid = (
            ((section[offset + 1] & 0x1F) << 8) | section[offset + 2]
        )
        es_info_length = (
            ((section[offset + 3] & 0x0F) << 8) | section[offset + 4]
        )
        if offset + 5 + es_info_length > end:
            return None
        streams.append((stream_type, elementary_pid))
        offset += 5 + es_info_length

    return {
        "program_number": program_number,
        "pcr_pid": pcr_pid,
        "streams": streams,
    }


def _parse_pes_header(payload):
    if len(payload) < 9 or payload[:3] != b"\x00\x00\x01":
        return None

    stream_id = payload[3]
    if not (
        0xC0 <= stream_id <= 0xEF
        or stream_id in (0xBD, 0xBF, 0xF0, 0xF1, 0xF2, 0xF8, 0xFF)
    ):
        return None

    packet_length = (payload[4] << 8) | payload[5]
    if (payload[6] & 0xC0) != 0x80:
        return None

    pts_dts_flags = (payload[7] >> 6) & 0x03
    if pts_dts_flags == 1:
        return None

    header_data_length = payload[8]
    if 9 + header_data_length > len(payload):
        return None
    if packet_length and packet_length < 3 + header_data_length:
        return None

    if pts_dts_flags in (2, 3):
        if header_data_length < (5 if pts_dts_flags == 2 else 10):
            return None
        if (payload[9] & 0x01) != 1 or (payload[11] & 0x01) != 1 or (payload[13] & 0x01) != 1:
            return None
        expected_prefix = 0x2 if pts_dts_flags == 2 else 0x3
        if (payload[9] >> 4) != expected_prefix:
            return None
        if pts_dts_flags == 3 and (
            (payload[14] & 0xF1) != 0x11
            or (payload[16] & 0x01) != 1
            or (payload[18] & 0x01) != 1
        ):
            return None

    return stream_id


def _candidate_diagnostics(records, key, decrypt):
    key_words = _expand_aes128_key(key)
    packets = []
    invalid = 0
    for record in records:
        transformed = transform_type11_record(record, key_words, decrypt=decrypt)
        packet = _parse_ts_packet(transformed)
        if packet is None:
            invalid += 1
        else:
            packets.append(packet)

    pes = Counter()
    for packet in packets:
        if packet["pusi"]:
            stream_id = _parse_pes_header(packet["payload"])
            if stream_id is not None:
                pes[stream_id] += 1

    psi_crc = Counter()
    psi_bad = 0
    for _pid, section in _collect_psi_sections(packets):
        if section[1] & 0x80:
            if _mpeg2_crc32(section) == 0:
                psi_crc[section[0]] += 1
            else:
                psi_bad += 1

    return {
        "valid": len(packets),
        "invalid": invalid,
        "pes": dict(pes),
        "psi_crc": dict(psi_crc),
        "psi_bad": psi_bad,
    }


def validate_decrypted_capture(raw):
    # AES primitive self-test before touching the capture.
    aes_test_key = bytes.fromhex("00 01 02 03 04 05 06 07 08 09 0a 0b 0c 0d 0e 0f")
    aes_test_plain = bytes.fromhex("00 11 22 33 44 55 66 77 88 99 aa bb cc dd ee ff")
    aes_test_expected = bytes.fromhex("69 c4 e0 d8 6a 7b 04 30 d8 cd b7 80 70 b4 c5 5a")
    aes_test_words = _expand_aes128_key(aes_test_key)
    if aes128_encrypt_block(aes_test_words, aes_test_plain) != aes_test_expected:
        raise AssertionError("AES-128 encrypt self-test failed")
    if aes128_decrypt_block(aes_test_words, aes_test_expected) != aes_test_plain:
        raise AssertionError("AES-128 decrypt self-test failed")

    key_words = _expand_aes128_key(CAPTURED_MIXED_SEED)
    vendor_records = list(iter_vendor_records(raw))
    if len(vendor_records) != EXPECTED_RECORDS:
        raise AssertionError(
            f"expected {EXPECTED_RECORDS} vendor records, got {len(vendor_records)}"
        )

    packets = []
    invalid_records = 0
    first_invalid = None
    for record_index, record in enumerate(vendor_records):
        transformed = transform_type11_record(record, key_words)
        packet = _parse_ts_packet(transformed)
        if packet is None:
            invalid_records += 1
            if first_invalid is None:
                first_invalid = (
                    record_index, record[:8].hex(), transformed[:8].hex()
                )
            continue
        packets.append(packet)

    if invalid_records > max(1, len(vendor_records) // 100):
        raise AssertionError(
            f"too many malformed decrypted records: {invalid_records}/"
            f"{len(vendor_records)}, first={first_invalid}"
        )

    pid_counts = Counter(packet["pid"] for packet in packets)
    tei_count = sum(packet["tei"] for packet in packets)
    scrambled_count = sum(packet["scrambling"] != 0 for packet in packets)
    continuity_gaps = 0
    previous_cc = {}

    for packet in packets:
        pid = packet["pid"]
        if pid == 0x1FFF:
            continue
        if packet["discontinuity"]:
            previous_cc.pop(pid, None)
        if packet["has_payload"]:
            previous = previous_cc.get(pid)
            if previous is not None and packet["cc"] != ((previous + 1) & 0x0F):
                continuity_gaps += 1
            previous_cc[pid] = packet["cc"]

    pes_stream_ids = Counter()
    for packet in packets:
        if packet["pusi"]:
            stream_id = _parse_pes_header(packet["payload"])
            if stream_id is not None:
                pes_stream_ids[stream_id] += 1

    psi_sections = _collect_psi_sections(packets)
    psi_crc_counts = Counter()
    psi_bad_crc = 0
    pat_pids = set()
    pat_sections = 0
    pmts = []
    pmt_sections = 0

    for _pid, section in psi_sections:
        table_id = section[0]
        if section[1] & 0x80:
            if _mpeg2_crc32(section) == 0:
                psi_crc_counts[table_id] += 1
                if table_id == 0x00:
                    pat_sections += 1
                    pat_pids.update(_parse_pat(section))
                elif table_id == 0x02:
                    parsed = _parse_pmt(section)
                    if parsed:
                        pmts.append(parsed)
                        pmt_sections += 1
            else:
                psi_bad_crc += 1

    if pat_sections and pat_pids and (not pmt_sections or not pmts):
        raise AssertionError("PAT found but no CRC-valid PMT found in decrypted stream")
    if not pes_stream_ids and not psi_crc_counts:
        pid0_packets = [packet for packet in packets if packet["pid"] == 0]
        pusi_packets = [packet for packet in packets if packet["pusi"]]
        pusi_samples = [
            (packet["pid"], packet["payload"][:16].hex())
            for packet in pusi_packets[:20]
        ]
        parameter_high_key = bytes(
            parameter >> 8 for parameter in CAPTURED_PARAMETER_WORDS[:16]
        )
        alternatives = {
            "parameter-high/AES-encrypt": _candidate_diagnostics(
                vendor_records, parameter_high_key, False
            ),
            "reversed-seed/AES-encrypt": _candidate_diagnostics(
                vendor_records, CAPTURED_MIXED_SEED[::-1], False
            ),
            "mixed-seed/AES-decrypt": _candidate_diagnostics(
                vendor_records, CAPTURED_MIXED_SEED, True
            ),
            "parameter-high/AES-decrypt": _candidate_diagnostics(
                vendor_records, parameter_high_key, True
            ),
        }
        raise AssertionError(
            "no CRC-valid PSI/private sections or valid PES headers found "
            "in decrypted stream: "
            f"valid={len(packets)}, invalid={invalid_records}, "
            f"pid0={len(pid0_packets)}, pusi={len(pusi_packets)}, "
            f"pusi_samples={pusi_samples}, pes={dict(pes_stream_ids)}, "
            f"psi_crc={dict(psi_crc_counts)}, psi_bad_crc={psi_bad_crc}, "
            f"top_pids={pid_counts.most_common(8)}, "
            f"alternate_key_modes={alternatives}"
        )
    if tei_count:
        raise AssertionError(f"decrypted TS contains {tei_count} transport-error packets")
    if scrambled_count:
        raise AssertionError(f"decrypted TS still marks {scrambled_count} packets scrambled")

    return {
        "records": len(vendor_records),
        "valid_packets": len(packets),
        "invalid_records": invalid_records,
        "first_invalid": first_invalid,
        "pids": len(pid_counts),
        "pat_sections": pat_sections,
        "pmt_sections": pmt_sections,
        "psi_sections": len(psi_sections),
        "psi_crc_counts": dict(psi_crc_counts),
        "psi_bad_crc": psi_bad_crc,
        "pes_stream_ids": dict(pes_stream_ids),
        "programs": sorted({pmt["program_number"] for pmt in pmts}),
        "elementary_pids": sorted({
            pid for pmt in pmts for _stream_type, pid in pmt["streams"]
        }),
        "tei": tei_count,
        "scrambled": scrambled_count,
        "continuity_gaps": continuity_gaps,
        "top_pids": pid_counts.most_common(8),
    }
