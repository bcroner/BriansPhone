#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Builds the phone in 3D from design/phone.json, checks it, and writes cad/out/.

  pip install cadquery
  python3 cad/phone.py

Front of the phone is +Z, bottom edge is y = 0. All sizes in mm.
The checks use the solids themselves: no two may share space.
"""
import json, math, sys
from pathlib import Path
import cadquery as cq

ROOT = Path(__file__).resolve().parent.parent
D = json.loads((ROOT / "design/phone.json").read_text())
OUT = ROOT / "cad/out"
OUT.mkdir(parents=True, exist_ok=True)
B, S, P = D["body"], D["stack_mm"], {k: v for k, v in D["parts"].items() if not k.startswith("_")}
W, H, T, R, WALL = B["width_mm"], B["height_mm"], B["thickness_mm"], B["corner_radius_mm"], B["wall_mm"]


def slab(x, y, w, h, z0, z1, r=0.0):
    s = cq.Workplane("XY").box(w, h, z1 - z0, centered=False)
    if r:
        s = s.edges("|Z").fillet(r)
    return s.translate((x, y, z0))


# Heights, from the back (z = 0) to the front (z = T)
back_in = S["back_cover"]
glass_z = T - S["cover_glass_and_panel"]
mid_z = glass_z - S["midframe_and_vapor_chamber"]
board_top = mid_z - S["gap_front"] - S["memory_on_package"] - S["die_package"]
board_bot = board_top - S["board"]
solids = {}

# ---- frame: a ring with the midframe across it
LIP = 0.8                                        # the frame shows this much around the glass and the back
frame = slab(0, 0, W, H, 0, T, R)
frame = frame.faces("<Z or >Z").edges().chamfer(0.5)
frame = frame.cut(slab(WALL, WALL, W - 2 * WALL, H - 2 * WALL, -1, T + 1, R - WALL))
frame = frame.cut(slab(LIP, LIP, W - 2 * LIP, H - 2 * LIP, glass_z, T + 1, R - LIP))
frame = frame.cut(slab(LIP, LIP, W - 2 * LIP, H - 2 * LIP, -1, back_in, R - LIP))
mid = slab(WALL, WALL, W - 2 * WALL, H - 2 * WALL, mid_z, glass_z, R - WALL)
port, zc = P["usb_c"], T / 2 - 0.2
solids["usb_c"] = slab(port["x"], port["y"], port["w"], port["h"], zc - port["t"] / 2, zc + port["t"] / 2, 0)
frame = frame.cut(slab(port["x"] - 0.1, -1, port["w"] + 0.2, port["y"] + port["h"] + 1.1, zc - port["t"] / 2 - 0.1, zc + port["t"] / 2 + 0.1))
for x in (54, 58, 62, 66, 70):                   # bottom speaker
    frame = frame.cut(cq.Workplane("XZ").center(x, zc).circle(0.8).extrude(-WALL - 1).translate((0, -0.5, 0)))
for x in (14, 18):                               # microphone
    frame = frame.cut(cq.Workplane("XZ").center(x, zc).circle(0.5).extrude(-WALL - 1).translate((0, -0.5, 0)))
BUTTONS = {"power_button": (112, 12), "volume_button": (128, 22)}   # on the right edge: start, length
for n, (y, l) in BUTTONS.items():
    frame = frame.cut(slab(W - WALL - 0.1, y - 0.15, WALL + 0.2, l + 0.3, zc - 1.35, zc + 1.35))
    solids[n] = slab(W - WALL + 0.3, y, WALL + 0.1, l, zc - 1.2, zc + 1.2, 0)

# ---- glass front, back cover with camera holes
gap = 0.1
solids["display_glass"] = slab(LIP + gap, LIP + gap, W - 2 * (LIP + gap), H - 2 * (LIP + gap), glass_z, T, R - LIP - gap)
back = slab(LIP + gap, LIP + gap, W - 2 * (LIP + gap), H - 2 * (LIP + gap), 0, back_in, R - LIP - gap)
fc = P["camera_front"]
hole = lambda q, r, z0, z1: cq.Workplane("XY").center(q["x"] + q["w"] / 2, q["y"] + q["h"] / 2).circle(r).extrude(z1 - z0).translate((0, 0, z0))

# ---- parts
for n, q in P.items():
    if n == "usb_c":
        continue
    if q["layer"] == "board":
        z0 = board_bot
    elif q["layer"] == "front":
        z0 = board_top
    elif q["layer"] == "back":
        z0 = board_bot - q["t"]
    elif n == "camera_front":                    # looks forward: sits against the glass
        z0 = glass_z - q["t"]
    elif n.startswith("camera"):                 # look back: sit against the back cover
        z0 = back_in
    else:                                        # battery, speakers, haptic: under the midframe
        z0 = mid_z - q["t"]
    solids[n] = slab(q["x"], q["y"], q["w"], q["h"], z0, z0 + q["t"])
mid = mid.cut(slab(fc["x"] - 0.2, fc["y"] - 0.2, fc["w"] + 0.4, fc["h"] + 0.4, mid_z - 1, glass_z + 1))
for n in ("camera_main", "camera_wide"):
    back = back.cut(hole(P[n], 4.2, -1, back_in + 1))
solids["frame"] = frame.union(mid)
solids["back_cover"] = back

# ---- checks
fails = []
names = list(solids)
vals = {n: s.val() for n, s in solids.items()}
bbs = {n: v.BoundingBox() for n, v in vals.items()}


def near(a, b):
    return all(getattr(a, k + "min") < getattr(b, k + "max") - 1e-6 and getattr(b, k + "min") < getattr(a, k + "max") - 1e-6 for k in "xyz")


tested = 0
for i, a in enumerate(names):
    if not vals[a].isValid():
        fails.append(f"{a} is not a valid solid")
    if len(solids[a].solids().vals()) != 1:
        fails.append(f"{a} is in {len(solids[a].solids().vals())} pieces")
    for b in names[i + 1:]:
        if near(bbs[a], bbs[b]):
            tested += 1
            v = solids[a].intersect(solids[b]).val()
            vol = v.Volume() if v else 0
            if vol > 1e-3:
                fails.append(f"{a} and {b} share {vol:.2f} mm³")
for n, bb in bbs.items():
    if n not in BUTTONS and (bb.xmin < -1e-6 or bb.ymin < -1e-6 or bb.zmin < -1e-6 or bb.xmax > W + 1e-6 or bb.ymax > H + 1e-6 or bb.zmax > T + 1e-6):
        fails.append(f"{n} sticks out of the body")
swell = bbs["battery"].zmin - back_in
if swell < 0.15:
    fails.append(f"only {swell:.2f} mm behind the battery")

# ---- files
COLORS = {"frame": (0.45, 0.48, 0.50), "display_glass": (0.05, 0.07, 0.08), "back_cover": (0.09, 0.26, 0.23), "battery": (0.22, 0.24, 0.27),
          "board": (0.06, 0.32, 0.22), "modem": (0.65, 0.67, 0.7), "usb_c": (0.7, 0.7, 0.72)}
asm = cq.Assembly(name="BriansPhone")
for n, s in solids.items():
    c = COLORS.get(n) or ((0.31, 0.82, 0.71) if n.startswith("die_") else (0.95, 0.72, 0.29) if n.startswith("drive_") else (0.55, 0.6, 0.65))
    asm.add(s, name=n, color=cq.Color(*c))
asm.save(str(OUT / "briansphone.step"))
for n in ("frame", "back_cover"):
    cq.exporters.export(solids[n], str(OUT / f"{n}.step"))
    cq.exporters.export(solids[n], str(OUT / f"{n}.stl"), tolerance=0.02, angularTolerance=0.1)
vol = solids["frame"].val().Volume() / 1000
print("\n".join("FAIL " + f for f in fails) or
      f"{len(solids)} solids, {tested} close pairs checked, none touch. Frame {vol:.1f} cm³ = {vol * B['density_frame_g_cm3']:.0f} g in aluminium. "
      f"{swell:.2f} mm behind the battery.")

if __name__ == "__main__":
    if "--picture" in sys.argv:
        import matplotlib
        matplotlib.use("Agg")
        import matplotlib.pyplot as plt
        from matplotlib.patches import FancyBboxPatch, Rectangle
        fig, ax = plt.subplots(1, 3, figsize=(12.6, 8.6), gridspec_kw={"width_ratios": [1, 1, 1]})
        LABEL = {"die_cpu": "BriansRISCV-256\n64 GB on top", "die_arch": "BriansArch\n64 GB on top", "die_agi": "AGIOptimizer\n64 GB on top", "die_super": "Supercompute\n64 GB on top",
                 "drive_cpu": "4 TB", "drive_arch": "4 TB", "drive_agi": "4 TB", "drive_super": "4 TB", "io_hub": "I/O\nhub", "power": "power", "wifi_bt": "Wi-Fi",
                 "audio_sensors": "audio,\nsensors", "secure_nfc": "NFC,\nkey store", "camera_main": "cam", "camera_wide": "cam", "camera_front": "front", "speaker_top": "speaker",
                 "usb_c": "USB-C", "speaker_bottom": "speaker", "haptic": "buzzer", "battery": "battery", "modem": "5G modem\n(RG520N size)"}
        for a, layer, title in ((ax[0], "front", "Under the display"), (ax[1], "back", "Under the back cover, seen from the front")):
            a.add_patch(FancyBboxPatch((R, R), W - 2 * R, H - 2 * R, boxstyle=f"round,pad={R}", fc="#dfe4e6", ec="#5b666d"))
            for n, q in P.items():
                if q["layer"] in ("front", "back") and q["layer"] != layer:
                    continue
                c = {"board": "#2f7d5b"}.get(n) or COLORS.get(n) or ((0.31, 0.82, 0.71) if n.startswith("die_") else (0.95, 0.72, 0.29) if n.startswith("drive_") else (0.72, 0.76, 0.8))
                a.add_patch(Rectangle((q["x"], q["y"]), q["w"], q["h"], fc=c, ec="#1d2529", lw=0.8))
                if n in LABEL:
                    a.text(q["x"] + q["w"] / 2, q["y"] + q["h"] / 2, LABEL[n], ha="center", va="center", fontsize=8, color="white" if n in ("battery",) else "#10181b")
            a.set_xlim(-2, W + 2); a.set_ylim(-2, H + 2); a.set_aspect("equal"); a.axis("off"); a.set_title(title, fontsize=11)
        a, x = ax[2], 0
        cut = [("display glass", glass_z, T, "#1b2529"), ("midframe, vapor chamber", mid_z, glass_z, "#9aa5ab"), ("gap", mid_z - S["gap_front"], mid_z, "#ffffff"),
               ("64 GB LPDDR5X", board_top + S["die_package"], mid_z - S["gap_front"], "#7fd9c6"), ("die", board_top, board_top + S["die_package"], "#4fd1b5"),
               ("board", board_bot, board_top, "#2f7d5b"), ("5G modem", board_bot - 2.75, board_bot, "#b8bec4"), ("space", back_in, board_bot - 2.75, "#ffffff"), ("back cover", 0, back_in, "#17423b")]
        for n, z0, z1, c in cut:
            a.add_patch(Rectangle((0, z0), 10, z1 - z0, fc=c, ec="#1d2529", lw=0.6))
            a.text(10.6, (z0 + z1) / 2, f"{n}, {z1 - z0:.2f} mm", va="center", fontsize=8.5)
        a.set_xlim(-0.5, 24); a.set_ylim(-0.4, T + 0.4); a.axis("off"); a.set_title(f"Through a die and the modem: {T:.0f} mm", fontsize=11)
        fig.tight_layout(); fig.savefig(ROOT / "docs/layout.png", dpi=110); print("docs/layout.png")
    sys.exit(bool(fails))
