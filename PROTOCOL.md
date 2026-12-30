# KeyDongle protocol

## Bluetooth LE

Service `6b0d0001-4b45-5944-4f4e-474c45000000`

| Characteristic | UUID | Properties |
|---|---|---|
| Command | `6b0d0002-…` | write, write-without-response (encrypted + authenticated) |
| Status | `6b0d0003-…` | read, notify (encrypted + authenticated) |

Every command is one write. The first byte is the opcode. Writes are executed in order.

| Op | Name | Payload | Notes |
|---|---|---|---|
| `0x01` | Key report | `mods, k1..k6` | Raw boot-keyboard report: HID usage codes. Send `01 00` to release. mods: 1 Ctrl, 2 Shift, 4 Alt, 8 GUI (+ <<4 for right-hand). |
| `0x02` | Type text | ASCII bytes | Typed with the US layout. Max ~180 bytes per write (iOS MTU). |
| `0x03` | Mouse (relative) | `buttons, dx, dy, wheel` | int8 each. buttons: 1 left, 2 right, 4 middle. Ignored in BIOS mode. |
| `0x04` | Mouse (absolute) | `buttons, x16, y16` | Little-endian, 0..32767. Ignored in BIOS mode. |
| `0x05` | Consumer key | `usage16` | Little-endian, tapped. E.g. `E9` vol+, `EA` vol−, `E2` mute, `CD` play/pause. Ignored in BIOS mode. |
| `0x06` | Release all | – | Also sent automatically when the phone disconnects. |
| `0x07` | Ping | – | Makes the dongle push a status update. |

Status is ASCII, e.g. `host=os;usb=1;caps=0;num=1;temp=52`. `temp` is the chip's own
temperature in °C, not the case's. `host=bios` means the host asked
for HID boot protocol (BIOS/UEFI): only the keyboard works there.

## Wi-Fi

Same commands and status text, over a WebSocket at `ws://192.168.4.1/ws`:

1. `GET /token` returns a 32-character token (new each time Wi-Fi is turned on).
2. The first message must be binary: `0xF0` followed by the token. Anything else closes the socket.
3. After that, each binary message is one command, up to 244 bytes. Status arrives as text messages.
4. `0xF1` followed by 8–20 ASCII characters sets a new network password and restarts the network.
5. Send a ping (`0x07`) at least every 10 s, or the dongle releases all keys and disconnects.
