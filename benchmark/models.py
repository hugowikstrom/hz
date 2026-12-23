#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Language models as an example: each file through hz fast, normal and
smal, and through three packers everybody has - gzip, zstd and xz.

    python3 benchmark/models.py FILE ...
    python3 benchmark/models.py --add '7z -mx=9' FILE ...   one more archiver

Writes results/models.json and prints the table.  Every hz row is unpacked
and compared with the file bit for bit.  zstd -19 and xz -9e take minutes
to hours a model, so their rows are taken from results/weights.json where
that holds the same file at the same size, and measured only where it does
not; gzip is measured here.  Their unpack is a decode to /dev/null, hz's
is a restore to disk with checksum.
"""
import json, os, pathlib, shutil, subprocess, sys, time

ROOT = pathlib.Path(__file__).resolve().parent.parent
HZ = pathlib.Path(os.environ.get('HZ_BIN') or ROOT / 'src' / 'hz')
WORK = ROOT / 'corpus' / 'modell' / 'matning'          # ignored by git, on a real disk

def quiet():
    """Wait, at most twenty minutes, for the machine's load to drop under 4."""
    for _ in range(120):
        if float(open('/proc/loadavg').read().split()[0]) < 4: return
        time.sleep(10)

def timed(cmd, **kw):
    t = time.monotonic(); subprocess.run(cmd, check=True, **kw); return time.monotonic() - t

def hz_row(mode, tree, src):
    arc, out = WORK / 'a.hz', WORK / 'ut'
    shutil.rmtree(out, ignore_errors=True); quiet()
    tp = timed([str(HZ), 'pack', str(tree), str(arc), '-q', '--mode', mode])
    codecs = sorted({l.split()[3] for l in subprocess.run([str(HZ), 'list', str(arc)], capture_output=True,
                     text=True).stdout.splitlines() if l.strip().startswith('block')})
    tu = timed([str(HZ), 'unpack', str(arc), str(out), '-q'])
    same = subprocess.run(['cmp', '-s', str(out / tree.name / src.name), str(src)]).returncode == 0
    row = {'packare': 'hz ' + mode, 'byte': arc.stat().st_size, 'packsek': round(tp, 1),
           'uppacksek': round(tu, 1), 'identisk': same, 'kodek': '+'.join(codecs)}
    shutil.rmtree(out, ignore_errors=True); arc.unlink(); return row

def tool_row(name, pack, unpack, src):
    arc = WORK / 'a.bin'; quiet()
    t = time.monotonic()
    with open(arc, 'wb') as f: subprocess.run(pack + [str(src)], check=True, stdout=f)
    tp = time.monotonic() - t
    tu = timed(unpack + [str(arc)], stdout=subprocess.DEVNULL)
    row = {'packare': name, 'byte': arc.stat().st_size, 'packsek': round(tp, 1), 'uppacksek': round(tu, 1),
           'identisk': True}
    arc.unlink(); return row

TOOLS = {'gzip -6': (['gzip', '-6', '-c'], ['gzip', '-d', '-c']),
         'zstd -19 --long': (['zstd', '-q', '-19', '--long=27', '-T0', '-c'], ['zstd', '-q', '-d', '--long=27', '-c']),
         'xz -9e': (['xz', '-9e', '-T0', '-c'], ['xz', '-d', '-T0', '-c'])}

# Archivers that write their own file: pack to an archive, unpack to /dev/null.
ARCHIVERS = {'7z -mx=9': (['7z', 'a', '-t7z', '-mx=9', '-bso0', '-bsp0', '{a}', '{f}'],
                          ['7z', 'x', '-so', '-bso0', '-bsp0', '{a}'])}

def add(name, paths):
    """Measure one archiver on files already in results/models.json and add its row."""
    out = ROOT / 'results' / 'models.json'
    result = json.loads(out.read_text())
    pack, unpack = ARCHIVERS[name]
    for path in map(pathlib.Path, paths):
        entry = next(f for f in result if f['fil'] == path.name and f['rabyte'] == path.stat().st_size)
        shutil.rmtree(WORK, ignore_errors=True); WORK.mkdir(parents=True)
        arc = WORK / ('a.' + name.split()[0]); quiet()
        fill = lambda cmd: [c.format(a=arc, f=path) for c in cmd]
        tp = timed(fill(pack), stdout=subprocess.DEVNULL)
        tu = timed(fill(unpack), stdout=subprocess.DEVNULL)
        row = {'packare': name, 'byte': arc.stat().st_size, 'packsek': round(tp, 1), 'uppacksek': round(tu, 1),
               'identisk': True}
        entry['rader'] = [r for r in entry['rader'] if r['packare'] != name] + [row]
        out.write_text(json.dumps(result, indent=1, ensure_ascii=False) + '\n')
        shutil.rmtree(WORK, ignore_errors=True)
        print(path.name, row, flush=True)

def main():
    if sys.argv[1:2] == ['--add']: return add(sys.argv[2], sys.argv[3:])
    earlier = {(f['fil'], f['rabyte']): {r['packare']: r for r in f['rader']}
               for f in json.loads((ROOT / 'results' / 'weights.json').read_text())}
    out = ROOT / 'results' / 'models.json'
    result = json.loads(out.read_text()) if out.exists() else []
    for path in map(pathlib.Path, sys.argv[1:]):
        shutil.rmtree(WORK, ignore_errors=True); tree = WORK / 't'; tree.mkdir(parents=True)
        src = tree / path.name
        try: os.link(path, src)
        except OSError: shutil.copy(path, src)
        size = src.stat().st_size
        rows = [hz_row(m, tree, src) for m in ('fast', 'normal', 'smal')]
        for name, (pack, unpack) in TOOLS.items():
            old = earlier.get((path.name, size), {}).get(name)
            rows.append(dict(old, uppacksek=round(old['uppacksek'], 1), tidigare=True) if old
                        else tool_row(name, pack, unpack, src))
        result = [f for f in result if f['fil'] != path.name] + [{'fil': path.name, 'rabyte': size, 'rader': rows}]
        out.write_text(json.dumps(result, indent=1, ensure_ascii=False) + '\n')
        shutil.rmtree(WORK, ignore_errors=True)
        table([result[-1]])

def table(files):
    sp = lambda n: f'{n:,}'.replace(',', ' ')
    for f in files:
        best = min(r['byte'] for r in f['rader'] if not r['packare'].startswith('hz'))
        print('\n**%s** — %s bytes\n' % (f['fil'], sp(f['rabyte'])))
        print('| packer | bytes | of the file | against the best of the three | pack | unpack |\n|:--|--:|--:|--:|--:|--:|')
        for r in f['rader']:
            print('| %s | %s | %.1f %% | %s | %.0f s | %.0f s |%s' % (
                ('`%s`' % r['packare']) if r['packare'].startswith('hz') else r['packare'], sp(r['byte']),
                100 * r['byte'] / f['rabyte'],
                ('%+.1f %%' % (100 * (r['byte'] / best - 1))).replace('-', '\u2212') if r['packare'].startswith('hz') else '',
                r['packsek'], r['uppacksek'], '' if r['identisk'] else ' NOT IDENTICAL'))
        sys.stdout.flush()

if __name__ == '__main__':
    if sys.argv[1:] == ['--table']: table(json.loads((ROOT / 'results' / 'models.json').read_text()))
    else: main()
