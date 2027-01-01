# Logitech G920 on a jailbroken PS5, as a G29

Plug a Logitech G920 (the Xbox wheel) straight into a jailbroken PS5 and Gran Turismo 7 sees a Logitech G29, with the
game's own force feedback. No adapter.

**This is a beta.** It has been driven on one PS5, on firmware 14.42, with one G920 and one copy of Gran Turismo 7
(PPSA01317, believed to be version 1.71).

![The settings page, here with a made-up drive](docs/settings-page.jpg)

## Before you use it

- **The wheel can pull hard and suddenly.** Hold it firmly, keep your thumbs outside the spokes, and keep children away.
- **If the PS5 freezes while the wheel is pulling, let go and unplug the wheel's power supply.** Forces have no time limit
  of their own. They stop when the game or this program closes, but nothing can stop them if the whole console hangs.
- **Stay offline.** This changes Gran Turismo 7 in memory while it runs. Going online with it could get your account or
  console banned.
- **The settings page has no password.** Anyone on your home network can open it. Never forward its port on your router.
- It comes with no warranty. You use it at your own risk.

## What works

| | |
| --- | --- |
| Steering, pedals, force feedback in races | Driven on a PS5 |
| Switching the wheel out of Xbox mode | Driven on a PS5 |
| Settings page, used while driving | Driven on a PS5 |
| Paddle shifters, D-pad, A, B, X and Y in the game | Used on a PS5 |
| Clutch and the other buttons in the game | Passes tests on a computer, not yet confirmed in the game |
| Damping, friction, spring, steering range, pedal settings | Passes tests on a computer, not yet confirmed on a PS5 |
| Logitech H-pattern shifter | Passes tests on a computer, not yet tried |
| Unplugging the wheel mid-drive, rest mode, long sessions | Not yet tried |

Not supported: other firmware, other games, other wheels. If the game's files are not the ones this was made for, it says so
and changes nothing.

## Use

You need a PS5 that already runs payloads, the G920 with its **power supply**, and Gran Turismo 7 (PPSA01317).

1. Plug in the wheel and open Gran Turismo 7 to its main menu.
2. Send `wheelg29.elf` to your PS5's payload loader (usually port 9021).
3. Keep your hands off the wheel. If it is in Xbox mode it is switched first, turns by itself, and takes about 15 seconds.
4. Wait for the message **"connected as a G29"**. It also shows the address of the settings page.

Send it again each time you start the game. It ends by itself when the game closes or the wheel is unplugged.

The force starts gently and reaches your chosen strength after about six seconds of driving.

## Settings

Open `http://<your PS5's address>:8920` on a phone or laptop on the same network, while the game is running.

- **Force:** strength, maximum force, smoothing, small force detail, and a lift that carries weak forces over the friction in
  the gears.
- **Extra feel:** damping, friction and a centering spring from the wheel itself.
- **Controls:** steering range, and where each pedal starts, ends and how it curves.
- **Profiles:** save your own. *Pure G29* passes the game's force on unchanged. *Boosted*, at 150 %, is the first one used.
- **Stop forces:** turns them off at once.

From the wheel: hold **View** and press **up or down** to change the strength.

If the graph says the wheel is at the maximum often, lower the strength: everything above the maximum feels the same.

## If something goes wrong

| Message | What to do |
| --- | --- |
| Nothing appears at all | The firmware is not supported by the SDK this was built with |
| Gran Turismo 7 is not running | Open the game first |
| no G920 found | Check the wheel's power supply and USB |
| the G920 stayed in Xbox mode | Unplug the wheel, plug it in, send the file again |
| this game version looks different | Your game's files are not the supported ones. Nothing was changed |

Please attach `/data/wheelprobe/wheelg29.txt` to a bug report, with your firmware and game version. The log contains your
PS5's address on your home network; remove it if you like.

## How it works

Gran Turismo 7 talks to wheels through Logitech's library, `logiWheel.prx`, which calls eight functions of Sony's
`libScePad`. The payload points those eight calls at a small piece of code placed in unused space of the library
(`src/hookblob.c`). That code answers as a G29 whose controls come from the G920. Nothing on the disk is changed, and closing
the game undoes it.

- `src/hookcore.c` checks that the library is exactly the expected one, then places and removes that code.
- `src/g920usb.c` takes the wheel over from the console and speaks to it through `/dev/ugen`.
- `src/classic.c` understands the G29 commands the game sends; the G920 gets them as HID++ 0x8123 effects.
- `src/tuning.c` applies your settings. `src/web.c` and `web/index.html` are the settings page.

Found out along the way, on firmware 14.42:

- The G920 starts as `046d:c261` and becomes `046d:c262` after the switch command. A console driver then holds it and has to be
  detached.
- The G920's own centring spring has to be turned off first, or it fights the driver.
- The game's steering force is `11 08 xx 80`, about 60 a second: 0x80 is none, more turns the wheel left. `f8 12` is the rev lights.
- With a time limit on each effect, the force died after a few seconds although the wheel accepted every command. Changing an
  effect most likely does not restart its clock, so effects now have no limit and are checked twice a second.

## Build

You need LLVM with lld, `xxd`, and [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk):

    export PS5_PAYLOAD_SDK=/path/to/ps5-payload-sdk
    make

SDK release v0.50 does not know firmware 14.42, and a payload built with it ends silently there. Build the SDK's `crt1.o` from
commit `ca939c8` or later and put it in the SDK's `target/lib`.

    make -j4 test     # tests that run on a computer (one needs an x86-64 or Apple silicon Mac)
    make test-usb     # the wheel code against a made-up wheel
    make demo         # the settings page with a made-up drive, at http://localhost:8920

`src/hookblob.inc` is built from `src/hookblob.c` by `sh src/hookblob.sh`.

## License and credits

GPL-3.0-or-later, see [LICENSE](LICENSE). This is not connected with Logitech, Sony or Polyphony Digital, and contains none of their
files.

Code and ideas from:

- [WheelSupport](https://github.com/Shadow1363/WheelSupport) (WheelPad), GPL-3.0: this began from it. The names of the controls
  and the logging helpers remain.
- [VIVR](https://github.com/thenayr/vivr), GPL-3.0: USB devices on the PS5.
- PoorDS4: the layout of on-screen messages.
- [AnyController](https://github.com/BallerIsLeet/AnyController), GPL-3.0: button codes.
- [ps5-payload-sdk](https://github.com/ps5-payload-dev/sdk), GPL-3.0.

What these worked out about the hardware and the library, without their code:

- Linux `xpad`, `hid-logitech-hidpp` and `hid-lg4ff`, and [new-lg4ff](https://github.com/berarma/new-lg4ff): the switch command and both
  force feedback languages.
- [driveclub-recomp](https://github.com/OverkillLabs3/driveclub-recomp/pull/77): how games use `logiWheel.prx`.
