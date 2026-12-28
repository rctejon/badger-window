"""Runs a real host program against the fake game over a socket.

socket_tests.py HOST_PROGRAM WORK_DIR [--sdl] [--only NAME]
--sdl adds the tests that need SDL (drawn pixels, virtual gamepad). Prints PASS/FAIL lines; exit 1 on any FAIL.
"""
import argparse
import os
import re
import socket
import struct
import subprocess
import sys
import time

import fake_game as fg
from fake_game import BYE, FRAME, HEADER, HELLO, INPUT_TYPE, SHOWN, Client, Game, message

ap = argparse.ArgumentParser()
ap.add_argument("program")
ap.add_argument("work")
ap.add_argument("--sdl", action="store_true")
ap.add_argument("--only")
opt = ap.parse_args()
os.makedirs(opt.work, exist_ok=True)


class Host:
    def __init__(self, name, port, *args):
        self.log = os.path.join(opt.work, name + ".log")
        self.err = open(os.path.join(opt.work, name + ".err"), "w+")
        if os.path.exists(self.log):
            os.remove(self.log)
        cmd = [opt.program, "--port", str(port), "--log", self.log, *map(str, args)]
        if "--exit-after" not in cmd:
            cmd += ["--exit-after", "90"]
        self.p = subprocess.Popen(cmd, stdout=self.err, stderr=self.err)

    def end(self, want=0, timeout=20):
        try:
            code = self.p.wait(timeout)
        except subprocess.TimeoutExpired:
            self.p.kill()
            raise AssertionError("the host did not end")
        finally:
            self.err.seek(0)
            text = self.err.read()
            self.err.close()
        assert code == want, f"exit code {code}, expected {want}: {text[-1500:]}"

    def stop(self):
        if self.p.poll() is None:
            self.p.kill()
            self.p.wait()

    def events(self, name):
        out = []
        for line in open(self.log):
            f = dict(re.findall(r"(\w+)=(\S+)", line))
            if f.get("event") == name:
                out.append(f)
        return out


def small(n, w=16, h=9, **wrong):
    return message(FRAME, n, bytes((i * 7 + n) & 255 for i in range(w * h * 4)), w, h, **wrong)


def number(text):
    return int(text.replace("_", ""))


def check_frames(host, game, first, last, readback=None):
    shown = host.events("frame_shown")
    assert [number(e["frame"]) for e in shown] == list(range(first, last)), "frames missing, doubled or out of order"
    for e in shown:
        assert e["hash_ok"] == "1" and e["hash"] == game.hashes[number(e["frame"])], "hash differs"
        assert readback is None or e["readback"] == readback, f"drawn pixels: {e['readback']}"
    return len(shown)


def test_frames_in_order():
    g = Game()
    h = Host("frames", g.port, "--frames", 600)
    try:
        c = g.accept()
        assert g.play(c, 600) == 600
        c.wait_end()
        assert c.said_bye, "no BYE"
        c.sock.close()
        h.end()
        return f"{check_frames(h, g, 0, 600)} frames in order, every hash equal to the game's"
    finally:
        h.stop()


def test_drawn_pixels():
    g = Game()
    h = Host("pixels", g.port, "--frames", 60, "--check-readback", "--window", "700x500")
    try:
        c = g.accept()
        g.play(c, 60)
        c.wait_end()
        c.sock.close()
        h.end()
        return f"{check_frames(h, g, 0, 60, 'ok')} frames read back, every pixel right (window with bars)"
    finally:
        h.stop()


