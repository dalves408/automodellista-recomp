"""Lists the game's Spanish strings (the text Portuguese replaces) and every pointer to each, from your own
default.xbe, into work/lang/es_strings.json (git-ignored: it is the game's text).

    python tools/lang/spanish_strings.py [game_files/default.xbe]

Portuguese runs the game in Spanish and points each of these pointers at the Portuguese text instead
(src/am_lang_game.c). A string is found by the pointers to it; one no pointer reaches is listed with refs [].
"""
import json
import struct
import sys
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from extract_text import Xbe  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
ES_LO, ES_HI = 0x2F5000, 0x300248     # the Spanish text, after the Japanese and before the course names


def main():
    x = Xbe(sys.argv[1] if len(sys.argv) > 1 else ROOT / 'game_files' / 'default.xbe')
    strings = {}
    a = ES_LO
    while a < ES_HI:
        o = x.off(a)
        s = x.d[o:o + 512].split(b'\0')[0]
        if len(s) >= 2:
            try:
                t = s.decode('utf-8')
                if any(c.isalpha() for c in t) and not any(0x3000 <= ord(c) for c in t):
                    strings[a] = s
            except UnicodeDecodeError:
                pass
            a += len(s) + 1
        else:
            a += 1
    # every aligned dword in the image that holds one of these addresses
    refs = {a: [] for a in strings}
    for v, vs, ra, rs in x.secs:
        for i in range(0, rs - 3, 4):
            w = struct.unpack_from('<I', x.d, ra + i)[0]
            if w in refs:
                refs[w].append(v + i)
    out = []
    for a in sorted(strings):
        t = strings[a].decode('utf-8')
        out.append({'addr': hex(a), 'crc': '%08x' % zlib.crc32(strings[a]), 'refs': [hex(r) for r in refs[a]], 'es': t})
    path = ROOT / 'work' / 'lang' / 'es_strings.json'
    path.parent.mkdir(parents=True, exist_ok=True)
    json.dump(out, open(path, 'w', encoding='utf-8'), ensure_ascii=False, indent=0)
    nref = sum(1 for e in out if e['refs'])
    print(f"{len(out)} Spanish strings, {nref} with pointers, {sum(len(e['refs']) for e in out)} pointers -> {path}")


if __name__ == '__main__':
    main()
