# KeyDongle

DIY take on the [Openterface KeyMod](https://openterface.com/keymod/), built on a LilyGO
T-Dongle S3. Plug it into any computer and it shows up as a USB keyboard and mouse, with no
driver, and it works in BIOS/UEFI. Your iPhone drives it over Bluetooth LE.

- `src/main.cpp`: firmware (Arduino core 3.x, NimBLE)
- `docs/index.html`: phone controller (Web Bluetooth): trackpad, live typing, special keys,
  shortcuts, media keys, BIOS-key repeat, compose & saved text
- `PROTOCOL.md`: the BLE command format, if you want to drive it from something else

## Build and flash

```sh
uvx --python 3.13 --from platformio pio run                # build
# hold the dongle's button while plugging it into the Mac (download mode), then:
uvx --python 3.13 --from platformio pio run -t upload
```

Unplug and plug it back in after flashing. Because the USB port is the keyboard, there is no
serial monitor. Every later flash also needs the button held while plugging in.

## Pair the iPhone

Safari has no Web Bluetooth, so use the free **Bluefy** browser on iPhone.

1. Open https://abesc.github.io/keydongle/ in Bluefy (GitHub Pages serves `docs/`).
2. Plug the dongle in. On first boot the pairing window is open (the screen says
   "Pairing open"). Later, short-press the button to open it for 2 minutes.
3. Tap **Connect**, pick KeyDongle, and type the 6-digit code from the dongle's screen into the
   iOS prompt.

Paired phones reconnect without a code. Hold the button 5 s to forget all phones. After that
(or after reflashing with an erase), also tap "Forget This Device" for KeyDongle in iOS
Settings → Bluetooth, or the iPhone will keep failing to reconnect.

Security: only a phone that has seen the code on the dongle's screen can pair. Outside the
pairing window no code is shown, and any bond made anyway is deleted at once.

## Screen and LED

| Screen | LED | Meaning |
|---|---|---|
| Waiting | dim blue | advertising, no phone |
| Pairing open | cyan | new phones may pair |
| Pairing code 123456 | yellow | type this on the phone |
| Connected | green | ready |

Top right shows `OS`, `BIOS` (boot protocol: keyboard only, mouse ignored) or `no USB`.

## Tested

2026-12-30, on a real T-Dongle S3: flashing, the screen, USB keyboard and mouse on a Mac, and
control from an iPhone in Bluefy.

If the screen on another board is blank, mirrored or the wrong colours, adjust the TFT flags in
`platformio.ini`.

## Not verified yet

- Behaviour in real BIOSes, and how quickly the phone reconnects after the target reboots.

## Ideas

Wi-Fi controller page served by the dongle itself (works in Safari, no Bluefy), USB serial
console to the target, the microSD card as a USB drive, Home Assistant hooks.