def bad_cases():
    n = 1  # frame 0 was good
    p = small(n)[32:]
    big = 4096 * 4096 * 4
    yield "wrong magic", small(n, magic=b"BDGX"), "bad_magic"
    yield "text", b"GET / HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n", "bad_magic"
    yield "version 0", small(n, version=0), "bad_version"
    yield "version 2", small(n, version=2), "bad_version"
    yield "type 0", small(n, type=0), "bad_type"
    yield "type 6", small(n, type=6), "bad_type"
    yield "HELLO from the game", message(HELLO, 0, bytes(16)), "bad_direction"
    yield "SHOWN from the game", message(SHOWN, 0), "bad_direction"
    yield "INPUT from the game", message(INPUT_TYPE, 0, bytes(16)), "bad_direction"
    yield "length one short", message(FRAME, n, p[:-1], 16, 9), "bad_length"
    yield "length one long", message(FRAME, n, p + b"x", 16, 9), "bad_length"
    yield "length 0", message(FRAME, n, b"", 16, 9), "bad_length"
    yield "length for a quarter of the frame", message(FRAME, n, p[:144], 16, 9), "bad_length"
    yield "length max", small(n, length=0xFFFFFFFF), "bad_length"
    yield "BYE with a payload", message(BYE, 0, b"abcd"), "bad_length"
    yield "BYE with a frame number", message(BYE, 5), "bad_frame_number"
    yield "width 0", small(n, width=0, length=0), "bad_size"
    yield "height 0", small(n, height=0, length=0), "bad_size"
    yield "0 x 0", message(FRAME, n), "bad_size"
    yield "4097 wide", small(n, width=4097, length=4097 * 9 * 4), "bad_size"
    yield "65535 x 65535, wrapped length", small(n, width=65535, height=65535, length=(65535 * 65535 * 4) & 0xFFFFFFFF), "bad_size"
    yield "BYE with a width", message(BYE, 0, width=1), "bad_size"
    yield "reserved 1", small(n, reserved=1), "bad_reserved"
    yield "hash 0", small(n, hash=0), "bad_hash"
    yield "one payload bit", small(n)[:-1] + bytes([small(n)[-1] ^ 1]), "bad_hash"
    yield "BYE with a wrong hash", message(BYE, 0, hash=1), "bad_hash"
    yield "one bit of a full picture", fg.frame_message(n)[:-1] + b"\x00", "bad_hash"
    yield "frame number again", small(0), "wrong_frame_order"
    yield "frame number skipped", small(2), "wrong_frame_order"
    yield "header cut", small(n)[:17], "cut_off"
    yield "payload cut in half", small(n)[:32 + 288], "cut_off"
    yield "full picture cut in half", fg.frame_message(n)[:460000], "cut_off"
    yield "largest frame, cut", HEADER.pack(b"BDGR", 1, FRAME, big, n, 4096, 4096, 0, 0) + bytes(5000), "cut_off"
    yield "stops half way, stays open", small(n)[:100], "stalled"


def test_bad_messages():
    g = Game()
    h = Host("bad", g.port, "--stall-ms", 700)
    cases = list(bad_cases())
    try:
        for i, (name, data, reason) in enumerate(cases):
            for one_by_one in ([False, True] if len(data) < 1000 else [False]):
                c = g.accept()
                assert c.sock.sendall(small(0)) is None and c.wait_shown(0), f"{name}: good frame before it not shown"
                try:
                    if one_by_one:
                        for b in data:
                            c.sock.sendall(bytes([b]))
                    else:
                        c.sock.sendall(data)
                    if reason == "cut_off":
                        c.sock.shutdown(socket.SHUT_WR)
                except (BrokenPipeError, ConnectionResetError):
                    pass
                try:
                    shown = c.wait_end()
                except AssertionError as e:
                    raise AssertionError(f"{name}: {e}") from None
                c.sock.close()
                assert shown == [], f"{name}: the host showed frame {shown}"
                assert h.p.poll() is None, f"{name}: the host ended with {h.p.poll()}"
                last = h.events("bad_message")[-1]["reason"]
                assert last == reason, f"{name}: closed because of {last}, expected {reason}"
        # still alive and useful
        c = g.accept()
        c.sock.sendall(small(0))
        assert c.wait_shown(0)
        c.sock.sendall(message(BYE))
        c.wait_end()
        c.sock.close()
        g.close()
        h.p.terminate()
        code = h.p.wait(10)
        assert code == 0 or not opt.sdl, f"exit code {code} after SIGTERM"
        shown = h.events("frame_shown")
        assert all(e["frame"] == "0" for e in shown), "a bad frame was shown"
        assert len(h.events("bad_message")) == len(shown) - 1, "every bad message is logged once"
        return f"{len(cases)} kinds, {len(shown) - 1} bad messages, {len(shown)} reconnects with a good frame, no crash"
    finally:
        h.stop()


