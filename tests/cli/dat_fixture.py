"""DAT framing for the small single-block CLI test fixtures."""
import struct


def framed(data):
    if not data:
        return b''
    assert len(data) <= 65532
    crc = 0xffffffff
    for byte in data:
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ (0x82f63b78 if crc & 1 else 0)
    return data + struct.pack('<I', crc ^ 0xffffffff)
