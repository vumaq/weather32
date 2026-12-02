#!/usr/bin/env python3
"""Save what's on the weather32 screen as a PNG:  tools/screenshot.py [out.png] [port]

Uses the port as a plain file (no DTR/RTS changes), because toggling those restarts the board
and can leave its USB input deaf until the next proper reset.
"""
import os
import sys
import termios
import time

from PIL import Image

out = sys.argv[1] if len(sys.argv) > 1 else "screenshot.png"
port = sys.argv[2] if len(sys.argv) > 2 else "/dev/ttyACM0"

fd = os.open(port, os.O_RDWR | os.O_NOCTTY)
attrs = termios.tcgetattr(fd)
attrs[0] = 0                                  # iflag: raw
attrs[1] = 0                                  # oflag
attrs[2] = (attrs[2] & ~termios.HUPCL) | termios.CREAD | termios.CLOCAL | termios.CS8
attrs[3] = 0                                  # lflag: no echo, not canonical
attrs[6][termios.VMIN] = 0
attrs[6][termios.VTIME] = 5                   # reads time out after 0.5 s
termios.tcsetattr(fd, termios.TCSANOW, attrs)
termios.tcflush(fd, termios.TCIFLUSH)

os.write(fd, b"S\n")
buf = b""
deadline = time.time() + 20
need = None
while time.time() < deadline:
    buf += os.read(fd, 65536)
    if need is None and b"SHOT " in buf:
        i = buf.index(b"SHOT ")
        j = buf.find(b"\n", i)
        if j < 0:
            continue
        w, h = map(int, buf[i + 5:j].split())
        buf = buf[j + 1:]
        need = w * h * 2
    if need is not None and len(buf) >= need:
        break
os.close(fd)
if need is None or len(buf) < need:
    sys.exit("no screenshot from the board (try again, or reset it)")
data = buf[:need]
px = []
for i in range(0, need, 2):
    v = data[i] | data[i + 1] << 8
    r, g, b = v >> 11, (v >> 5) & 63, v & 31
    px.append((r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2))
im = Image.new("RGB", (w, h))
im.putdata(px)
im.save(out)
print(out)