def test_two_frames_at_once():
    g = Game()
    h = Host("two", g.port)
    try:
        c = g.accept()
        c.sock.sendall(fg.frame_message(0) + small(1))
        shown = c.wait_end()
        c.sock.close()
        assert shown in ([], [0]) and h.events("bad_message")[-1]["reason"] == "frame_before_shown"
        return "a second frame before SHOWN closes the connection"
    finally:
        h.stop()


def test_any_split():
    g = Game()
    h = Host("split", g.port, "--frames", 6)
    try:
        c = g.accept()
        for i, piece in enumerate((1, 2, 31, 33, 100)):
            m = small(i)
            g.hashes[i] = fg.split_hash(HEADER.unpack(m[:32])[7])
            for at in range(0, len(m), piece):
                c.sock.sendall(m[at:at + piece])
                if piece > 2:
                    time.sleep(0.002)
            assert c.wait_shown(i)
        g.next = 5
        m = fg.frame_message(5)
        g.hashes[5] = fg.split_hash(HEADER.unpack(m[:32])[7])
        for b in m[:40]:
            c.sock.sendall(bytes([b]))
            time.sleep(0.001)
        c.sock.sendall(m[40:])
        assert c.wait_shown(5)
        c.wait_end()
        c.sock.close()
        h.end()
        check_frames(h, g, 0, 6)
        return "pieces of 1, 2, 31, 33 and 100 bytes decode"
    finally:
        h.stop()


def test_keys_once():
    g = Game()
    h = Host("keys", g.port, "--frames", 120, "--synthetic-key", "4@10", "--synthetic-key", "44@10",
             "--synthetic-key", "79@60", "--synthetic-key", "4@117")
    try:
        c = g.accept()
        assert g.play(c, 120) == 120
        c.wait_end()
        c.sock.close()
        h.end()
        want = [(1, 4, 1, 10), (1, 44, 1, 10), (1, 4, 0, 12), (1, 44, 0, 12), (1, 79, 1, 60), (1, 79, 0, 62),
                (1, 4, 1, 117)]
        got = c.inputs
        assert got[:7] == want and got[7:] in ([], [(1, 4, 0, 119)]), f"got {got}"
        sent = h.events("input_sent")
        assert [(int(e["code"]), int(e["value"]), number(e["frame"])) for e in sent] == [x[1:] for x in got]
        return f"{len(got)} key events, each once, right frame number, no repeats"
    finally:
        h.stop()


def test_gamepad():
    g = Game()
    h = Host("pad", g.port, "--virtual-gamepad", 20)
    try:
        c = g.accept()
        g.play(c, 80)
        want = [(4, 0, 1), (2, 1, 1), (2, 1, 0), (3, 1, -12345), (3, 1, 0), (4, 0, 0)]  # SDL centres a removed pad
        got = c.inputs
        assert [i[:3] for i in got] == want, f"got {got}"
        frames = [i[3] for i in got]
        assert frames == sorted(frames) and frames[0] >= 20, f"frames {frames}"
        c.sock.close()
        return f"connect, button, axis and remove, each once, at frames {frames}"
    finally:
        h.stop()


