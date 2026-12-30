# KeyDongle

DIY take on the [Openterface KeyMod](https://openterface.com/keymod/), built on a LilyGO
T-Dongle S3. Plug it into any computer and it shows up as a USB keyboard and mouse, with no
driver, and it works in BIOS/UEFI. Any phone or laptop drives it over
the dongle's own Wi-Fi, or an iPhone over Bluetooth LE.

- `src/main.cpp`: firmware (Arduino core 3.x, NimBLE)
- `src/wifi_ctl.cpp`: Wi-Fi network and web server
- `docs/index.html`: controller page, for both Bluetooth and Wi-Fi: trackpad, live typing, special keys,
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

## Control over Wi-Fi (the default)

Works in any browser. Wi-Fi comes on every time the dongle is plugged in.

1. Join the `KeyDongle` network: scan the code on the dongle's screen or type the password.
2. Open http://192.168.4.1 (`http`, not `https`), or scan the code the screen shows next.
   Bookmark it or add it to the Home Screen.

The default password is `87654321`. A phone that has joined once can rejoin by itself.

**Set your own password** on the page's **Wi-Fi** tab, then join again with it. The default is public,
and anyone in range who knows the password can type on the computer. Yours is stored only on the
dongle.

- The password shows for 2 minutes after plugging in. Short-press the button to show it again.
- Double-press the button to turn Wi-Fi off or on until the next replug.
- One page controls at a time; the newest one takes over.
- The network has no internet. If the phone asks, choose to stay connected.
- Hold the button 5 s to go back to the default password (also forgets Bluetooth phones).
- Saved text is kept per address, so snippets saved in Bluefy don't appear here.
- After changing `docs/index.html`, reflash: the dongle carries its own copy.

## Control over Bluetooth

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
| Waiting | dim blue | Wi-Fi off, Bluetooth waiting |
| Pairing open | cyan | Wi-Fi off, new Bluetooth phones may pair |
| Pairing code 123456 | yellow | type this on the phone |
| Wi-Fi + password | magenta | join the network |
| Wi-Fi ready | dim magenta | password hidden; press the button to show it |
| Joined | magenta | open the page |
| Connected | green | ready |

The screen dims after 30 seconds, goes dark after a minute (or 2 minutes while the password or
pairing is open), and lights up when something changes. When it is dark, a short press only wakes it. The LED stays on.

It is normal for the dongle to run warm. The page shows the chip temperature, which is hotter than
the outside of the case.

Top right shows `OS`, `BIOS` (boot protocol: keyboard only, mouse ignored) or `no USB`.

## Tested

2026-12-30, on a real T-Dongle S3: flashing, the screen, USB keyboard and mouse on a Mac, and
control from an iPhone in Bluefy and over the dongle's own Wi-Fi (on at boot, default password),
the 80 MHz clock, screen dimming and sleep, and the temperature reading.

If the screen on another board is blank, mirrored or the wrong colours, adjust the TFT flags in
`platformio.ini`.

## Not verified yet

- Setting your own Wi-Fi password from the page.
- Behaviour in real BIOSes, and how quickly the phone reconnects after the target reboots.

## Ideas

USB serial console to the target, the microSD card as a USB drive, Home Assistant hooks.
