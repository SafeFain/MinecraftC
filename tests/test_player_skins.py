"""Feed deterministic, independent PNG fixtures to the native skin tests."""
import pathlib
import struct
import subprocess
import sys
import tempfile
import zlib


def chunk(tag, data):
    return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data))


def png(width, height):
    rows = bytearray()
    for y in range(height):
        rows.append(0)
        for x in range(width):
            unused = (height == 64 and (x >= 54 and 20 <= y < 32 or 46 <= x < 48 and y >= 52))
            rows.extend([x, y, 201, 0 if unused else 255])
    return (b"\x89PNG\r\n\x1a\n" +
            chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(bytes(rows))) + chunk(b"IEND", b""))


with tempfile.TemporaryDirectory() as temp:
    for w, h in [(64, 32), (64, 64), (128, 128)]:
        pathlib.Path(temp, f"{h}.png").write_bytes(png(w, h))
    subprocess.run([sys.argv[1]], cwd=temp, check=True)
