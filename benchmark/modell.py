#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Measure mode `modell` file by file, and print the table the report quotes.

    python3 benchmark/modell.py              measure, write results/modell.json
    python3 benchmark/modell.py --markdown   the table, from the stored result

The other corpora are measured as trees, because a tree is what an
archiver is for.  This one is measured per file, because the files have
nothing in common - what is true of fp16 weights is false of quantised
ones and false again of token ids - and a sum over them would average
away the only thing worth reading.

Two times are kept for hz's unpack.  `uppacksek` is the wall clock, which
includes writing the file, syncing it and verifying its checksum;
`avkodsek` is the decoder alone, from HZ_TIMING.  The stream tools are
timed writing to a file they do not sync or verify, so the wall clocks
are not like for like, and the decoder's own figure says by how much.
"""
import json, os, re, shutil, subprocess, sys, time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SCRATCH = Path(os.environ.get('NVPACK_SCRATCH', '/home/hugo/.cache/hz-matning')) / 'modell'
OUT = ROOT / 'results' / 'modell.json'
HZ = str(ROOT / 'src' / 'hz')

# name -> (pack, unpack); {f} the file, {d} a directory holding only it,
# {a} the archive, {u} where it is restored to.
PACKERS = {
    'zstd -3':         ('zstd -3 -T0 -q -c {f} > {a}', 'zstd -dq -c {a} > {u}/{n}'),
    'zstd -19 --long': ('zstd -19 -T0 --long=27 -q -c {f} > {a}', 'zstd -dq --long=27 -c {a} > {u}/{n}'),
    'zstd -22 --ultra':('zstd -22 --ultra -T0 --long=31 -q -c {f} > {a}', 'zstd -dq --long=31 -c {a} > {u}/{n}'),
    'xz -9e':          ('xz -9e -T0 -c {f} > {a}', 'xz -dc -T0 {a} > {u}/{n}'),
    'hz normal':       (HZ + ' pack {d} {a} -q --mode normal', HZ + ' unpack {a} {u} -q'),
    'hz modell':       (HZ + ' pack {d} {a} -q --mode modell', HZ + ' unpack {a} {u} -q'),
}


def run(cmd, env=None):
    t = time.monotonic()
    r = subprocess.run(['bash', '-o', 'pipefail', '-c', cmd], capture_output=True, text=True,
                       env=dict(os.environ, **(env or {})))
    if r.returncode: raise RuntimeError(f'{cmd}\n{r.stderr[-1500:]}')
    return time.monotonic() - t, r.stderr


def measure(f: Path, name):
    d, u, a = SCRATCH / 'in', SCRATCH / 'ut', SCRATCH / 'prov.ark'
    for x in (d, u): shutil.rmtree(x, ignore_errors=True); x.mkdir(parents=True)
    a.unlink(missing_ok=True)
    os.link(f, d / f.name) if os.stat(f).st_dev == os.stat(d).st_dev else shutil.copy(f, d / f.name)
    fields = dict(f=str(f), d=str(d), a=str(a), u=str(u), n=f.name)
    pack, unpack = (c.format(**fields) for c in PACKERS[name])
    tp, _ = run(pack)
    size = a.stat().st_size
    tu, err = run(unpack, {'HZ_TIMING': '1'})
    back = next(p for p in u.rglob('*') if p.is_file())
    same = subprocess.run(['cmp', '-s', str(f), str(back)]).returncode == 0
    row = dict(packare=name, byte=size, packsek=round(tp, 2), uppacksek=round(tu, 2), identisk=same)
    m = re.search(r'timing decode\s+([0-9.]+)', err)
    if m: row['avkodsek'] = float(m.group(1))
    for x in (d, u): shutil.rmtree(x, ignore_errors=True)
    a.unlink(missing_ok=True)
    return row


def num(x): return f'{x:,}'.replace(',', ' ')


def markdown():
    data = json.loads(OUT.read_text())
    names = [n for n in PACKERS if any(n in v['matningar'] for v in data['filer'].values())]
    print('| file | MiB | ' + ' | '.join(names) + ' |')
    print('|:--|--:|' + '--:|' * len(names))
    for fn, v in data['filer'].items():
        best = min(r['byte'] for r in v['matningar'].values())
        cells = []
        for n in names:
            r = v['matningar'].get(n)
            if not r: cells.append('–'); continue
            s = num(r['byte'])
            cells.append(f'**{s}**' if r['byte'] == best else s)
        print(f'| `{fn}` | {v["rabyte"] / 2**20:.0f} | ' + ' | '.join(cells) + ' |')
    print()
    print('| file | ' + ' | '.join(f'{n} pack / unpack' for n in names) + ' | hz modell decoder |')
    print('|:--|' + '--:|' * (len(names) + 1))
    for fn, v in data['filer'].items():
        mib = v['rabyte'] / 2**20
        cells = []
        for n in names:
            r = v['matningar'].get(n)
            cells.append(f'{r["packsek"]:.0f} s / {r["uppacksek"]:.1f} s' if r else '–')
        dec = v['matningar'].get('hz modell', {}).get('avkodsek')
        cells.append(f'{mib / dec:,.0f} MiB/s'.replace(',', ' ') if dec else '–')
        print(f'| `{fn}` | ' + ' | '.join(cells) + ' |')


def main():
    if '--markdown' in sys.argv: return markdown()
    corpus = ROOT / 'corpus' / 'modell'
    chosen = [a for a in sys.argv[1:] if not a.startswith('--')] or list(PACKERS)
    data = json.loads(OUT.read_text()) if OUT.exists() else {'corpus': 'modell', 'filer': {}}
    for f in sorted(p for p in corpus.rglob('*') if p.is_file()):
        key = str(f.relative_to(corpus))
        entry = data['filer'].setdefault(key, {'rabyte': f.stat().st_size, 'matningar': {}})
        entry['rabyte'] = f.stat().st_size
        print(f'{key}: {entry["rabyte"] / 2**20:.1f} MiB', flush=True)
        for name in chosen:
            try: r = measure(f, name)
            except Exception as e: print(f'  {name:<18} ERROR: {e}', flush=True); continue
            entry['matningar'][name] = r
            print(f'  {name:<18} {r["byte"]:>11}  x{entry["rabyte"] / r["byte"]:6.3f}  pack {r["packsek"]:>6.1f}s  '
                  f'unpack {r["uppacksek"]:>5.2f}s  {"exact" if r["identisk"] else "DIFFERS"}', flush=True)
            OUT.write_text(json.dumps(data, indent=1, ensure_ascii=False) + '\n')


if __name__ == '__main__':
    main()
