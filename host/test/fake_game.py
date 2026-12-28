"""A stand-in for the Rattle game: listens, checks HELLO, sends a moving pattern, reads SHOWN and INPUT.

Python 3 standard library only. Its encoder, decoder and hash are written apart from the C ones.
Alone: fake_game.py --port N [--frames N] [--pace HZ] [--code-file PATH]
"""
import argparse
import ctypes
import os
import socket
import struct
import subprocess
import tempfile
import time

HEADER = struct.Struct("<4sHHIIHHQI")
INPUT = struct.Struct("<HHiII")
HELLO, FRAME, INPUT_TYPE, SHOWN, BYE = 1, 2, 3, 4, 5
W, H = 640, 360
MASK = (1 << 64) - 1
START = (0xCBF2 << 48) | (0x9CE4 << 32) | (0x8422 << 16) | 0x2325
PRIME = (1 << 40) | 0x1B3


def fnv_slow(data):
    h = START
    for b in data:
        h = ((h ^ b) * PRIME) & MASK
    return h


def _load_fast():
    here = os.path.dirname(os.path.abspath(__file__))
    with tempfile.TemporaryDirectory() as d:
        lib = os.path.join(d, "fnv.so")
        subprocess.run([os.environ.get("CC", "cc"), "-O2", "-shared", "-fPIC", "-o", lib, os.path.join(here, "fnv_fast.c")], check=True)
        f = ctypes.CDLL(lib).fnv1a
    f.restype, f.argtypes = ctypes.c_uint64, [ctypes.c_char_p, ctypes.c_ulong]
    return lambda data: f(data, len(data))


fnv = _load_fast()
assert fnv(b"") == fnv_slow(b"") == START
assert fnv(bytes(range(256)) * 9) == fnv_slow(bytes(range(256)) * 9)


def split_hash(h):
    s = f"{h:016x}"
    return f"{s[:6]}-{s[6:12]}-{s[12:]}"


def message(kind, frame=0, payload=b"", w=0, h=0, **wrong):
    """A message; keyword arguments replace header fields to break it on purpose."""
    f = dict(magic=b"BDGR", version=1, type=kind, length=len(payload), frame=frame & 0xFFFFFFFF,
             width=w, height=h, hash=None, reserved=0)
    f.update(wrong)
    if f["hash"] is None:
        f["hash"] = fnv(payload)
    return HEADER.pack(*(f[k] for k in ("magic", "version", "type", "length", "frame", "width", "height", "hash",
                                       "reserved"))) + payload


# ---- the picture: diagonal colour ramp that moves, one-pixel checkerboard, a moving bar, the frame number ----

FONT = {  # 3 wide, 5 high, one number per row
    "0": (7, 5, 5, 5, 7), "1": (2, 6, 2, 2, 7), "2": (7, 1, 7, 4, 7), "3": (7, 1, 7, 1, 7), "4": (5, 5, 7, 1, 1),
    "5": (7, 4, 7, 1, 7), "6": (7, 4, 7, 5, 7), "7": (7, 1, 1, 1, 1), "8": (7, 5, 7, 5, 7), "9": (7, 5, 7, 1, 7)}
