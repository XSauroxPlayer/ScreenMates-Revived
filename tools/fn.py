"""Print decompiled functions from decomp/<name>/all.c: python -I tools/fn.py decomp/aladdin FUN_x [FUN_y ...]"""
import sys

text = open(sys.argv[1] + '/all.c', encoding='utf-8', errors='replace').read()
for name in sys.argv[2:]:
    start = text.find(f'// ===== {name} @')
    if start < 0:
        print(f'{name}: not found')
        continue
    end = text.find('\n// ===== ', start + 1)
    print(text[start:end if end > 0 else None])
