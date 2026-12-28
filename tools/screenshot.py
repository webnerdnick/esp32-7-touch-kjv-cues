#!/usr/bin/env python3
"""Talk to the 7" board's debug console (CONFIG_KJV_DEBUG_CONSOLE).

  tools/screenshot.py out.png                 screenshot -> PNG
  tools/screenshot.py out.png --tap 400 240   tap first, then screenshot
  tools/screenshot.py out.png --say "turn to John 3:16"

Needs pyserial (in the ESP-IDF Python environment). Port: --port, default
/dev/ttyACM0 (the UART1 USB-C port, CH343).
"""
import argparse, base64, struct, sys, time, zlib

import serial


def png(path, w, h, rgb):
    def chunk(tag, data):
        c = struct.pack(">I", len(data)) + tag + data
        return c + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)
    raw = b"".join(b"\0" + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out", nargs="?")
    ap.add_argument("--port", default="/dev/ttyACM0")
    ap.add_argument("--tap", nargs=2, type=int, action="append", default=[])
    ap.add_argument("--say", action="append", default=[])
    ap.add_argument("--wait", type=float, default=1.0, help="seconds to wait before the screenshot")
    a = ap.parse_args()

    # DTR/RTS low before opening: the auto-download circuit would reset the board.
    s = serial.Serial()
    s.port, s.baudrate, s.timeout = a.port, 115200, 0.5
    s.dtr = s.rts = False
    s.open()
    # Opening the port can still reset it (seen through WSL's USB/IP). If it
    # is booting, wait for startup to finish and the mic board to be heard.
    t0, seen, booting = time.time(), b"", False
    while time.time() - t0 < (30 if booting else 1.5):
        seen += s.read(4096)
        booting = booting or b"rst:" in seen
        if booting and (b"mic board" in seen or b"Returned from app_main" in seen and time.time() - t0 > 14):
            time.sleep(1.5)
            break
    for text in a.say:
        s.write(f"say {text}\n".encode())
        time.sleep(1.5)
    for x, y in a.tap:
        s.write(f"tap {x} {y}\n".encode())
        time.sleep(0.6)
    if not a.out:
        return
    time.sleep(a.wait)
    s.reset_input_buffer()
    s.write(b"shot\n")
    lines, w = [], None
    deadline = time.time() + 60
    while time.time() < deadline:
        line = s.readline().decode(errors="replace").strip()
        if line.startswith("SHOT-BEGIN"):
            _, w, h, stride = line.split()
            w, h, stride = int(w), int(h), int(stride)
            lines = []
        elif line.startswith("SHOT-FAIL"):
            sys.exit(line)
        elif line.startswith("SHOT-END"):
            break
        elif w is not None and line and all(c.isalnum() or c in "+/=" for c in line):
            lines.append(line)
    else:
        sys.exit("timed out")
    data = zlib.decompress(base64.b64decode("".join(lines)))
    rgb = bytearray(w * h * 3)
    for y in range(h):
        row = data[y * stride:y * stride + w * 2]
        for x in range(w):
            v = row[2 * x] | (row[2 * x + 1] << 8)
            r, g, b = (v >> 11) & 31, (v >> 5) & 63, v & 31
            i = (y * w + x) * 3
            rgb[i], rgb[i + 1], rgb[i + 2] = (r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)
    png(a.out, w, h, bytes(rgb))
    print(f"{a.out}: {w}x{h}")


if __name__ == "__main__":
    main()
