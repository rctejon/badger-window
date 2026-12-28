# Window host

`badger-window` shows the frames of one game in an SDL3 window and sends keys and the first gamepad back. The messages are in `../PROTOCOL.md`.

```
host/fetch-sdl3.sh                 # macOS: official SDL3, checked, to ~/.badger-vm/sdl3 (Linux: system package)
host/build.sh                      # to ~/.badger-vm/build/host/badger-window
badger-window --port N --code-file PATH [--log PATH]
host/test/run.sh OUT_DIR           # every test; --no-window and --no-vm leave parts out and say so
```

| File | Job |
|---|---|
| `protocol.c` | Encoder, decoder, hash. Pure: bytes in any split go in, whole checked messages come out |
| `net.c` | The socket, on its own thread. Connects, retries, one frame in flight, BYE at the end |
| `main.c` | Window, drawing, events. Never waits for the network |
| `fit.h` | Largest whole-number scale that fits, centred. A window smaller than the frame gets a shrunk picture |
| `options.c`, `log.c` | Command line; log |

**Frame number of an input:** the frame that was on screen at the time SDL gave the event. Input before the first frame of a connection is dropped and logged.
**Gamepad:** "connected" is sent again after the first frame of each new connection. From then on every axis counts as 0 until a value is sent; equal values are not sent twice.
**After a lost connection** the last picture stays and the host tries again after 50 ms, then slower, up to once a second.
**A message that stops half way** for 5 seconds (`--stall-ms`) closes the connection.

## Log

One line per event, `t=SECONDS event=NAME key=value ...`. Numbers of 8 or more digits are split with `_`, hashes with `-`.

| Event | Meaning |
|---|---|
| `window_open` | SDL version, renderer, screen sync, size in pixels, refresh rate |
| `connection_open`, `connection_closed` | `conn`, and `reason`: `window_closed`, `bye_received`, `game_closed`, `connection_lost`, `bad_message`, `send_queue_full`, `cannot_show` |
| `frame_shown` | `conn frame size hash hash_ok readback present_us`, written after the present call returned |
| `input_sent` | `conn seq frame kind code value`, written after the last byte went to the socket |
| `input_dropped` | input that had no live connection with a frame |
| `bad_message` | `reason`: a header rule (`bad_...`), `cut_off`, `stalled`, `wrong_frame_order`, `frame_before_shown` |
