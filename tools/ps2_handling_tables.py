"""Writes src/am_ps2handling_data.h: the Japanese PS2 release's driving tables,
and each car's driving numbers where they differ from the Xbox release's.

    python tools/ps2_handling_tables.py <SLPM_651.24> <default.xbe> src/am_ps2handling_data.h
"""
import struct
import sys

elf, xbe = open(sys.argv[1], "rb").read(), open(sys.argv[2], "rb").read()

base = struct.unpack_from("<I", xbe, 0x104)[0]
nsec, sec = struct.unpack_from("<II", xbe, 0x11C)
SECT = [struct.unpack_from("<IIIII", xbe, sec - base + 56 * i) for i in range(nsec)]


def ju(va):
    return struct.unpack_from("<I", elf, va - 0x100000 + 0x80)[0]


def xu(va):
    for _, v, vs, raw, rs in SECT:
        if v <= va < v + rs:
            return struct.unpack_from("<I", xbe, va - v + raw)[0]
    raise ValueError(hex(va))


def f(u):
    return struct.unpack("<f", struct.pack("<I", u))[0]


def num(u):
    """Shortest text that reads back as the same float."""
    v = f(u)
    for p in range(1, 10):
        s = "%d.0" % v if v == int(v) and abs(v) < 1e6 else "%.*g" % (p, v)
        if struct.pack("<f", float(s)) == struct.pack("<I", u):
            break
    return s + "f"


def floats(va, n):
    return [num(ju(va + 4 * i)) for i in range(n)]


out = ["/* Made by tools/ps2_handling_tables.py: the Japanese PS2 release's driving numbers. */"]


def table(name, dims, vals, note):
    out.append("\n/* %s */\nstatic const float %s%s = {" % (note, name, dims))
    for i in range(0, len(vals), 12):
        out.append("    " + ", ".join(vals[i:i + 12]) + ",")
    out.append("};")


order = (("FF", 0x3519B0, 0x351BB0), ("FR", 0x351AB0, 0x351CB0), ("4WD", 0x3518B0, 0x351DB0))
for name, k, what in (("k_steer_pad", 1, "Steering limit, degrees"), ("k_steer_wheel", 2, "The same with a GT Force wheel")):
    vals = [num(ju(o[k] + 4 * i)) for o in order for i in range(64)]
    table(name, "[3 * 32 * 2]", vals, what + ": front, rear, four-wheel drive; a line per 10 km/h, slope and start")
table("k_brake_pad", "[34]", floats(0x351700, 34), "Brake pads")
table("k_damper", "[34]", floats(0x351790, 34), "Dampers")
table("k_final_gear", "[34]", floats(0x351820, 34), "Final gears")
table("k_spring", "[4]", floats(0x4051F0, 4), "Springs")
table("k_centre_grav", "[4]", floats(0x4051E0, 4), "Centre of gravity by suspension")
table("k_tyre_grip", "[4]", floats(0x405170, 4), "Tyre grip")
table("k_side_force", "[4 * 2]", floats(0x405190, 8), "Side force by slip angle: tyre, front and rear")
for name, va, n, dims, note in (("k_stage_grip", 0x4051B0, 20, "[4 * 20]", "Tyre grip by course"),
                                ("k_drive_limit", 0x4051C0, 10, "[4 * 10]", "Drive limit: tyre, drive type, front and rear"),
                                ("k_drive_friction", 0x4051D0, 10, "[4 * 10]", "Drive friction, the same way")):
    table(name, dims, [v for t in range(4) for v in floats(ju(va + 4 * t), n)], note)
table("k_turbo", "[4]", floats(0x405210, 4), "Engine parts")
table("k_turbo_rpm", "[8]", floats(0x405220, 8), "")
table("k_muff_rpm", "[8]", floats(0x405260, 8), "")
table("k_muff_na", "[4]", floats(0x405290, 4), "")
table("k_engine", "[6]", floats(0x4052B0, 6), "")

# Road surfaces, per course. The courses this release does not have point at the common table.
COMMON, STAGES, HEAD = 0x3528D0, 20, 0x3533C0
ptr = [ju(HEAD + 16 * i + 8) for i in range(STAGES)]
ends = sorted(set(ptr)) + [HEAD]
rows, first = [], {}
for p in sorted(set(ptr)):
    end = min(e for e in ends if e > p)
    n = (end - p) // 40
    first[p] = (len(rows), n)
    rows += [(ju(p + 40 * k), num(ju(p + 40 * k + 24)), num(ju(p + 40 * k + 28))) for k in range(n)]
out.append("\n/* Road surfaces: kind, grip, rolling drag */\nstatic const struct { int kind; float grip, roll; } k_surface[] = {")
out += ["    { %d, %s, %s }," % r for r in rows]
out.append("};\n/* Each course's lines above: first, count (0: not a course of that release) */\nstatic const unsigned char k_course[20][2] = {")
for i, p in enumerate(ptr):
    a, n = first[p]
    out.append("    { %d, %d }," % ((a, n) if p != COMMON or i in (0, 18, 19) else (0, 0)))
out.append("};")

# Cars: the driving part of the record (weight, gears, revs, torque curve), where it differs.
RANGES = ((0x008, 0x00C), (0x16C, 0x1B0), (0x1C4, 0x204))
CAR, XCAR = 0x360AC0, 0x33BDA8
# Unused ids all point at one stand-in record.
JP = [ju(CAR + 4 * i) for i in range(330)]
XB = [xu(XCAR + 4 * i) for i in range(330)]
JNONE, XNONE = max(JP, key=JP.count), max(XB, key=XB.count)
diffs, cars, missing = [], [], []
for i in range(330):
    j, x = JP[i], XB[i]
    if XB.count(x) > 1 and x == XNONE:
        continue
    if j == JNONE and i != JP.index(JNONE):
        missing.append(i)
        continue
    if abs(f(ju(j + 0x18C)) - f(xu(x + 0x18C))) > 0.01:
        missing.append(i)
        continue
    d = [(o, num(ju(j + o))) for a, b in RANGES for o in range(a, b, 4) if ju(j + o) != xu(x + o)]
    cars.append((i, len(diffs), len(d)))
    diffs += d
out.append("\n/* Car record fields that differ: offset, value */\nstatic const struct { unsigned short at; float v; } k_car_diff[] = {")
for i in range(0, len(diffs), 6):
    out.append("    " + " ".join("{ 0x%03X, %s }," % d for d in diffs[i:i + 6]))
out.append("};\n/* The cars both releases have: id, first line above, count */\nstatic const struct { unsigned short id, first, n; } k_car[] = {")
for i in range(0, len(cars), 6):
    out.append("    " + " ".join("{ %d, %d, %d }," % c for c in cars[i:i + 6]))
out.append("};")
open(sys.argv[3], "w", newline="\n").write("\n".join(out).replace("/*  */\n", "") + "\n")
print(len(cars), "cars,", len(diffs), "differences,", len(rows), "surfaces; without Japanese numbers:", missing)
print("stand-ins %x (%d), %x (%d)" % (JNONE, JP.count(JNONE), XNONE, XB.count(XNONE)), "index", JP.index(JNONE), XB.index(XNONE))