WHITE, BLACK = b"\xff\xff\xff\xff", b"\x00\x00\x00\xff"
RAMP = b"".join(bytes(((x * 2) & 255, (x * 5 + 40) & 255, 255 - (x & 255), 255)) for x in range(W + 512 + H))
CHECK = [(WHITE + BLACK) * (W // 2), (BLACK + WHITE) * (W // 2)]
CELL = 8  # source pixels per digit dot


def pattern(n):
    """640x360 RGBA. Every row depends on n, so rows of two frames can never be mixed unseen."""
    shift = n % 512
    rows = [RAMP[(shift + y) * 4:(shift + y + W) * 4] for y in range(H)]
    for y in range(300, 340):
        rows[y] = CHECK[(y + n) & 1]
    bar = (n * 4) % (W - 8)
    for y in range(200, 280):
        r = rows[y]
        rows[y] = r[:bar * 4] + WHITE * 8 + r[(bar + 8) * 4:]
    text = str(n % 100000)
    for gy in range(5):
        line = BLACK * CELL
        for c in text:
            bits = FONT[c][gy]
            for gx in (4, 2, 1):
                line += (WHITE if bits & gx else BLACK) * CELL
            line += BLACK * CELL
        for k in range(CELL):
            y = 24 + gy * CELL + k
            r = rows[y]
            rows[y] = r[:24 * 4] + line + r[24 * 4 + len(line):]
    return b"".join(rows)


def frame_message(n, **wrong):
    p = pattern(n)
    return message(FRAME, n, p, W, H, **wrong)


class Closed(Exception):
    pass


class Client:
    """One accepted window host. Checks everything it receives against PROTOCOL.md."""

    def __init__(self, sock, code):
        self.sock, self.inputs = sock, []
        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        sock.settimeout(10)
        kind, frame, payload = self.read()
        assert (kind, frame) == (HELLO, 0), "first message must be HELLO"
        assert payload == code, "wrong session code"

    def exactly(self, n, at_start=False):
        data = b""
        while len(data) < n:
            try:
                part = self.sock.recv(n - len(data))
            except ConnectionResetError:
                part = b""
            if not part:
                if at_start and not data:
                    raise Closed()
                raise AssertionError("message from the host was cut off")
            data += part
        return data

    def read(self):
        magic, version, kind, length, frame, w, h, digest, reserved = HEADER.unpack(self.exactly(32, True))
        assert magic == b"BDGR" and version == 1 and reserved == 0 and (w, h) == (0, 0), "bad header from host"
        assert length == {HELLO: 16, INPUT_TYPE: 16, SHOWN: 0, BYE: 0}[kind], "bad length from host"
        payload = self.exactly(length)
        assert digest == fnv_slow(payload), "bad hash from host"
        return kind, frame, payload

    def note_input(self, frame, payload):
        kind, code, value, sequence, reserved = INPUT.unpack(payload)
        assert reserved == 0 and sequence == len(self.inputs), "bad input sequence"
        self.inputs.append((kind, code, value, frame))

    def wait_shown(self, n):
        """True when frame n was shown, False when the host said BYE or closed."""
        while True:
            try:
                kind, frame, payload = self.read()
            except Closed:
                return False
            if kind == INPUT_TYPE:
                self.note_input(frame, payload)
            elif kind == SHOWN:
                assert frame == n, f"SHOWN {frame}, expected {n}"
                return True
            elif kind == BYE:
                self.said_bye = True
                return False

    said_bye = False

    def wait_end(self):
        """Reads until the host closes; returns the SHOWN numbers seen."""
        shown = []
        try:
            while True:
                kind, frame, payload = self.read()
                if kind == INPUT_TYPE:
                    self.note_input(frame, payload)
                elif kind == SHOWN:
                    shown.append(frame)
                elif kind == BYE:
                    self.said_bye = True
        except TimeoutError:
            raise AssertionError(f"the host kept the connection open; frames it showed: {shown}") from None
        except Closed:
            return shown


class Game:
    def __init__(self, port=0, code=bytes(16)):
        self.server = socket.create_server(("127.0.0.1", port))
        self.server.settimeout(10)
        self.port, self.code, self.next, self.hashes = self.server.getsockname()[1], code, 0, {}

    def accept(self):
        return Client(self.server.accept()[0], self.code)

    def send_frame(self, client):
        n = self.next
        m = frame_message(n)
        self.hashes[n] = split_hash(HEADER.unpack(m[:32])[7])
        self.next += 1
        client.sock.sendall(m)
        return n

    def play(self, client, frames, pace=0.0):
        """Sends up to `frames` frames, one in flight; returns how many were shown."""
        start = time.monotonic()
        for i in range(frames):
            while pace and time.monotonic() < start + i / pace:
                pass  # sleep() was measured up to 120 ms late on a Mac with a locked screen
            if not client.wait_shown(self.send_frame(client)):
                return i
        return frames

    def close(self):
        self.server.close()


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, required=True)
    ap.add_argument("--frames", type=int, default=600)
    ap.add_argument("--pace", type=float, default=0.0)
    ap.add_argument("--code-file")
    o = ap.parse_args()
    g = Game(o.port, bytes.fromhex(open(o.code_file).read().strip()) if o.code_file else bytes(16))
    g.server.settimeout(None)
    while g.next < o.frames:
        c = g.accept()
        g.play(c, o.frames - g.next, o.pace)
        print(f"client gone or done: next_frame={g.next} inputs={c.inputs} bye={c.said_bye}")
        c.sock.close()
