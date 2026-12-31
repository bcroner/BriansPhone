# Software

The shell is one program, about 3,600 lines of C++20. It draws every pixel itself,
so the same code runs in a window on a Mac, on the phone's bare display, and in the
tests.

```
desktop window (SDL2) ─┐
phone display (DRM)   ─┼─ Shell ─┬─ Modem ── serial port, or the simulated network
tests                 ─┘         ├─ Governor (power for the four dies)
                                 ├─ Store (contacts, texts, calls, settings, PIN)
                                 └─ Terminal (a real shell)
```

## Apps

Phone, Messages, Contacts, Terminal, Files, Calculator, Clock, Dies, Settings.
**Dies** shows what each die is doing and has test loads for two of them, to watch
the power controller work. Its figures are simulated until the dies have drivers.

## Calls and texts

`shell/core/modem.cpp` speaks standard AT commands, so it should work with most USB
modems. It has only been tested against the simulated one here.

```bash
./build/briansphone --modem /dev/ttyUSB2
```

**With `--modem`, calls and texts are real and may cost money.** Without it the
shell cannot reach any network, and the status bar says "Simulated".

- Texts use the PDU format: GSM 7-bit where it fits, UCS-2 otherwise, long texts
  split and joined again.
- Numbers are cut down to digits, `+`, `*` and `#` before they go anywhere near a
  command.
- Call sound goes over USB as a sound card (`AT+QPCMV`, Quectel). Connecting that to
  the earpiece and microphone is not written yet.

**Emergency calls:** the lock screen can dial the numbers in 3GPP TS 22.101 without
the PIN. This has never been tested on a real network. Do not rely on it.

## Lock screen

The PIN is kept as PBKDF2-HMAC-SHA256 with a random salt. After four wrong tries
you wait 30 seconds, then double each time up to an hour. Restarting the phone or
changing the clock does not shorten the wait. With a PIN set, the lock screen shows
that a text came, not who from or what it says.

The PIN guards the screen, not the drive: someone who takes the phone apart can
read the data. The kernel has disk encryption built in (dm-crypt), but nothing sets
it up yet.

## Data

In `~/.local/share/briansphone`, or wherever `--data` says: plain text files,
readable only by their owner, each replaced whole so that a crash cannot leave half
a file.

## The Linux image

`linux/build.sh` builds Linux 6.6 from `tinyconfig` plus `linux/kernel.config`, and
fails if the kernel drops any option asked for. `linux/init` mounts the system
folders and keeps the shell running. The shell uses the kernel's display and input
interfaces directly; there is no X or Wayland.

To run programs with their own windows, a Wayland compositor would have to take the
display instead, with this shell inside it.

## Tests

| | |
|---|---|
| `core_test` | published examples for SHA-256, PBKDF2 and text messages; damaged messages; a modem that never answers; two hours of full load; crash-safe files; terminal rubbish |
| `shell_test` | uses the phone by its labels: calls, texts, terminal, files, locking; then thousands of random touches and keys at three screen sizes |
| `linux/boot.py --test` | boots the image, opens the terminal with a tap and runs a command |

`shell_test shell/fonts some-folder` also saves a picture of every screen.
