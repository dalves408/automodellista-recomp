"""Checks the Portuguese work chunks (work/lang/pt/NN.json) against the Spanish (work/lang/es_strings.json):
every string translated, the same %-codes, tab codes, <..> tags and leading/trailing spaces, and lines not much
longer than the Spanish ones (the game's boxes are sized for them)."""
import glob
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
es = json.load(open(ROOT / 'work' / 'lang' / 'es_strings.json', encoding='utf-8'))
pt = {}
for f in sorted(glob.glob(str(ROOT / 'work' / 'lang' / 'pt' / '[0-9][0-9].json'))):
    for i, t in json.load(open(f, encoding='utf-8')):
        pt[i] = t
codes = re.compile(r'%[0-9]*[a-z]|\t.|<[^>]*>')
bad = 0
for i, e in enumerate(es):
    s = e['es']
    if i not in pt:
        print(f'{i}: missing'); bad += 1; continue
    p = pt[i]
    if sorted(codes.findall(s)) != sorted(codes.findall(p)):
        print(f'{i}: codes {codes.findall(s)} vs {codes.findall(p)}: {p!r}'); bad += 1
    if len(s) - len(s.lstrip(' ')) != len(p) - len(p.lstrip(' ')):
        print(f'{i}: leading spaces: {s!r} / {p!r}'); bad += 1
    if s.endswith(' ') != p.endswith(' '):
        print(f'{i}: trailing space: {s!r} / {p!r}'); bad += 1
    if len(p.rstrip()) > max(len(s.rstrip()) + 3, 37):
        print(f'{i}: long {len(p.rstrip())} vs {len(s.rstrip())}: {p!r}'); bad += 1
print(f'{len(pt)} of {len(es)} translated, {bad} to look at')
sys.exit(1 if bad else 0)
