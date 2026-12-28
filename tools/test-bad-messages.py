#!/usr/bin/env python3
"""Throws bad messages at a running pattern program, then checks that it still serves a good client.

Usage: test-bad-messages.py PROGRAM [PORT]
It starts PROGRAM (badger_window_pattern) with a random code, and writes that program's log to standard output at the end.
"""
import os, secrets, socket, struct, subprocess, sys, tempfile, time

HELLO, FRAME, INPUT, SHOWN, BYE = 1, 2, 3, 4, 5
WIDTH, HEIGHT = 640, 360
START, PRIME = 0xCBF2_9CE4_8422_2325, 0x100_0000_01B3


def fnv(data):
    h = START
    for byte in data:
        h = (h ^ byte) * PRIME & 0xFFFF_FFFF_FFFF_FFFF
    return h


def message(kind, payload=b"", frame=0, magic=b"BDGR", version=1, length=None, width=0, height=0, digest=None, reserved=0):
    length = len(payload) if length is None else length
    digest = fnv(payload) if digest is None else digest
    return magic + struct.pack("<HHIIHHQI", version, kind, length, frame, width, height, digest, reserved) + payload


def key(sequence, frame=0, kind=1, code=4, value=1, reserved=0, **header):
    return message(INPUT, struct.pack("<HHiII", kind, code, value, sequence, reserved), frame, **header)


class Client:
    def __init__(self, port):
        self.socket = socket.create_connection(("127.0.0.1", port), timeout=10)
        self.socket.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.socket.close()

    def send(self, data):
        self.socket.sendall(data)

    def exactly(self, count):
        data = bytearray()
        while len(data) < count:
            more = self.socket.recv(min(count - len(data), 1 << 16))
            if not more:
                raise EOFError("the game closed the connection")
            data += more
        return bytes(data)

    def frame(self, check=True):
        """The next frame's number. Checking the hash in Python takes a moment."""
        head = self.exactly(32)
        magic, version, kind, length, number, width, height, digest, reserved = struct.unpack("<4sHHIIHHQI", head)
        assert (magic, version, kind, width, height, reserved) == (b"BDGR", 1, FRAME, WIDTH, HEIGHT, 0), head
        assert length == width * height * 4, length
        pixels = self.exactly(length)
        assert not check or fnv(pixels) == digest, "the frame's hash is wrong"
        return number

    def shown(self, number):
        self.send(message(SHOWN, frame=number))

    def is_closed(self):
        """Reads until the game closes. A reset counts, since the game may leave bytes unread."""
        try:
            while self.socket.recv(1 << 16):
                pass
            return True
        except ConnectionError:
            return True
        except socket.timeout:
            return False


