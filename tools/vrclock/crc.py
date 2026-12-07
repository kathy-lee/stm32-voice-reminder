"""Checksums matching codec/crc.c on the board.

crc32():       CRC-32/IEEE, identical to zlib.crc32 (dataset header and body).
crc16_ccitt(): CRC-16/CCITT-FALSE, poly 0x1021, init 0xFFFF, not reflected,
               no final XOR (UART frames).
"""
import zlib


def crc32(data: bytes) -> int:
    """CRC-32/IEEE of `data`; check value crc32(b"123456789") == 0xCBF43926."""
    return zlib.crc32(data) & 0xFFFFFFFF


def crc16_ccitt(data: bytes) -> int:
    """CRC-16/CCITT-FALSE of `data`; check value for b"123456789" is 0x29B1."""
    crc = 0xFFFF
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc
