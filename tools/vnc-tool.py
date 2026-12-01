#!/usr/bin/env python3
"""Minimal RFB (VNC) client for the Lumia's x11vnc (no password).

  vnc-tool.py shot out.png              save a screenshot
  vnc-tool.py type "text"               type text (\\n = Enter)
  vnc-tool.py key ctrl+alt+t            send a key combo
  vnc-tool.py click X Y                 left click at X,Y
Host/port via VNC_HOST / VNC_PORT (default 192.168.42.1:5900).
"""
import os, socket, struct, sys, time

HOST = os.environ.get("VNC_HOST", "192.168.42.1")
PORT = int(os.environ.get("VNC_PORT", "5900"))

KEYS = {"enter": 0xFF0D, "return": 0xFF0D, "tab": 0xFF09, "esc": 0xFF1B, "backspace": 0xFF08,
        "ctrl": 0xFFE3, "alt": 0xFFE9, "shift": 0xFFE1, "super": 0xFFEB, "space": 0x20,
        "up": 0xFF52, "down": 0xFF54, "left": 0xFF51, "right": 0xFF53}


def recvn(s, n):
    b = b""
    while len(b) < n:
        c = s.recv(n - len(b))
        if not c:
            raise EOFError("connection closed")
        b += c
    return b


def connect():
    s = socket.create_connection((HOST, PORT), timeout=20)
    ver = recvn(s, 12)
    s.sendall(b"RFB 003.008\n")
    n = recvn(s, 1)[0]
    if n == 0:
        raise RuntimeError(recvn(s, struct.unpack(">I", recvn(s, 4))[0]))
    types = recvn(s, n)
    if 1 not in types:
        raise RuntimeError(f"no 'None' security offered: {list(types)}")
    s.sendall(b"\x01")
    if struct.unpack(">I", recvn(s, 4))[0] != 0:
        raise RuntimeError("security handshake failed")
    s.sendall(b"\x01")  # shared
    w, h = struct.unpack(">HH", recvn(s, 4))
    recvn(s, 16)
    recvn(s, struct.unpack(">I", recvn(s, 4))[0])
    # 32bpp, depth 24, little endian, true colour, r/g/b max 255, shifts 16/8/0
    s.sendall(struct.pack(">B3xBBBBHHHBBB3x", 0, 32, 24, 0, 1, 255, 255, 255, 16, 8, 0))
    s.sendall(struct.pack(">BxHi", 2, 1, 0))  # encodings: raw only
    return s, w, h


def key(s, sym, down):
    s.sendall(struct.pack(">BBxxI", 4, 1 if down else 0, sym))


def keysym(ch):
    if ch == "\n":
        return KEYS["enter"]
    if ch == "\t":
        return KEYS["tab"]
    o = ord(ch)
    return o if o < 0x100 else 0x01000000 | o


def shot(s, w, h, path):
    from PIL import Image
    s.sendall(struct.pack(">BBHHHH", 3, 0, 0, 0, w, h))
    img = Image.new("RGB", (w, h))
    got = 0
    while got < w * h:
        t = recvn(s, 1)[0]
        if t != 0:  # skip bell / cut text etc.
            if t == 2:
                continue
            if t == 3:
                recvn(s, 3); recvn(s, struct.unpack(">I", recvn(s, 4))[0]); continue
            raise RuntimeError(f"unexpected msg {t}")
        recvn(s, 1)
        (nr,) = struct.unpack(">H", recvn(s, 2))
        for _ in range(nr):
            x, y, rw, rh, enc = struct.unpack(">HHHHi", recvn(s, 12))
            data = recvn(s, rw * rh * 4)
            img.paste(Image.frombuffer("RGB", (rw, rh), data, "raw", "BGRX", 0, 1), (x, y))
            got += rw * rh
    img.save(path)
    print(f"saved {path} ({w}x{h})")


def main():
    cmd = sys.argv[1]
    s, w, h = connect()
    try:
        if cmd == "shot":
            shot(s, w, h, sys.argv[2])
        elif cmd == "type":
            text = sys.argv[2].encode().decode("unicode_escape")
            for ch in text:
                k = keysym(ch)
                key(s, k, True); key(s, k, False)
                time.sleep(0.01)
        elif cmd == "key":
            syms = [KEYS.get(p.lower(), ord(p) if len(p) == 1 else None) for p in sys.argv[2].split("+")]
            for k in syms:
                key(s, k, True)
            for k in reversed(syms):
                key(s, k, False)
        elif cmd == "click":
            x, y = int(sys.argv[2]), int(sys.argv[3])
            s.sendall(struct.pack(">BBHH", 5, 0, x, y))
            s.sendall(struct.pack(">BBHH", 5, 1, x, y))
            time.sleep(0.05)
            s.sendall(struct.pack(">BBHH", 5, 0, x, y))
        time.sleep(0.3)
    finally:
        s.close()


if __name__ == "__main__":
    main()