def main():
    program = sys.argv[1]
    port = int(sys.argv[2]) if len(sys.argv) > 2 else 0
    if not port:
        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0))
            port = probe.getsockname()[1]
    code = secrets.token_bytes(16)
    log = tempfile.TemporaryFile()
    game = subprocess.Popen([program, str(port)], stdin=subprocess.PIPE, stdout=log, stderr=log)
    game.stdin.write(code.hex().encode() + b"\n")
    game.stdin.close()
    failures, last = [], -1

    def report(name, passed):
        passed = passed and game.poll() is None
        print(("PASS: " if passed else "FAIL: ") + name, flush=True)
        if not passed:
            failures.append(name)

    def connect():
        for _ in range(100):
            try:
                return Client(port)
            except ConnectionRefusedError:
                time.sleep(0.05)
        raise SystemExit("FAIL: the game doesn't listen")

    hello = message(HELLO, code)

    def good(name, frames=2, bytewise=False):
        """A whole good session. Its frames have to follow those of the last one."""
        nonlocal last
        try:
            with connect() as c:
                for part in [hello[i:i + 1] for i in range(len(hello))] if bytewise else [hello]:
                    c.send(part)
                    if bytewise:
                        time.sleep(0.002)
                ok = True
                for i in range(frames):
                    number = c.frame(check=i == 0)
                    ok = ok and number == last + 1
                    last = number
                    both = key(i, number) + message(SHOWN, frame=number)
                    for part in [both[i:i + 1] for i in range(len(both))] if bytewise else [both]:
                        c.send(part)
                c.send(message(BYE))
                # The game may have sent one more frame before it read the BYE.
                rest = b""
                try:
                    while more := c.socket.recv(1 << 16):
                        rest += more
                except ConnectionError:
                    pass
                if len(rest) >= 32:
                    last = struct.unpack("<I", rest[12:16])[0]
            report(name, ok)
        except (OSError, EOFError, AssertionError) as error:
            report(f"{name} ({error!r})", False)

    def bad(name, data, greets=False, then_shut=False):
        """These bytes have to end the connection, before or after a hello."""
        nonlocal last
        try:
            with connect() as c:
                if greets:
                    c.send(hello)
                    last = c.frame(check=False)
                try:
                    c.send(data)
                    if then_shut:
                        c.socket.shutdown(socket.SHUT_WR)
                except ConnectionError:
                    pass
                report(name, c.is_closed())
        except (OSError, EOFError, AssertionError) as error:
            report(f"{name} ({error!r})", False)

    good("a good client")
    wrong = bytes([code[0] ^ 1]) + code[1:]
    for name, data in [
        ("wrong magic", message(HELLO, code, magic=b"BDGS")),
        ("wrong version", message(HELLO, code, version=2)),
        ("type 0", message(0, code)),
        ("type 6", message(6, code)),
        ("wrong length", message(HELLO, code, length=17)),
        ("huge length", message(HELLO, code, length=0xFFFF_FFFF)),
        ("wrong hash", message(HELLO, code, digest=fnv(code) ^ 1)),
        ("wrong reserved", message(HELLO, code, reserved=1)),
        ("wrong frame number", message(HELLO, code, frame=1)),
        ("wrong width", message(HELLO, code, width=1)),
        ("wrong code", message(HELLO, wrong)),
        ("INPUT before HELLO", key(0)),
        ("BYE before HELLO", message(BYE)),
        ("random bytes", secrets.token_bytes(4096)),
        ("a web browser", b"GET / HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n"),
    ]:
        bad(name, data)
    bad("header cut in half", hello[:16], then_shut=True)
    bad("payload cut in half", hello[:40], then_shut=True)
    bad("silence for 3 seconds", b"")
    bad("half a header, then silence", hello[:16])
    good("a good client after those")

    for name, make in [
        ("second HELLO", lambda n: hello),
        ("FRAME from the window", lambda n: message(FRAME, bytes(4), n, width=1, height=1)),
        ("SHOWN with a wrong number", lambda n: message(SHOWN, frame=n + 1)),
        ("SHOWN with a payload", lambda n: message(SHOWN, b"x", frame=n)),
        ("INPUT with a wrong hash", lambda n: key(0, n, digest=1)),
        ("INPUT with a wrong length", lambda n: key(0, n, length=15)),
        ("INPUT with a wrong kind", lambda n: key(0, n, kind=5)),
        ("INPUT with a wrong value", lambda n: key(0, n, value=2)),
        ("INPUT with a wrong reserved", lambda n: key(0, n, reserved=1)),
        ("INPUT with a wrong sequence", lambda n: key(1, n)),
        ("INPUT twice with one sequence", lambda n: key(0, n) + key(0, n)),
        ("BYE with a wrong hash", lambda n: message(BYE, digest=1)),
    ]:
        bad(name, make(last + 1), greets=True)
    bad("INPUT cut in half", key(0)[:40], greets=True, then_shut=True)
    bad("half an INPUT, then silence", key(0)[:40], greets=True)

    # It goes away in the middle of a frame.
    with connect() as c:
        c.send(hello)
        c.exactly(1000)
        last += 1
    good("a good client after half a frame")
    good("a good client, one byte at a time", frames=3, bytewise=True)
    good("20 more frames", frames=20)

    alive = game.poll() is None
    game.kill()
    game.wait()
    log.seek(0)
    text = log.read().decode(errors="replace")
    print("---- the game's log\n" + text)
    report_code = code.hex() not in text.lower()
    print(("PASS: " if report_code else "FAIL: ") + "the log doesn't have the code")
    if failures or not alive or not report_code:
        raise SystemExit(f"FAIL: {len(failures)} failed, alive={alive}")
    print("PASS: all, and the game never stopped")


main()
