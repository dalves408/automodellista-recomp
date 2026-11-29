"""Dumps the game's text, English beside Spanish, from your own default.xbe, for translating:

    python tools/lang/extract_text.py [game_files/default.xbe] [work/lang/text.json]

The output is the game's own text, so it goes to work/ (git-ignored), never into the repository.
  messages: the 9 message tables of each language (records of 0x108 bytes: 8 bytes of layout, then the text)
  help:     the menus' help (0x168 entries of up to 3 line pointers)
"""
import json
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ARRAYS = {'en': 0x3F05E0, 'es': 0x3F0670, 'fr': 0x3F0604, 'de': 0x3F0628, 'it': 0x3F064C, 'ja': 0x3FBA08}
REC = 0x108
HELP_N = 0x168


class Xbe:
    def __init__(self, path):
        self.d = open(path, 'rb').read()
        base = struct.unpack_from('<I', self.d, 0x104)[0]
        n = struct.unpack_from('<I', self.d, 0x11C)[0]
        sh = struct.unpack_from('<I', self.d, 0x120)[0] - base
        self.secs = [struct.unpack_from('<IIIII', self.d, sh + i * 56)[1:5] for i in range(n)]

    def off(self, va):
        for v, vs, ra, rs in self.secs:
            if v <= va < v + min(rs, vs):
                return ra + va - v
        return None

    def u32(self, va):
        o = self.off(va)
        return None if o is None else struct.unpack_from('<I', self.d, o)[0]

    def cstr(self, va, n=0x100):
        o = self.off(va)
        return None if o is None else self.d[o:o + n].split(b'\0')[0]

    def find_u32(self, value):
        out, pat, i = [], struct.pack('<I', value), 0
        while True:
            i = self.d.find(pat, i)
            if i < 0:
                return out
            for v, vs, ra, rs in self.secs:
                if ra <= i < ra + rs:
                    out.append(v + i - ra)
            i += 1


def main():
    xbe = Xbe(sys.argv[1] if len(sys.argv) > 1 else ROOT / 'game_files' / 'default.xbe')
    out = Path(sys.argv[2]) if len(sys.argv) > 2 else ROOT / 'work' / 'lang' / 'text.json'
    tables = {k: [xbe.u32(a + 4 * i) for i in range(9)] for k, a in ARRAYS.items()}
    starts = sorted({t for v in tables.values() for t in v if t})

    def count(t):
        i = starts.index(t)
        nxt = starts[i + 1] if i + 1 < len(starts) else t + REC * 64
        return min((nxt - t) // REC, 128)

    messages = []
    for j in range(9):
        en, es = tables['en'][j], tables['es'][j]
        if not en or not es:
            continue
        shared = es == en
        for i in range(count(es)):
            e = xbe.cstr(en + i * REC + 8).decode('utf-8', 'replace')
            s = xbe.cstr(es + i * REC + 8).decode('utf-8', 'replace')
            messages.append({'table': j, 'index': i, 'shared_with_en': shared, 'en': e, 'es': s})

    # the help tables: the Spanish one is referenced from a per-language array
    help_tabs = {}
    for k, probe in (('es', 'Aquí puedes cambiar varias'), ('en', None)):
        pass
    es_help = 0x355810
    en_help = 0x3457A0
    refs = xbe.find_u32(es_help)
    helps = []
    for i in range(HELP_N):
        ee, se = xbe.u32(en_help + 4 * i), xbe.u32(es_help + 4 * i)
        def lines(e):
            if not e or xbe.off(e) is None:
                return None
            ls = []
            for k in range(4):
                lp = xbe.u32(e + 4 * k)
                if not lp or xbe.off(lp) is None:
                    break
                ls.append(xbe.cstr(lp, 200).decode('utf-8', 'replace'))
            return ls
        helps.append({'id': i, 'en': lines(ee), 'es': lines(se)})
    out.parent.mkdir(parents=True, exist_ok=True)
    json.dump({'tables': {k: [hex(t) if t else None for t in v] for k, v in tables.items()},
               'es_help': hex(es_help), 'es_help_refs': [hex(r) for r in refs],
               'messages': messages, 'help': helps}, open(out, 'w', encoding='utf-8'), ensure_ascii=False, indent=1)
    nm = sum(1 for m in messages if m['es'].strip())
    nh = sum(1 for h in helps if h['es'])
    print(f'{nm} messages, {nh} help entries -> {out}; Spanish help referenced at {[hex(r) for r in refs]}')


if __name__ == '__main__':
    main()
