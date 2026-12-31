#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Boots the phone's Linux image in QEMU.

  linux/boot.py [work-dir]          a window you can use, the mouse is a finger
  linux/boot.py [work-dir] --test   no window: boots, taps through the phone, types
                                    into its terminal, saves pictures, checks the result
"""
import json, os, re, socket, subprocess, sys, tempfile, time
from pathlib import Path

args = [a for a in sys.argv[1:] if not a.startswith("--")]
TEST = "--test" in sys.argv
W = Path(args[0] if args else Path(__file__).resolve().parent.parent / "build/linux")
PW, PH = 720, 1560
cmd = ["qemu-system-riscv64", "-M", "virt", "-cpu", "rv64", "-smp", "2", "-m", "1G",
       "-kernel", str(W / "Image"), "-initrd", str(W / "initramfs.cpio.gz"),
       "-append", "console=ttyS0 loglevel=4", "-serial", "stdio", "-no-reboot",
       "-device", f"virtio-gpu-pci,xres={PW},yres={PH}", "-device", "virtio-tablet-pci", "-device", "virtio-keyboard-pci"]
if not TEST:
    sys.exit(subprocess.call(cmd))

tmp = Path(tempfile.mkdtemp())
log = open(tmp / "serial", "wb")
q = subprocess.Popen(cmd + ["-display", "none", "-qmp", f"unix:{tmp}/qmp,server=on,wait=off"], stdout=log, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL)


def serial():
    return (tmp / "serial").read_text(errors="replace")


def die(why):
    print(serial()[-4000:])
    q.kill()
    sys.exit("FAIL: " + why)


def wait(pattern, secs):
    end = time.time() + secs
    while time.time() < end:
        if re.search(pattern, serial()):
            return
        if q.poll() is not None:
            die("QEMU stopped")
        time.sleep(0.3)
    die(f"no \"{pattern}\" after {secs} s")


start = time.time()
wait(r"BriansPhone shell: \d+x\d+", 240)
print(f"booted to the phone shell in {time.time() - start:.0f} s of emulation")
s = socket.socket(socket.AF_UNIX)
s.connect(str(tmp / "qmp"))
f = s.makefile("rw")
f.readline()


def qmp(c, **a):
    f.write(json.dumps({"execute": c, "arguments": a}) + "\n"); f.flush()
    while True:
        r = json.loads(f.readline())
        if "error" in r:
            die(str(r))
        if "return" in r:
            return r["return"]


def ev(*e):
    qmp("input-send-event", events=list(e))


def tap(x, y):                       # in the shell's points, 360 x 780
    ev({"type": "abs", "data": {"axis": "x", "value": int(x / 360 * 32767)}}, {"type": "abs", "data": {"axis": "y", "value": int(y / 780 * 32767)}})
    time.sleep(0.4)
    for down in (True, False):
        ev({"type": "btn", "data": {"button": "left", "down": down}})
        time.sleep(0.5)


def typ(text):
    names = {" ": "spc", "\n": "ret", "/": "slash", "-": "minus", ".": "dot", ">": ("shift", "dot"), ";": "semicolon"}
    for ch in text:
        k = names.get(ch, ch)
        ks = k if isinstance(k, tuple) else (k,)
        qmp("send-key", keys=[{"type": "qcode", "data": x} for x in ks])
        time.sleep(0.15)


def shot(name):
    time.sleep(2)
    p = W / f"{name}.ppm"
    qmp("screendump", filename=str(p))
    time.sleep(0.5)
    d = p.read_bytes()
    m = re.match(rb"P6\s+(\d+)\s+(\d+)\s+255\s", d)
    if (int(m[1]), int(m[2])) != (PW, PH):
        die(f"the picture is {m[1]} x {m[2]}")
    px = d[m.end():]
    if len(set(px[i:i + 3] for i in range(0, len(px), 3 * 997))) < 5:
        die(f"{name}: the screen is blank")
    return px


qmp("qmp_capabilities")
time.sleep(5)
home = shot("boot-home")
tap(286, 700)                        # Terminal, in the dock
time.sleep(3)
typ("uname -m > /dev/ttys0\n".replace("ttys0", "console"))
wait(r"\nriscv64", 30)               # what was typed ran in a shell on the phone
typ("cat /proc/cpuinfo\n")
term = shot("boot-terminal")
if term == home:
    die("the tap did nothing")
q.terminate()
q.wait()
if re.search(r"Kernel panic|Oops|phone shell stopped", serial()):
    die("something crashed")
print(f"pass: booted, tapped, typed. Pictures: {W}/boot-home.ppm, {W}/boot-terminal.ppm")
