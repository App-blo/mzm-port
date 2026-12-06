#!/usr/bin/env python3
"""
Makes the HOME menu files of the 3DS port: icon.png (48x48), banner.png (256x128) and
banner.wav (silence). Plain text on a flat background, nothing taken from the game.

    python3 platform/3ds/meta/gen_meta.py

The banner must stay simple (no rotations, scale >= 0.3, < 330 KB) or the HOME menu freezes.
"""
import os
import struct
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))

# 5x7 font, only the letters needed
FONT = {
    'M': ['10001', '11011', '10101', '10101', '10001', '10001', '10001'],
    'Z': ['11111', '00001', '00010', '00100', '01000', '10000', '11111'],
    'E': ['11111', '10000', '10000', '11110', '10000', '10000', '11111'],
    'T': ['11111', '00100', '00100', '00100', '00100', '00100', '00100'],
    'R': ['11110', '10001', '10001', '11110', '10100', '10010', '10001'],
    'O': ['01110', '10001', '10001', '10001', '10001', '10001', '01110'],
    'I': ['11111', '00100', '00100', '00100', '00100', '00100', '11111'],
    'D': ['11110', '10001', '10001', '10001', '10001', '10001', '11110'],
    'S': ['01111', '10000', '10000', '01110', '00001', '00001', '11110'],
    'N': ['10001', '11001', '10101', '10011', '10001', '10001', '10001'],
    '3': ['11110', '00001', '00001', '01110', '00001', '00001', '11110'],
    ' ': ['00000'] * 7,
}


def canvas(w, h, color):
    return [[color] * w for _ in range(h)]


def text(img, s, x, y, scale, color):
    for ch in s:
        glyph = FONT[ch]
        for gy, row in enumerate(glyph):
            for gx, bit in enumerate(row):
                if bit == '1':
                    for dy in range(scale):
                        for dx in range(scale):
                            img[y + gy * scale + dy][x + gx * scale + dx] = color
        x += 6 * scale


def text_width(s, scale):
    return len(s) * 6 * scale - scale


def gradient(img, top, bottom):
    h = len(img)
    for y in range(h):
        t = y / (h - 1)
        c = tuple(int(top[i] + (bottom[i] - top[i]) * t) for i in range(3))
        for x in range(len(img[0])):
            img[y][x] = c


def write_png(path, img):
    h = len(img)
    w = len(img[0])
    raw = b''.join(b'\0' + bytes(v for px in row for v in px) for row in img)

    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data) & 0xFFFFFFFF)

    png = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0))
    png += chunk(b'IDAT', zlib.compress(raw, 9)) + chunk(b'IEND', b'')
    with open(path, 'wb') as f:
        f.write(png)


def write_wav(path, seconds=1, rate=22050):
    frames = int(seconds * rate)
    data = b'\0\0' * frames
    header = b'RIFF' + struct.pack('<I', 36 + len(data)) + b'WAVE'
    header += b'fmt ' + struct.pack('<IHHIIHH', 16, 1, 1, rate, rate * 2, 2, 16)
    header += b'data' + struct.pack('<I', len(data))
    with open(path, 'wb') as f:
        f.write(header + data)


ORANGE = (240, 128, 32)
GREEN = (96, 224, 96)

icon = canvas(48, 48, (0, 0, 0))
gradient(icon, (16, 24, 56), (0, 0, 0))
text(icon, 'MZM', (48 - text_width('MZM', 2)) // 2, 10, 2, ORANGE)
text(icon, '3DS', (48 - text_width('3DS', 1)) // 2, 32, 1, GREEN)
write_png(os.path.join(HERE, 'icon.png'), icon)

banner = canvas(256, 128, (0, 0, 0))
gradient(banner, (16, 24, 56), (0, 0, 0))
text(banner, 'METROID', (256 - text_width('METROID', 4)) // 2, 24, 4, ORANGE)
text(banner, 'ZERO MISSION', (256 - text_width('ZERO MISSION', 2)) // 2, 70, 2, GREEN)
write_png(os.path.join(HERE, 'banner.png'), banner)

write_wav(os.path.join(HERE, 'banner.wav'))
print('icon.png, banner.png, banner.wav')
