# SPDX-FileCopyrightText: 2026 Core Devices LLC
# SPDX-License-Identifier: Apache-2.0
"""Seed gap_bonding_db in QEMU SPI flash image with MAX_PHONES=2 and 2 phone remotes."""

import os
import struct
import sys

s_lut = [0, 47, 94, 113, 188, 147, 226, 205, 87, 120, 9, 38, 235, 196, 181, 154]


def prv_byte(crc, byte):
    crc = s_lut[((crc >> 4) ^ (byte >> 4)) & 0x0F] ^ ((crc << 4) & 0xFF)
    crc = s_lut[((crc >> 4) ^ byte) & 0x0F] ^ ((crc << 4) & 0xFF)
    return crc


def pbl_crc8_reversed(crc, data):
    for b in reversed(data):
        crc = prv_byte(crc, b)
    return crc


def make_record(key, val, mtime=1793372400):
    klen = len(key)
    vlen = len(val)
    khash = pbl_crc8_reversed(0, key)
    flags = 0x3E  # SETTINGS_FLAG_WRITE_COMPLETE (active low)
    packed_num = (flags & 0x3F) | ((klen & 0x7F) << 6) | ((vlen & 0x7FF) << 13)
    p = struct.pack("<I", packed_num)[:3]
    hdr = struct.pack("<IB", mtime, khash) + p
    return hdr + key + val


def make_ble_val(name_str, supports_ancs, is_gateway, addr_bytes, irk_bytes):
    b0_type = 1  # BtPersistBondingTypeBLE
    b1_flags = (1 if supports_ancs else 0) | ((1 if is_gateway else 0) << 1)
    name = name_str.encode("utf-8")
    name_buf = name.ljust(20, b"\0")

    local_enc = b"\0" * 26
    remote_enc = b"\0" * 26
    irk = irk_bytes.ljust(16, b"\0")
    identity = addr_bytes.ljust(6, b"\0") + struct.pack("<H", 0x0002)  # is_random_address=1
    csrk = b"\0" * 16
    pi_flags = 0x04  # is_remote_identity_info_valid = 1
    pairing_info = local_enc + remote_enc + irk + identity + csrk + bytes([pi_flags])
    assert len(pairing_info) == 93
    val = bytes([b0_type, b1_flags]) + name_buf + pairing_info
    assert len(val) == 115
    return val


def seed_flash(flash_path="build/qemu_spi_flash.bin"):
    if not os.path.exists(flash_path):
        print(f"Error: {flash_path} does not exist", file=sys.stderr)
        sys.exit(1)

    with open(flash_path, "r+b") as f:
        # Search for gap_bonding_db header
        f.seek(0xAB0000)
        chunk = f.read(0x1000)
        magic_pos = chunk.find(b"set\x00\x01\x00\xff\xff")
        if magic_pos == -1:
            print("Error: Could not find settings file header in gap_bonding_db sector", file=sys.stderr)
            sys.exit(1)

        db_offset = 0xAB0000 + magic_pos + 8

        # Find end of existing records (start of 0xFF)
        f.seek(db_offset)
        cur = db_offset
        while True:
            hdr_bytes = f.read(8)
            if len(hdr_bytes) < 8 or hdr_bytes == b"\xff" * 8:
                free_offset = cur
                break
            mtime, khash, p = struct.unpack("<IB3s", hdr_bytes)
            packed_num = p[0] | (p[1] << 8) | (p[2] << 16)
            klen = (packed_num >> 6) & 0x7F
            vlen = (packed_num >> 13) & 0x7FF
            f.seek(klen + vlen, 1)
            cur += 8 + klen + vlen

        print(f"Free space in gap_bonding_db starts at {hex(free_offset)}")

        # Check if MAX_PHONES or pairings already exist
        f.seek(db_offset)
        db_contents = f.read(free_offset - db_offset)
        if b"MAX_PHONES\0" in db_contents and b"Pixel 8\0" in db_contents:
            print("Flash already seeded with MAX_PHONES and remotes.")
            return

        rec_max_phones = make_record(b"MAX_PHONES\0", b"\x02")
        val1 = make_ble_val(
            "Pixel 8",
            supports_ancs=False,
            is_gateway=True,
            addr_bytes=b"\x11\x22\x33\x44\x55\x66",
            irk_bytes=b"\x01" * 16,
        )
        rec_phone1 = make_record(b"\x00", val1)

        val2 = make_ble_val(
            "iPhone",
            supports_ancs=True,
            is_gateway=True,
            addr_bytes=b"\xaa\xbb\xcc\xdd\xee\xff",
            irk_bytes=b"\x02" * 16,
        )
        rec_phone2 = make_record(b"\x01", val2)

        records = rec_max_phones + rec_phone1 + rec_phone2
        f.seek(free_offset)
        f.write(records)
        print(f"Successfully wrote {len(records)} bytes of records at {hex(free_offset)}")


if __name__ == "__main__":
    seed_flash()
