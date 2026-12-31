#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Checks design/phone.json and writes docs/BUDGETS.md.

  python3 tools/budget.py            recompute, write the report, exit 1 if a rule fails
  python3 tools/budget.py --check    also fail if docs/BUDGETS.md is out of date
"""
import json, math, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
D = json.loads((ROOT / "design/phone.json").read_text())
out, fails = [], []
w = out.append


def rule(name, ok, detail):
    w(f"| {name} | {'pass' if ok else '**FAIL**'} | {detail} |")
    if not ok:
        fails.append(f"{name}: {detail}")


def real(d):
    return {k: v for k, v in d.items() if not k.startswith("_")}


body, parts, stack = D["body"], real(D["parts"]), real(D["stack_mm"])
W, H, T = body["width_mm"], body["height_mm"], body["thickness_mm"]
bat, dies, mem, drv = D["battery"], real(D["dies"]), D["memory"], D["drive"]
th, modem, oth, l3 = D["thermal"], D["modem"], D["other"], D["l3"]

# ---- battery
bp = parts["battery"]
cell_t = bp["t"] - bat["swelling_allowance_mm"]
wh = bp["w"] * bp["h"] * cell_t / 1e6 * bat["wh_per_l"]
mah = wh / bat["nominal_v"] * 1000
usable = wh * bat["usable_fraction"]

# ---- mass
frame_cm3 = (2 * (W + H) * body["wall_mm"] * T) / 1000 * body["frame_solid_fraction"]
mid_cm3 = (W - 6) * (H - 6) * D["stack_mm"]["midframe_and_vapor_chamber"] / 1000   # cad/phone.py gives 61 g for both
mass = {"frame and midframe": (frame_cm3 + mid_cm3) * body["density_frame_g_cm3"],
        "battery": wh * bat["g_per_wh"], **{k.replace("_", " "): v for k, v in D["mass_other_g"].items()}}
total_g = sum(mass.values())

# ---- heat
area_m2 = (2 * W * H + 2 * (W + H) * T) / 1e6
G = th["h_w_m2k"] * area_m2 * th["spread_efficiency"]           # W/K
sustained = G * (th["skin_limit_c"] - th["ambient_c"])
C = total_g * th["specific_heat_j_gk"]                          # J/K
batt_max_w = wh * bat["max_c_rate"]


def burst_s(p, start_c=30.0):
    """Time a constant power can run before the skin reaches the limit."""
    tau, tinf = C / G, th["ambient_c"] + p / G
    if tinf <= th["skin_limit_c"]:
        return math.inf
    return tau * math.log((tinf - start_c) / (tinf - th["skin_limit_c"]))


# ---- power states (mW at the battery side of the regulators)
sr_die = mem["packages_per_die"] * mem["self_refresh_mw_per_package"]
modem_sleep = modem["sleep_ma"] * modem["supply_v"]
modem_idle = modem["idle_ma"] * modem["supply_v"]
eff = oth["pmic_efficiency"]
base_sleep = modem_sleep + oth["io_hub_sleep_mw"] + oth["wifi_sleep_mw"]
standby_naive = (4 * sr_die + base_sleep + 4 * drv["sleep_mw"]) / eff
standby = (sr_die + base_sleep + drv["sleep_mw"]) / eff          # only the CPU die keeps its memory
disp = D["display"]["power_mw"]
others_asleep = 3 * sr_die
use = {
    "screen_light": disp["indoor"] + 700 + 350 + oth["io_hub_run_mw"] + oth["wifi_run_mw"] / 2 + modem_idle + 2 * sr_die,
    "video": disp["indoor"] + 350 + 500 + oth["io_hub_run_mw"] + oth["wifi_run_mw"] + oth["audio_mw"] + 2 * sr_die,
    "call": dies["cpu"]["idle_mw"] + oth["io_hub_run_mw"] + modem["call_mw"] + oth["audio_mw"] + others_asleep,
    "assistant": disp["indoor"] + 500 + 300 + 3000 + oth["io_hub_run_mw"] + oth["audio_mw"] + sr_die,
    "camera_or_game": disp["indoor"] + 1500 + 2600 + oth["io_hub_run_mw"] + oth["audio_mw"] + 2 * sr_die,
}
use = {k: v / eff for k, v in use.items()}
day = real(D["day"])
idle_h = 24 - sum(day.values())
day_wh = sum(use[k] * h for k, h in day.items()) / 1000 + standby * idle_h / 1000
days = usable / day_wh

# ---- saving a sleeping die's memory to its drive
save_s = 64 / drv["write_gb_s"]
load_s = 64 / drv["read_gb_s"]
save_j = (save_s + load_s) * (drv["active_mw"] + 600) / 1000
breakeven_min = save_j / ((sr_die - 0) / 1000) / 60

# ---- L3
l3_all = l3["gib"] * l3["leak_mw_per_gib_hot"]
l3_8 = l3_all * 8 / l3["slices"]


# ---- layout
def overlap(a, b):
    return (min(a["x"] + a["w"], b["x"] + b["w"]) - max(a["x"], b["x"]) > 1e-9 and
            min(a["y"] + a["h"], b["y"] + b["h"]) - max(a["y"], b["y"]) > 1e-9)


def clash(a, b):
    la, lb = a["layer"], b["layer"]
    if "board" in (la, lb):                      # chips sit on the board; only whole-depth parts can hit it
        return {"full", "port"} & {la, lb} and overlap(a, b)
    if {la, lb} == {"front", "back"}:
        return False
    return overlap(a, b)


names = list(parts)
clashes = [f"{a}/{b}" for i, a in enumerate(names) for b in names[i + 1:] if clash(parts[a], parts[b])]
wall = body["wall_mm"]
outside = [n for n, p in parts.items() if p["layer"] != "port" and
           (p["x"] < wall or p["y"] < wall or p["x"] + p["w"] > W - wall or p["y"] + p["h"] > H - wall)]
bd = parts["board"]
offboard = [n for n, p in parts.items() if p["layer"] in ("front", "back") and
            (p["x"] < bd["x"] or p["y"] < bd["y"] or p["x"] + p["w"] > bd["x"] + bd["w"] or p["y"] + p["h"] > bd["y"] + bd["h"])]
depth = sum(stack.values())
front_back = stack["cover_glass_and_panel"] + stack["midframe_and_vapor_chamber"] + stack["back_cover"]
bat_depth = front_back + bp["t"]
diag = D["display"]["diagonal_in"] * 25.4
px = math.hypot(D["display"]["px_w"], D["display"]["px_h"])
dw, dh = diag * D["display"]["px_w"] / px, diag * D["display"]["px_h"] / px
silicon = sum(d["area_mm2"] for d in dies.values())
pkg = parts["die_cpu"]
mem_fits = 2 * mem["package_w_mm"] <= pkg["w"] and 2 * mem["package_h_mm"] <= pkg["h"]

w("# Budgets\n")
w("Generated by `tools/budget.py` from `design/phone.json`. Do not edit by hand.")
w("Figures marked *estimate* in the design file need a measurement before anyone relies on them.\n")
w("## Rules\n\n| Rule | Result | Numbers |\n|---|---|---|")
rule("Memory and storage", sum(d["memory_gb"] for d in dies.values()) == 256 and sum(d["drive_tb"] for d in dies.values()) == 16
     and mem["packages_per_die"] * mem["gb_per_package"] == 64, "256 GB, 16 TB, 64 GB and 4 TB per die")
rule("Parts do not overlap", not clashes, ", ".join(clashes) or f"{len(parts)} parts")
rule("Parts are inside the frame", not outside, ", ".join(outside) or f"{wall:.0f} mm wall all round")
rule("Chips are on the board", not offboard, ", ".join(offboard) or "all")
rule("Depth at the board", depth <= T, f"{depth:.2f} of {T:.2f} mm")
rule("Depth at the battery", bat_depth <= T, f"{bat_depth:.2f} of {T:.2f} mm, {bat['swelling_allowance_mm']} mm of it for swelling")
rule("Display fits the front", dw <= W - 2 and dh <= H - 2, f"{dw:.1f} x {dh:.1f} mm in {W:.0f} x {H:.0f} mm")
rule("Memory fits on a die package", mem_fits, f"2 x 2 packages of {mem['package_w_mm']} x {mem['package_h_mm']} mm on {pkg['w']:.0f} x {pkg['h']:.0f} mm")
rule("Lasts a day", days >= 1, f"{days:.2f} days: {day_wh:.1f} Wh a day from {usable:.1f} Wh usable")
rule("Every everyday use can run without a time limit", max(v for k, v in use.items() if k in ("screen_light", "video", "call")) / 1000 <= sustained,
     f"video {use['video']/1000:.1f} W, light use {use['screen_light']/1000:.1f} W, limit {sustained:.1f} W")
rule("Die areas within one exposure", all(d["area_mm2"] <= D["die_reticle_mm2"] * 1.005 for d in dies.values()),
     f"{silicon} mm² of silicon in all, limit {D['die_reticle_mm2']} mm² each")

w("\n## Battery\n")
w(f"{wh:.1f} Wh, about {mah:.0f} mAh at {bat['nominal_v']} V, in {bp['w']:.0f} x {bp['h']:.0f} x {cell_t:.2f} mm. "
  f"Cells above 20 Wh have extra air-shipping rules; this one is {'above' if wh > 20 else 'below'} that line.\n")
w("| Use | Power | Hours a day | Alone, on one charge |\n|---|---|---|---|")
for k, v in use.items():
    w(f"| {k.replace('_', ' ')} | {v/1000:.2f} W | {day[k]} | {usable*1000/v:.1f} h |")
w(f"| standby | {standby/1000:.3f} W | {idle_h:.2f} | {usable*1000/standby/24:.0f} days |")
w("\n## Sleeping memory\n")
w(f"Keeping all 256 GB alive in self-refresh makes standby {standby_naive:.0f} mW. Keeping only the CPU die's 64 GB makes it {standby:.0f} mW.")
w(f"Saving a die's 64 GB to its own drive and reading it back takes {save_s:.0f} s + {load_s:.0f} s and about {save_j:.0f} J, "
  f"which self-refresh would use in {breakeven_min:.0f} minutes. So the power controller puts an unused die to sleep at once and "
  f"saves its memory to the drive after {breakeven_min:.0f} minutes.")
w("\n## Heat\n")
w(f"- The body loses {G:.3f} W per °C above the air. At {th['ambient_c']} °C with a {th['skin_limit_c']} °C skin limit it can run **{sustained:.1f} W for as long as you like**.")
w(f"- It stores {C:.0f} J per °C. Starting at 30 °C, the skin reaches the limit after:\n")
w("| Total power | Time |\n|---|---|")
for p in (8, 12, 20, 30):
    w(f"| {p} W | {burst_s(p)/60:.1f} min |")
w(f"\n- These times treat the phone as one lump at one temperature. A real phone has a hot spot over the die, so expect less.")
w(f"- The battery can supply {batt_max_w:.0f} W at {bat['max_c_rate']:.0f}C.")
w(f"- One die's {l3['gib']:.0f} GiB of L3 would leak about {l3_all/1000:.1f} W if it were all switched on and warm. "
  f"8 of 128 slices (128 MiB) leak about {l3_8:.0f} mW. The phone only works if L3 slices can be switched off one by one.")
w("\n## Weight\n\n| Part | g |\n|---|---|")
for k, v in mass.items():
    w(f"| {k} | {v:.0f} |")
w(f"| **total** | **{total_g:.0f}** |\n")

if __name__ == "__main__":
    text = "\n".join(out)
    f = ROOT / "docs/BUDGETS.md"
    stale = not f.exists() or f.read_text() != text
    if "--check" in sys.argv:
        if stale:
            fails.append("docs/BUDGETS.md is out of date: run python3 tools/budget.py")
    else:
        f.write_text(text)
    print("\n".join("FAIL " + x for x in fails) or f"all rules pass: {total_g:.0f} g, {mah:.0f} mAh, {days:.2f} days, {sustained:.1f} W sustained")
    sys.exit(bool(fails))
