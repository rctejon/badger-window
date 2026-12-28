# badger-window

The window of Badger Engine. The game (Rattle) sends pictures over TCP, and a small native program shows them and sends back
what the player did. [`PROTOCOL.md`](PROTOCOL.md) is the format between the two.

Part of [Badger Engine](https://github.com/rctejon/badger), a pure-Rattle 3D game engine.

| Path | What it is |
|---|---|
| `src/`, `specs/`, `proofs/` | `badger_window`: the messages and the order they come in. Proved, total, with no IO |
| `shell/` | `badger_window_shell`: the game's socket. The only library here that does IO |
| `pattern/` | `badger_window_pattern`: a program that sends a moving test picture |
| `host/` | The native window |
| `tools/` | The checks |

## What is proved

- `decode_header` never panics or reads outside its 32 bytes. It gives `Ok h` exactly if `h` obeys every rule for a header
  (`Obeys` in `specs/Lib.antt`) and the bytes are `h`'s. So `decode(encode(h))` is `Ok h`, which `round_trip` also states.
- The same for INPUT's 16 bytes. The hash is FNV-1a as `specs/Lib.antt` defines it.
- `Link` takes one byte at a time, and no index leaves its 48 bytes of buffer. A client is greeted only if its last 16 bytes
  are the code. An INPUT has the next sequence number, a SHOWN has the number of the frame that was waited for, and a second
  frame isn't sent before that.

The socket, the clock and the native window are tested, not proved. So is `parse_code`, beyond that it can't fail.

## For a game

```rattle
let mut window = Window::listen(port, read_code()?)?;       // the code is a line of 32 hex digits on standard input
let events = window.send_frame(&pixels, 640, 360)?;         // waits for a window, and until it has shown the picture
let events = window.poll(Duration::from_millis(2))?;        // events between frames
```

A client that says no hello, or stops in the middle of a message, is closed after 3 seconds. The log goes to standard error:
`window: opened`, `window: key code=4 value=1 sequence=0 frame=12`, `window: closed reason=bye`.

## Checks (in the Linux VM)

```
tools/check.sh               # the proved crate
tools/check.sh --all         # also its tests, the shell and the pattern program, which it copies to ~/badger_window_pattern
tools/negative-control.sh    # three broken copies have to be rejected
tools/test-bad-messages.py ~/badger_window_pattern
tools/test-600-frames.py ~/badger_window_pattern
```
