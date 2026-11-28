"""One folder of every texture: the archive extraction (extract_textures.py)
plus whatever the runtime dump (AM_TEX_DUMP) caught that the archives do not
hold as such -- textures the game builds or alters after loading them (car
sheets with the paint colour or details applied, menu text, screen grabs).

    py -3 tools/textures/merge_dump.py [extracted] [dump] [out]

Defaults: work/textures_extracted, work/textures_dump, work/textures_all.
Files keep their names (<hash16>_<W>x<H>_f<format>.png), so a texture in both
is copied once. index.csv says where each came from.
"""
import csv
import os
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))


def main():
    ex = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "work", "textures_extracted")
    du = sys.argv[2] if len(sys.argv) > 2 else os.path.join(ROOT, "work", "textures_dump")
    out = sys.argv[3] if len(sys.argv) > 3 else os.path.join(ROOT, "work", "textures_all")
    os.makedirs(out, exist_ok=True)
    rows, have = [], set()
    for r in csv.DictReader(open(os.path.join(ex, "index.csv"))):
        shutil.copy2(os.path.join(ex, r["file"]), os.path.join(out, r["file"]))
        have.add(r["file"])
        rows.append({"file": r["file"], "hash": r["hash"], "image_hash": r.get("image_hash", ""),
                     "width": r["width"], "height": r["height"],
                     "source": "archive %s entry %s" % (r["archive"], r["entry"]), "kind": r["kind"]})
    extra = 0
    if os.path.exists(os.path.join(du, "index.csv")):
        for r in csv.DictReader(open(os.path.join(du, "index.csv"))):
            if r["file"] in have:
                continue
            shutil.copy2(os.path.join(du, r["file"]), os.path.join(out, r["file"]))
            have.add(r["file"])
            rows.append({"file": r["file"], "hash": r["hash"], "image_hash": r.get("image_hash", ""),
                         "width": r["width"], "height": r["height"],
                         "source": "runtime dump (frame %s)" % r["first_frame"],
                         "kind": "NV2A format %s" % r["nv2a_format"]})
            extra += 1
    with open(os.path.join(out, "index.csv"), "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
        w.writeheader()
        w.writerows(rows)
    print("%d textures in %s (%d only from the runtime dump)" % (len(rows), out, extra))


if __name__ == "__main__":
    main()
