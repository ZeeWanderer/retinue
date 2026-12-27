"""Small mapped PE fixture with one page per text, read-only and writable section."""
from struct import pack_into


def image(*routines):
    data = bytearray(0x4000)
    data[:2] = b"MZ"
    pack_into("<I", data, 0x3c, 0x80)
    pack_into("<4sHH12xH", data, 0x80, b"PE\0\0", 0x8664, 3, 240)
    pack_into("<H2xI12xIQ24xII", data, 0x98, 0x20b, 4096, 4096, 0x140000000, len(data), 4096)
    for i, flags in enumerate((0x60000020, 0x40000040, 0xc0000040)):
        start = (i+1)*4096
        pack_into("<IIII12xI", data, 0x190+40*i, 4096, start, 4096, start, flags)
    pack_into("<I", data, 0x104, 16)
    pack_into("<II", data, 0x120, 0x2e00, 12*len(routines))
    for i, (start, end) in enumerate(routines):
        pack_into("<III", data, 0x2e00+12*i, start, end, 0)
    return data
