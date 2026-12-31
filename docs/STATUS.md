# What works and what is missing

## Works now

- The interface, in a window on a computer and on emulated RISC-V hardware, booted
  from its own Linux image.
- Calls and texts against a simulated network.
- The power controller, against a simulated body.
- A design that fits: every part has a place, the model has no clashes, and the
  estimated heat, battery and weight budgets close.

## Missing before a phone can be built

1. **The chips.** None of the four dies has been made. BriansSupercompute has RTL up
   to one unit, not the whole die, and the links between the dies have none yet.
2. **Changes to the chips** for the phone: L3 that switches off by slice, lanes for
   an I/O hub, and the newer BriansRISCV core in the CPU die. See [HARDWARE.md](HARDWARE.md).
3. **An I/O hub** and a circuit board. There is a floor plan but no schematic.
4. **A 4 TB drive small enough.** The largest small ones today are 2 TB.
5. **Drivers** for the AGI, graphics and 3SAT dies. The Dies screen is simulated.
6. **Measurements.** Power, leakage, battery density and heat flow are estimates,
   marked as such in `design/phone.json`.
7. **Approvals.** Selling or using a phone needs radio approval (FCC and the like),
   radiation-exposure tests, network certification, battery transport tests, and
   emergency-call testing.

## Missing in the software

- Call sound, mobile data, Wi-Fi and Bluetooth settings, cameras
- The assistant on the AGI die
- Drive encryption
- Japanese, Chinese, Korean, Arabic and emoji fonts: those texts are sent and kept
  correctly but show as boxes
- Android apps, and Linux programs with windows of their own
- Testing with a real modem
