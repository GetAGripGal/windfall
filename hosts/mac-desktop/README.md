# macOS's whole desktop, drawn by a card in a dock

A trial for an Apple silicon Mac: the window server, which draws the desktop and puts all apps' windows together, uses the card in place
of the Mac's own GPU until its next start. Works on an M4 Mac mini (macOS 27.2.1) with an RTX 3060, an RTX A2000 12GB and an RTX PRO 6000 Blackwell Max-Q, for minutes at a time. **No AMD
card has run it yet.** Results and what is left: [issue 319](https://github.com/geerlingguy/windfall/issues/319).

**Needs:** System Integrity Protection off, a card that is started ([hosts/mac](../mac/README.md)) and shows a picture on its own port,
and a second computer, because `on` and `off` log you out. Save your work first. While it's on, library validation is off for the whole Mac.

The "Mac desktop probe" workflow has these scripts as an artifact, and "Mac extension" the package. `PACKAGE` is the package's folder.

```sh
./desktop.sh try PACKAGE      # first: a small desktop off screen, compared with the Mac's own GPU. Changes nothing
```

Close Screen Sharing, and then over SSH from the other computer:

```sh
sudo --preserve-env=SSH_CONNECTION ./desktop.sh on PACKAGE
```

Log in, and in the Mac's Terminal:

```sh
PACKAGE/windfall-mac desktop --only yes   # the desktop on the card's monitor, the Mac's own displays off. Ctrl-C ends it
```

The way back, before `windfall-mac stop` or a restart of the Mac:

```sh
sudo --preserve-env=SSH_CONNECTION ./desktop.sh off
```

If the window server ends for any reason, the next one draws on the Mac's own GPU. Run `off` then, too.

Don't put the Mac to sleep meanwhile: `windfall-mac` stops the card for that, and the window server loses it.

## What to expect

On the RTX 3060's HDMI port at 1280x720 and 60 Hz:

| | New pictures a second |
|---|---:|
| Video on the card's monitor, the Mac's 4K monitor on | 28.5 |
| Video on the card's monitor, the Mac's monitor off (`--only`) | 33 to 50 |
| Video on the Mac's own 4K monitor | About 10 |

On the RTX PRO 6000's DisplayPort at 1920x1080 and 60 Hz, with the Mac's monitor off, a video in Safari got about 33 new pictures a second, and
17 while Screen Sharing was connected.

On an RTX A2000 12GB's Mini DisplayPort at 1280x720 and 60 Hz (2026-12-29, 27708d1), with the Mac's monitor off and Screen Sharing connected, a video
in Safari got a steady 30 to 32 new pictures a second, probably its own rate, and a 60 fps video on YouTube 54 to 60. In one minute, 5 of about 6600 pictures came
more than 50 ms after the one before, the longest 74 ms. No draw was refused. The card used 29 W, at 42 °C.

- The card's monitor shows its pictures from the card's memory. A monitor on the Mac's own port gets each one through the dock and the CPU:
  16 ms for a 4K picture. It must have another size than the card's monitor. HDR highlights are cut off there.
- The password field on the first login screen is solid white. It works: type, or press Escape and choose your user again. Known cause,
  not fixed yet ([issue 319](https://github.com/geerlingguy/windfall/issues/319)).
- On the RTX PRO 6000, the clock was a black rectangle after the login until the desktop had loaded. The cause isn't known.
- If all displays stop for 50 to 67 ms about every 5 seconds, also after `desktop` has ended, macOS probably remembers too many old displays.
  Older versions of `desktop` could add a new one at each start. An M4 mini with macOS 27.2.1 remembered 120. With all but 2 removed, the
  stalls every 5 seconds were gone. `./windfall-mac old-displays` lists what macOS remembers, and with `--forget`
  it removes the disconnected ones that `desktop` made. That needs your password.
- Screen Sharing can hang at "Connecting" if it was open during `on` or `off`. `sudo killall screensharingd` on the Mac frees it.

## Finding a fault

- `./desktop.sh status` and `./desktop.sh log`. The renderer's log is `/var/log/windfall-desktop-trial.log`.
- `on PACKAGE --record` keeps what the window server draws in `/usr/local/windfall-desktop-record`, to replay with
  `radeonsi/test/rec_replay.c`. **It shows everything on the screen**, so delete it afterwards.
- `probe.sh` only logs which GPU and pixel formats the window server asks for.
