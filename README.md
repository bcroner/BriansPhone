# BriansPhone

A smartphone built around the four-die [BriansBonerCores](https://github.com/bcroner/BriansBonerCores)
package: 256 GB of memory, 16 TB of storage, and full Linux with a touch
interface and a real terminal.

![Screens](docs/screens.png)

This repository holds the phone itself: the hardware design with its budgets
checked by a program, the body in 3D, and the phone's own software, which runs
today on a computer and boots on emulated RISC-V hardware. The phone cannot be
built yet, mostly because its chips do not exist yet.
[docs/STATUS.md](docs/STATUS.md) lists what works and what is missing.

## The phone

| | |
|---|---|
| Dies | BriansRISCV-256, BriansArch, BriansAGIOptimizer, BriansSupercompute |
| Memory | 256 GB LPDDR5X, 64 GB on each die |
| Storage | 16 TB, one 4 TB drive per die |
| Display | 7.2 inch, 1440 x 3120, 120 Hz |
| Battery | 5,800 mAh, about a day |
| Body | 82 x 172 x 11 mm, 290 g, aluminium |
| Radio | 5G modem module (RG520N footprint), Wi-Fi, Bluetooth, NFC |
| Software | Linux, the BriansPhone shell, BusyBox |

Numbers come from [docs/BUDGETS.md](docs/BUDGETS.md). Why it is laid out this way
is in [docs/HARDWARE.md](docs/HARDWARE.md).

## Try the software

On a Mac:

```bash
brew install cmake sdl2
cmake -S . -B build && cmake --build build -j
./build/briansphone
```

On Debian or Ubuntu, install `cmake g++ libsdl2-dev` first, then the same two lines.

The mouse is a finger. Swipe up from the bottom for Home, further up for recent
apps, down from the top for notifications, in from the left edge for Back. F4 is
the power button.

The phone network is simulated, so calls and texts go nowhere. In Settings you can
make the pretend network call or text you. Details: [docs/SOFTWARE.md](docs/SOFTWARE.md).

## Boot it on RISC-V

```bash
linux/build.sh          # Linux 6.6, BusyBox and the shell for riscv64
linux/boot.py           # in a QEMU window
linux/boot.py --test    # no window: boots, taps, types, checks
```

## Check the design

```bash
python3 tools/budget.py           # heat, battery, layout, weight
pip install cadquery
python3 cad/phone.py              # rebuilds the 3D model and checks that nothing touches
ctest --test-dir build            # the software's tests
```

## Folders

| | |
|---|---|
| `design/phone.json` | every size and power figure, with where it comes from |
| `tools/budget.py` | checks them |
| `cad/` | the 3D model; `cad/out/` has STEP and STL files |
| `shell/core/` | modem, texts, power control, storage, PIN, terminal |
| `shell/ui/` | drawing and the interface |
| `shell/platform/` | desktop window, phone display, serial port |
| `linux/` | kernel options, first program, image builder, boot test |

## License

GNU AGPL v3.0 or later. The bundled fonts and the two `stb` files keep their own
licenses, listed in [shell/fonts/LICENSES.md](shell/fonts/LICENSES.md).
