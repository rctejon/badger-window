#!/usr/bin/env python3
"""Takes 600 frames from the pattern program as a window would, and checks their order, their size and that it ends well.

Usage: test-600-frames.py PROGRAM. It checks the hash of every 50th frame, since that is slow in Python.
"""
import secrets, socket, struct, subprocess, sys, time

FRAMES = 600


def fnv(data):
    h = 0xCBF2_9CE4_8422_2325
    for byte in data:
        h = (h ^ byte) * 0x100_0000_01B3 & 0xFFFF_FFFF_FFFF_FFFF
    return h


def message(kind, payload=b"", frame=0):
    return b"BDGR" + struct.pack("<HHIIHHQI", 1, kind, len(payload), frame, 0, 0, fnv(payload), 0) + payload


def exactly(connection, count):
    data = bytearray(count)
    view, have = memoryview(data), 0
    while have < count:
        more = connection.recv_into(view[have:])
        assert more, "the game closed the connection"
        have += more
    return data


with socket.socket() as probe:
    probe.bind(("127.0.0.1", 0))
    port = probe.getsockname()[1]
code = secrets.token_bytes(16)
game = subprocess.Popen([sys.argv[1], str(port), str(FRAMES)], stdin=subprocess.PIPE, stderr=subprocess.PIPE)
game.stdin.write(code.hex().encode() + b"\n")
game.stdin.close()
for _ in range(100):
    try:
        window = socket.create_connection(("127.0.0.1", port), timeout=10)
        break
    except ConnectionRefusedError:
        time.sleep(0.05)
window.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
window.sendall(message(1, code))
start = time.monotonic()
checking = 0
for expected in range(FRAMES):
    magic, version, kind, length, frame, width, height, digest, reserved = struct.unpack("<4sHHIIHHQI", exactly(window, 32))
    assert (magic, version, kind, frame, width, height, reserved) == (b"BDGR", 1, 2, expected, 640, 360, 0), (kind, frame)
    assert length == 640 * 360 * 4
    pixels = exactly(window, length)
    if expected % 50 == 0:
        before = time.monotonic()
        assert fnv(pixels) == digest, f"frame {expected} has a wrong hash"
        checking += time.monotonic() - before
    window.sendall(message(4, frame=expected))
seconds = time.monotonic() - start - checking
assert exactly(window, 32) == message(5), "the game didn't say goodbye"
log = game.stderr.read().decode()
assert game.wait(timeout=10) == 0, log
print(log + f"PASS: {FRAMES} frames in order, {FRAMES / seconds:.0f} per second without the time for hashing in Python")
