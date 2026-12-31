# Hardware

![Layout](layout.png)

The package specification in BriansBonerCores calls the phone the stretch target
and names four limits: heat, memory packages, storage and battery. This is how the
phone deals with each. The numbers are worked out in [BUDGETS.md](BUDGETS.md).

## Layout

Each die is about as large as a chip can be printed in one exposure (858 mm²).
Four of them take up half the phone, so everything else is arranged around them:

- **Front of the board:** four die packages, 34 x 41 mm each, two by two. Each
  carries its own 64 GB as four 16 GB LPDDR5X packages on top (0.65 mm thick, a
  part that is made today).
- **Back of the board:** the four drives, the modem, power, Wi-Fi and the I/O hub.
- **Below the board:** the battery, the full depth of the body.
- **Vapor chamber:** in the midframe, against the memory and the dies, to carry
  heat to the whole front and frame.

The phone is 82 mm wide because two die packages side by side need 72 mm of board.

## Heat

The body can give off about 5 W for as long as you like in a 25 °C room with a
43 °C surface. The four dies flat out would draw hundreds of watts. So the
phone is a burst machine: almost everything is off almost all the time, and a cool
phone can spend stored-up room for a few minutes.

The power controller (`shell/core/power.hpp`) enforces it:

- It sets one power budget from the skin temperature and hands it out in order: CPU
  die, graphics, assistant, solver.
- It works out the air temperature from how fast the phone warms up.
- When it is too hot it puts the solver, then the assistant, to sleep, then dims
  the screen. Calls always keep working.
- Below 15 % battery the solver stops; below 5 % the assistant does too.

In the tests, all four dies ask for everything for two hours, in 5, 25 and 35 °C
air, and again with a body that sheds 30 % less heat than designed. The surface
never passes 43.1 °C. This is a model with one temperature for the whole phone; a
real one has a hot spot over the busy die, so it needs sensors at each die.

Two problems turned up in those tests and are fixed:

- A die with no power share still used its idle power. Now it goes to sleep.
- Saving a sleeping die's memory takes 5 W for 13 seconds, and this could happen
  while the phone was already at its limit. Now it waits until there is room.

## Memory that sleeps

Keeping all 256 GB alive would make standby three times as costly. So only the CPU die keeps its memory. The other three sleep at once when
idle, and after an hour save their memory to their own drives and switch off. That
hour is where saving starts to cost less than keeping it alive. Waking a saved die
takes about 11 seconds.

## What the phone asks of the chips

These follow from the design and are not in the chip repositories yet:

1. **L3 that switches off slice by slice.** All 2 GiB of one die's L3 switched on
   and warm would leak about 1.8 W, a third of the phone's whole allowance. The
   phone tier has to run on a few of the 128 slices.
2. **PCIe lanes for the I/O hub.** The CPU die's 52 lanes are all used: three x16
   links to the other dies and x4 to its drive. In the phone, run the
   link to BriansSupercompute at x8 and give four of the freed lanes to the hub.
3. **An I/O hub chip.** The dies have PCIe and a UART. A phone needs a display
   link (MIPI DSI), cameras (CSI), touch (I2C), sound (I2S), USB for the modem and
   buttons. A small PCIe device provides them; a low-power FPGA with PCIe can stand
   in for the first boards.
4. **The newer CPU core.** The CPU die in BriansBonerCores still has the integer-only
   core. BriansRISCV itself already has floating point and compressed instructions
   and boots Linux with ordinary programs, which is what this shell needs. The die
   has to pick up that version.

## Parts

| Part | State |
|---|---|
| 16 GB LPDDR5X, 0.65 mm | [made today](https://news.samsung.com/global/samsung-electronics-begins-mass-production-of-industrys-thinnest-lpddr5x-dram-packages-for-on-device-ai) |
| 5G modem, 41 x 44 x 2.75 mm | [made today](https://www.quectel.com/product/5g-rg520n-series/): Quectel RG520N. A bare modem chipset would be much smaller. |
| 4 TB drive, 16 x 20 mm | does not exist. KIOXIA's current small drives [stop at 2 TB](https://americas.kioxia.com/en-ca/business/ssd/client-ssd/bg6.html) and are 22 x 30 mm. Until it does, a prototype has less storage. |
| Battery, 72 x 57 x 7.05 mm, 22.6 Wh | custom size; the assumed 780 Wh/l is an estimate for a silicon-carbon cell |
| 7.2 inch display | custom size |
| Dies | not made yet |

A battery over 20 Wh falls under stricter air-shipping rules. To stay under them the
cell would have to shrink by about 12 %, and the phone would no longer last a day.

## The body

`cad/phone.py` builds 28 solids from `design/phone.json`: frame with midframe,
glass, back cover, buttons and every part as a block of its real size. It fails if
any two share space. The frame and back cover are also exported alone as STEP and
STL. Screw bosses, seals, antenna gaps and cable routes are not drawn yet; an
aluminium frame needs antenna gaps before a radio will work in it.
