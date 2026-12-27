#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Rey Osman
# SPDX-License-Identifier: Apache-2.0
"""Grab a screenshot from the watch over USB.
Usage: watch_snap.py out.png [tile|aN] [scroll_y]   (tile 0 = face, 1 = apps menu, 2 = settings; aN = open app N, gN = open app group N, or any console command e.g. wifipage)
Needs pyserial, and permission to use the serial port."""
import base64, sys, time, serial, zlib, struct

def png(path, w, h, rgb):
    raw = b''.join(b'\x00' + rgb[y*w*3:(y+1)*w*3] for y in range(h))
    def chunk(t, d): return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0))
                + chunk(b'IDAT', zlib.compress(raw, 6)) + chunk(b'IEND', b''))

out = sys.argv[1]
s = serial.Serial(None, 115200, timeout=0.5)
s.port = '/dev/ttyACM0'
s.dtr = True; s.rts = False       # don't reset the watch when opening the port (RTS=1 with DTR=0 resets it)
s.open()
s.reset_input_buffer()
if len(sys.argv) > 2:
    a = sys.argv[2]
    cmd = f"app {a[1:]}" if a.startswith('a') else f"group {a[1:]}" if a.startswith('g') else a if not a.isdigit() else f"tile {a}"
    s.write((cmd + "\n").encode()); time.sleep(0.8)
if len(sys.argv) > 3:
    s.write(f"scroll {sys.argv[3]}\n".encode()); time.sleep(0.5)
s.reset_input_buffer()
s.write(b"snap\n")
buf, t0 = b'', time.time()
while b'#END' not in buf and time.time() - t0 < 30:
    buf += s.read(65536)
txt = buf.decode(errors='replace')
start = txt.index('#SNAP')
lines = txt[start:].splitlines()
w, h = map(int, lines[0].split()[1:3])
rows = [l for l in lines[1:] if l and not l.startswith(('#', 'I (', 'W (', 'E ('))][:h]
rgb = bytearray()
for r in rows:
    try:
        d = base64.b64decode(r + '=' * (-len(r) % 4))
    except Exception:
        d = b''
    d = (d + bytes(w * 2))[:w * 2]          # tolerate a damaged row instead of failing
    for i in range(0, w * 2, 2):
        v = d[i] | (d[i+1] << 8)
        rgb += bytes(((v >> 11) << 3, ((v >> 5) & 0x3f) << 2, (v & 0x1f) << 3))
png(out, w, len(rows), bytes(rgb))
print(f"saved {out} {w}x{len(rows)}")