def test_close_and_reopen():
    g = Game()
    a = Host("close-a", g.port, "--close-at-frame", 49)
    b = None
    try:
        c = g.accept()
        g.play(c, 200)
        assert c.said_bye or not c.wait_end(), "no clean close"
        c.sock.close()
        a.end()
        first = g.next
        last = number(a.events("frame_shown")[-1]["frame"])
        assert last == 49 and first in (50, 51), f"last shown {last}, next {first}"
        b = Host("close-b", g.port, "--frames", 50)
        c = g.accept()
        assert g.play(c, 50) == 50
        c.wait_end()
        c.sock.close()
        b.end()
        check_frames(b, g, first, first + 50)
        return f"closed at frame 49; a new window went on at {first} with the same game"
    finally:
        a.stop()
        if b:
            b.stop()


def test_reconnect():
    g = Game()
    h = Host("reconnect", g.port, "--frames", 90)
    try:
        for how in ("close", "reset", "bye"):
            c = g.accept()
            assert g.play(c, 30) == 30
            if how == "reset":
                c.sock.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
            if how == "bye":
                c.wait_end()
            c.sock.close()
        h.end()
        check_frames(h, g, 0, 90)
        assert len(h.events("connection_open")) == 3
        return "one window, three connections, 90 frames in order"
    finally:
        h.stop()


def test_starts_before_the_game():
    g = Game()
    port = g.port
    g.close()
    h = Host("early", port, "--frames", 3)
    try:
        time.sleep(1.5)
        g = Game(port)
        c = g.accept()
        assert g.play(c, 3) == 3
        c.wait_end()
        c.sock.close()
        h.end()
        return "retried until the game listened"
    finally:
        h.stop()


def test_not_frozen_by_the_network():
    g = Game()
    h = Host("frozen", g.port, "--exit-after", 2)
    try:
        start = time.monotonic()
        c = g.accept()
        c.sock.sendall(small(0)[:50])
        h.end(timeout=6)
        took = time.monotonic() - start
        assert took < 4
        c.wait_end()
        assert c.said_bye
        c.sock.close()
        return f"half a message pending, still left on time ({took:.1f} s)"
    finally:
        h.stop()


def test_session_code():
    code = os.urandom(16)
    path = os.path.join(opt.work, "code")

    def write(text):
        with open(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600), "w") as f:
            f.write(text)

    try:
        for bad in ("", code.hex()[:-1], code.hex() + "0", "zz" + code.hex()[2:], code.hex() + "\n\n"):
            write(bad)
            h = Host("code-bad", 9, "--code-file", path)
            h.end(want=2)
        write(code.hex() + "\n")
        g = Game(code=code)
        h = Host("code", g.port, "--frames", 2, "--code-file", path)
        try:
            c = g.accept()  # checks the code
            g.play(c, 2)
            c.wait_end()
            c.sock.close()
            h.end()
        finally:
            h.stop()
        for name in ("code.log", "code.err", "code-bad.err"):
            text = open(os.path.join(opt.work, name)).read()
            assert code.hex() not in text and code.hex()[:12] not in text, "the code was printed"
        return "sent as given, never printed, 5 malformed files refused"
    finally:
        os.remove(path)


TESTS = [test_frames_in_order, test_bad_messages, test_two_frames_at_once, test_any_split, test_keys_once,
         test_close_and_reopen, test_reconnect, test_starts_before_the_game, test_not_frozen_by_the_network,
         test_session_code]
if opt.sdl:
    TESTS += [test_drawn_pixels, test_gamepad]

failed = 0
for t in TESTS:
    name = t.__name__[5:]
    if opt.only and opt.only != name:
        continue
    begin = time.monotonic()
    try:
        print(f"PASS {name}: {t()} [{time.monotonic() - begin:.1f} s]", flush=True)
    except Exception as e:  # a failure of any kind is a failed test
        failed += 1
        print(f"FAIL {name}: {type(e).__name__}: {e}", flush=True)
sys.exit(1 if failed else 0)
