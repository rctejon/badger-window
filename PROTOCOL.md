# Window protocol, version 1

The game (Rattle, in the Linux VM) listens on `127.0.0.1:<port>`. The window host (SDL3, on the Mac or on Linux) connects, and retries until it can.
One client at a time. All numbers are little-endian. Every message is a 32-byte header followed by `payload length` bytes.

| Offset | Size | Field | Rule |
|---|---|---|---|
| 0 | 4 | magic | the bytes `BDGR` |
| 4 | 2 | version | 1 |
| 6 | 2 | type | 1 to 5, below |
| 8 | 4 | payload length | exactly what the type says; never above 4096 * 4096 * 4 |
| 12 | 4 | frame number | see each type |
| 16 | 2 | width | FRAME: 1 to 4096. Others: 0 |
| 18 | 2 | height | FRAME: 1 to 4096. Others: 0 |
| 20 | 8 | payload hash | FNV-1a, 64 bits, of the payload bytes (of nothing when the length is 0) |
| 28 | 4 | reserved | 0 |

| Type | Name | From | Payload | Frame number |
|---|---|---|---|---|
| 1 | HELLO | host | 16 bytes: the session code | 0 |
| 2 | FRAME | game | width * height * 4 bytes, RGBA, top row first | number of this frame, from 0, +1 per frame sent |
| 3 | INPUT | host | 16 bytes, below | frame on screen when it happened |
| 4 | SHOWN | host | none | frame that was just shown |
| 5 | BYE | either | none | 0 |

INPUT payload: `kind` u16 (1 key, 2 gamepad button, 3 gamepad axis, 4 gamepad connected or removed), `code` u16 (SDL scancode, button or axis number),
`value` i32 (1 pressed, 0 released, or the axis value), `sequence` u32 (from 0, +1 per INPUT on this connection), `reserved` u32 = 0.
For kinds 1, 2 and 4, `value` is 0 or 1; anything else is an error. Key repeats are not sent.
The game does not check an INPUT's frame number against the frames it sent.

## Order

1. The host connects and sends HELLO. The code is 16 random bytes made by the launcher for one game session and given to both sides outside the socket.
   Any other first message, or a wrong code, closes the connection. The game then goes on listening.
2. The game sends a FRAME, then waits for its SHOWN before the next one: one frame in flight. INPUT may arrive at any time after HELLO.
3. The host checks the header and the hash, shows the frame, then sends SHOWN with its number.
4. Closing the window sends BYE (or just closes). The game keeps its state and listens again; the next client gets the next frame number.

5. The first FRAME on a connection may have any number; later ones go up by 1. A frame that was sent but not shown before a close is lost.
6. No INPUT is sent before the first SHOWN of a connection. Held keys count as released when a connection ends. A gamepad that is there is
   reported again after the first frame of each connection (kind 4, code 0, value 1).

## Errors

A FRAME sent before the last one's SHOWN is an error. Either side may close a connection on which a message stops half way for some seconds.

A header that breaks any rule above, a wrong hash, a wrong SHOWN number or a cut-off message closes the connection. Nothing from a bad message is shown or used.
TCP may split messages anywhere, down to one byte at a time, so both sides collect bytes until a whole message is there.
