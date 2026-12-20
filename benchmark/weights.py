#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Whole model files through the weight coder, against the tensor container,
zstd and xz on the same file.

    python3 benchmark/weights.py FILE[:MiB] ... [--hz-only]

FILE is a GGUF, safetensors or whisper ggml file.  One given as PATH:N is
measured on its first N MiB (the coder accepts a file cut short), which is
how a model was measured before the coder could stream one larger than
memory; the rows are kept for comparison.
Writes results/weights.json, keeping the files it already holds and was
not asked to measure again.  Every hz row is unpacked and compared bit for
bit; `avkodsek` is the decoder alone (HZ_TIMING), `uppacksek` the whole
unpack with write and checksum - which zstd and xz, decoding to /dev/null,
do not pay, so their unpack column is a decoder and hz's is a restore.
--hz-only measures the two hz rows again and keeps the others from the
file (xz -9e takes minutes a model).
"""
import json, os, pathlib, re, shutil, subprocess, sys, time

ROOT = pathlib.Path(__file__).resolve().parent.parent
HZ = pathlib.Path(os.environ.get('HZ_BIN') or ROOT / 'src' / 'hz')     # HZ_BIN: a build kept aside while the tree is rebuilt
WORK = ROOT / 'corpus' / 'modell' / 'matning'          # ignored by git, on a real disk

def timed(cmd, **kw):
    t = time.monotonic(); r = subprocess.run(cmd, check=True, capture_output=True, text=True, **kw)
    return time.monotonic() - t, r.stdout + r.stderr

def hz_row(name, tree, src, flags):
    arc, out = WORK / 'a.hz', WORK / 'ut'
    shutil.rmtree(out, ignore_errors=True)
    tp, _ = timed([str(HZ), 'pack', str(tree), str(arc), '-q', *flags])
    tu, log = timed([str(HZ), 'unpack', str(arc), str(out), '-q'], env=dict(os.environ, HZ_TIMING='1'))
    same = subprocess.run(['cmp', '-s', str(out / tree.name / src.name), str(src)]).returncode == 0
    # a file of 256 MiB and up is streamed, and has a line of its own
    dec = re.search(r'timing stream\s+decode\s+([\d.]+)', log) or re.search(r'timing decode\s+([\d.]+)', log)
    row = {'packare': name, 'byte': arc.stat().st_size, 'packsek': round(tp, 1), 'uppacksek': round(tu, 2),
           'avkodsek': float(dec.group(1)) if dec else None, 'identisk': same}
    shutil.rmtree(out, ignore_errors=True); arc.unlink()
    return row

def tool_row(name, pack, unpack, src):
    arc = WORK / 'a.bin'
    t = time.monotonic()
    with open(arc, 'wb') as f: subprocess.run(pack + [str(src)], check=True, stdout=f)
    tp = time.monotonic() - t; t = time.monotonic()
    subprocess.run(unpack + [str(arc)], check=True, stdout=subprocess.DEVNULL)
    row = {'packare': name, 'byte': arc.stat().st_size, 'packsek': round(tp, 1),
           'uppacksek': round(time.monotonic() - t, 2), 'avkodsek': None, 'identisk': True}
    arc.unlink(); return row

def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    result = []
    old = {}
    if '--hz-only' in sys.argv:
        for f in json.loads((ROOT / 'results' / 'weights.json').read_text()): old[f['fil']] = f['rader']
    for spec in args:
        path, _, mib = spec.partition(':')
        shutil.rmtree(WORK, ignore_errors=True); tree = WORK / 't'; tree.mkdir(parents=True)
        src = tree / pathlib.Path(path).name
        if mib:
            with open(path, 'rb') as a, open(src, 'wb') as b: shutil.copyfileobj(_Limit(a, int(mib) << 20), b)
        else:
            try: os.link(path, src)
            except OSError: shutil.copy(path, src)
        label = pathlib.Path(path).name + (' (första %s MiB)' % mib if mib else '')
        rows = [hz_row('hz modell (viktkodaren)', tree, src, ['--mode', 'modell'])]
        # The tensor container holds a file in memory twice over; only the
        # weight coder streams.  Past 2 GiB the row is left out, not risked.
        if src.stat().st_size < (2 << 30): rows.append(hz_row('hz tensorbehållaren', tree, src, ['--codec', 'tensor']))
        rows += [r for r in old[label] if not r['packare'].startswith('hz ')] if label in old else [
                tool_row('zstd -19 --long', ['zstd', '-q', '-19', '--long=27', '-T0', '-c'], ['zstd', '-q', '-d', '--long=27', '-c'], src),
                tool_row('xz -9e', ['xz', '-9e', '-T0', '-c'], ['xz', '-d', '-T0', '-c'], src)]
        result.append({'fil': label,
                       'rabyte': src.stat().st_size, 'rader': rows})
        shutil.rmtree(WORK, ignore_errors=True)
    # Files measured before and not named now keep their rows: the table
    # grows a model at a time, and xz -9e on all of them again is hours.
    out = ROOT / 'results' / 'weights.json'
    kept = json.loads(out.read_text()) if out.exists() else []
    named = {f['fil'] for f in result}
    out.write_text(json.dumps([f for f in kept if f['fil'] not in named] + result, indent=1, ensure_ascii=False) + '\n')
    for f in result:
        print('\n%s — %s byte\n' % (f['fil'], f'{f["rabyte"]:,}'.replace(',', ' ')))
        print('| packer | bytes | ratio | pack | unpack | decoder alone |\n|:--|--:|--:|--:|--:|--:|')
        for r in f['rader']:
            print('| %s | %s | %.4f | %.1f s | %.2f s | %s |%s' % (r['packare'], f'{r["byte"]:,}'.replace(',', ' '),
                  f['rabyte'] / r['byte'], r['packsek'], r['uppacksek'],
                  '%.2f s' % r['avkodsek'] if r['avkodsek'] else '—', '' if r['identisk'] else ' NOT IDENTICAL'))

class _Limit:
    def __init__(self, f, n): self.f, self.n = f, n
    def read(self, k=-1):
        k = self.n if k < 0 else min(k, self.n); d = self.f.read(k); self.n -= len(d); return d

if __name__ == '__main__':
    main()
