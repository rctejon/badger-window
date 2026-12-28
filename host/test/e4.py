"""Early check E4: does an SDL3 window show our frames cleanly on this Mac?  e4.py HOST_PROGRAM OUT_DIR

Opens the real window three times: every drawn pixel checked, full speed for the frame intervals, 60 a second.
Prints PASS/FAIL for what must hold and plain numbers for what is only measured."""
import os
import re
import subprocess
import sys
import tempfile
import time

from fake_game import Game

program, out = sys.argv[1], sys.argv[2]
os.makedirs(out, exist_ok=True)
failed = 0


def check(name, good, detail=""):
    global failed
    failed += not good
    print(f"{'PASS' if good else 'FAIL'} {name} {detail}", flush=True)


def events(log, name):
    lines = [dict(re.findall(r"(\w+)=(\S+)", line)) for line in open(log)]
    return [e for e in lines if e.get("event") == name]


def percentile(values, p):
    v = sorted(values)
    return v[min(len(v) - 1, round(p / 100 * (len(v) - 1)))]


tool = os.path.join(tempfile.mkdtemp(), "screen_state")
subprocess.run(["clang", "-Wall", "-Wextra", "-Werror", os.path.join(os.path.dirname(os.path.abspath(__file__)), "screen_state.c"),
                "-framework", "ApplicationServices", "-o", tool], check=True)


def screen(*pid):
    return subprocess.run([tool, *map(str, pid)], capture_output=True, text=True).stdout.strip()


def screenshot(pid):
    state = screen(pid)
    print("INFO screen:", state)
    found = re.search(r"window=(\d+)", state)
    if not found:
        print("INFO real screenshot: not possible, no window id")
        return
    path = os.path.join(out, "e4-screenshot.png")
    if os.path.exists(path):
        os.remove(path)
    r = subprocess.run(["/usr/sbin/screencapture", "-x", "-o", f"-l{found[1]}", path], capture_output=True, text=True)
    print(f"INFO real screenshot: exit={r.returncode} saved={os.path.exists(path)} {(r.stdout + r.stderr).strip()}")


def run(name, frames, *args, pace=0.0, shot_at=None):
    g = Game()
    g.server.settimeout(60)
    log = os.path.join(out, f"e4-{name}.log")
    p = subprocess.Popen([program, "--port", str(g.port), "--frames", str(frames), "--exit-after", "100", "--log", log, *args])
    try:
        c = g.accept()
        if shot_at:
            g.play(c, shot_at)
            screenshot(p.pid)
        g.play(c, frames - g.next, pace)
        c.wait_end()
        c.sock.close()
        check(f"{name}: clean exit with BYE", p.wait(20) == 0 and c.said_bye)
    finally:
        if p.poll() is None:
            p.kill()
        g.close()
    shown = events(log, "frame_shown")
    good = [int(e["frame"]) for e in shown] == list(range(frames)) and all(e["hash"] == g.hashes[int(e["frame"])] for e in shown)
    check(f"{name}: {frames} frames in order, every hash equal to the game's", good)
    return log, shown, c


def intervals(name, log, shown, target_ms=None):
    t = [float(e["t"]) * 1000 for e in shown][30:]  # the first 30 are start-up
    d = [b - a for a, b in zip(t, t[1:])]
    hz = float(events(log, "window_open")[0]["refresh_hz"])
    step = target_ms or 1000 / hz
    print(f"INFO {name}: refresh {hz:.0f} Hz, expected step {step:.2f} ms, {len(d)} intervals, mean {sum(d) / len(d):.2f} ms, "
          + ", ".join(f"p{p} {percentile(d, p):.2f}" for p in (1, 5, 50, 95, 99)) + f", max {max(d):.2f} ms; "
          f"{sum(x > 1.5 * step for x in d)} longer than 1.5 steps")
    # Present returns when a picture is queued, not when it lights up, so it can alternate short and long.
    two = [(b - a) / 2 for a, b in zip(t, t[2:])]
    print(f"INFO {name}: the same as averages of two frames: " + ", ".join(f"p{p} {percentile(two, p):.2f}" for p in (1, 5, 50, 95, 99))
          + f" ms; {(t[-1] - t[0]) / step / len(d):.2f} steps used per frame")


print("INFO load:", " ".join(f"{x:.0f}" for x in os.getloadavg()), "| screen:", screen())
log, shown, c = run("pixels", 600, "--check-readback", "--snapshot", os.path.join(out, "e4-window-300.bmp") + "@300",
                    "--synthetic-key", "4@200", shot_at=100)
check("pixels: every pixel of all 600 drawn windows is right (each source pixel is one even block)",
      all(e["readback"] == "ok" for e in shown))
snap = events(log, "snapshot")[0]
check("pixels: whole-number scale", int(snap["scale"]) >= 1, f"scale {snap['scale']}, window {snap['size']} pixels")
opened = events(log, "window_open")[0]
check("window: screen sync on, GPU renderer", opened["vsync"] == "1" and opened["renderer"] != "software",
      f"{opened['video']} {opened['renderer']} {opened['sdl']}")
check("key: down and up arrive once with the frame on screen", c.inputs == [(1, 4, 1, 200), (1, 4, 0, 202)], str(c.inputs))
time.sleep(0.5)
log, shown, _ = run("fullspeed", 660)
intervals("fullspeed", log, shown)
log, shown, _ = run("sixty", 630, pace=60.0)
intervals("sixty", log, shown, 1000 / 60)
print("INFO load:", " ".join(f"{x:.0f}" for x in os.getloadavg()))
bmp = os.path.join(out, "e4-window-300.bmp")
if subprocess.run(["/usr/bin/sips", "-s", "format", "png", bmp, "--out", bmp[:-3] + "png"], capture_output=True).returncode == 0:
    os.remove(bmp)
print("E4:", "FAIL" if failed else "PASS")
sys.exit(1 if failed else 0)
