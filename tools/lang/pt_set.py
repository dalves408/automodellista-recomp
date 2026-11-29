"""Sets entries of a Portuguese work chunk: python tools/lang/pt_set.py <chunk.json> <fixes.json>
fixes.json: [[index, "text"], ...]. Keeps the chunk sorted by index."""
import json
import sys

chunk, fixes = sys.argv[1], sys.argv[2]
rows = {i: t for i, t in json.load(open(chunk, encoding='utf-8'))}
for i, t in json.load(open(fixes, encoding='utf-8')):
    rows[i] = t
with open(chunk, 'w', encoding='utf-8') as f:
    f.write('[\n' + ',\n'.join(json.dumps([i, rows[i]], ensure_ascii=False) for i in sorted(rows)) + '\n]\n')
print(f'{len(rows)} rows')
