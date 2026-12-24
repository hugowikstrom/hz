#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""The full-matrix figure, rendered from results/*.json.

    python3 report/figures.py --matrix > matrix.html

The figure used to be drawn by hand, which is how it came to show a
packer and a corpus set two measurement runs old. Everything here is read
from the result files; nothing is typed in. Render it with:

    google-chrome --headless --force-device-scale-factor=2 \\
        --window-size=1740,760 --screenshot=out.png matrix.html

A corpus whose result file was not refreshed in the latest run is marked
in the footer rather than quietly mixed in with the rest.
"""
import datetime, json, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MIB = 1024 * 1024

# corpus key -> (row title, whether it is one of the standard corpora)
ROWS = [('kod', 'source code'), ('png', 'images PNG'), ('foto', 'photos JPEG'),
        ('gif', 'images GIF'), ('film', 'video'), ('arkiv', 'archives'),
        ('logg', 'log files'), ('symbios3d', 'mixed tree'),
        ('silesia', 'Silesia'), ('enwik8', 'enwik8')]

# result-file row -> (column head, the algorithm under it)
COLS = [('tar.gz -6', 'gzip \u22126', 'deflate: LZ77+Huffman'),
        ('tar.gz -9 (pigz)', 'gzip \u22129', 'deflate: LZ77+Huffman'),
        ('tar.bz2 -9', 'bzip2 \u22129', 'BWT+Huffman'),
        ('tar.zst -3 (dagens)', 'zstd \u22123', 'LZ77+tANS (FSE)'),
        ('tar.zst -19 --long', 'zstd \u221219', 'LZ77+tANS, 128M window'),
        ('tar.zst -22 --ultra', 'zstd \u221222', 'LZ77+tANS, 2G window'),
        ('tar.xz -9e', 'xz \u22129e', 'LZMA2'),
        ('7z -mx=9', '7-Zip \u22129', 'LZMA2, solid, threaded'),
        ('nvz snabb', 'hZ fast', 'dedup+sort+zstd \u22123'),
        ('nvz utan knep', 'hZ plain', 'probe only, no tricks'),
        ('nvz normal', 'hZ normal', 'transforms+probe zstd/xz'),
        ('nvz liten', 'hZ smal', '+ context mixing: hzcm/DaVinci/Argus')]

CSS = """
 * { box-sizing: border-box; margin: 0; padding: 0; }
 body { background: #f2f2ee; font-family: Inter, 'Helvetica Neue', Arial, sans-serif;
        padding: 26px; width: 1820px; -webkit-font-smoothing: antialiased; }
 .card { background: #fff; border-radius: 22px; padding: 38px 42px 28px; }
 h1 { font-size: 33px; font-weight: 800; letter-spacing: -.022em; color: #111;
      margin-bottom: 11px; }
 h1 .z { color: #1a7a4c; }
 .lede { font-size: 15.5px; color: #55564f; margin-bottom: 24px; }
 table { width: 100%; border-collapse: collapse; }
 th { text-align: right; padding: 0 0 9px 16px; vertical-align: bottom; }
 th.c { text-align: left; }
 th .h { display: block; font-size: 15px; font-weight: 700; color: #25261f;
         white-space: nowrap; }
 th .a { display: block; font-size: 11px; font-weight: 400; color: #9a9b93;
         margin-top: 3px; }
 thead tr { border-bottom: 2px solid #1d1e1a; }
 td { text-align: right; padding: 11px 0 11px 16px; border-bottom: 1px solid #ededE6;
      font-size: 17px; color: #25261f; white-space: nowrap; }
 td.c { text-align: left; }
 tbody tr:last-child td { border-bottom: none; }
 .nm { font-weight: 700; font-size: 17px; white-space: nowrap; }
 .raw { display: block; font-size: 12px; color: #9a9b93; font-weight: 400;
        margin-top: 2px; }
 .sec { display: block; font-size: 11.5px; color: #a6a79f; margin-top: 2px; }
 .best { color: #1a7a4c; font-weight: 700; }
 .stale .nm, .stale td { color: #a9aaa2; }
 .foot { display: flex; justify-content: space-between; margin-top: 18px;
         font-size: 13px; color: #8a8b84; }
"""


def matrix():
    data, fresh = {}, {}
    for k, _ in ROWS:
        f = ROOT / 'results' / f'{k}.json'
        if f.exists():
            data[k] = json.loads(f.read_text())
            # A row measured before `maskin` was recorded is from an older run.
            fresh[k] = any('maskin' in v for v in data[k]['matningar'].values())
    head = ''.join(f'<th><span class="h">{h}</span><span class="a">{a}</span></th>'
                   for _, h, a in COLS)
    body = []
    for k, title in ROWS:
        if k not in data:
            continue
        d, m = data[k], data[k]['matningar']
        pct = {c: m[c]['byte'] / d['rabyte'] * 100 for c, _, _ in COLS if c in m}
        best = min(pct.values()) if pct else None
        cells = []
        for c, _, _ in COLS:
            if c not in m:
                cells.append('<td>\u2014</td>'); continue
            v, p = m[c], pct[c]
            cls = ' class="best"' if best is not None and abs(p - best) < 1e-9 else ''
            cells.append(f'<td><span{cls}>{p:.1f} %</span>'
                         f'<span class="sec">{v["packsek"]:.0f} / {v["uppacksek"]:.0f} s</span></td>')
        stale = ' class="stale"' if not fresh.get(k) else ''
        body.append(f'<tr{stale}><td class="c"><span class="nm">{title}</span>'
                    f'<span class="raw">{d["rabyte"]/MIB:,.0f} MiB</span></td>'
                    f'{"".join(cells)}</tr>')
    old = [t for k, t in ROWS if k in data and not fresh.get(k)]
    note = (f' \u00b7 {", ".join(old)} not re-measured in this run (greyed)'
            if old else '')
    when = datetime.date.fromtimestamp(
        max((ROOT / 'results' / f'{k}.json').stat().st_mtime for k in data)).isoformat()
    return f"""<!DOCTYPE html><html><head><meta charset="utf-8"><style>{CSS}</style></head>
<body><div class="card">
<h1>hyper<span class="z">Z</span>ip \u2014 the full matrix: every corpus, every packer and its algorithm</h1>
<p class="lede">Cell: archive size as percent of the raw data (lower is better; row best in
green) \u00b7 small print: pack / unpack seconds</p>
<table><thead><tr><th class="c"><span class="h">corpus</span></th>{head}</tr></thead>
<tbody>{''.join(body)}</tbody></table>
<div class="foot"><span>Ryzen AI 9 HX 470, 24 threads \u00b7 all numbers from
results/*.json \u00b7 {when}{note}</span>
<span>github.com/hugowikstrom/hz \u00b7 nattviken.com/en/projects/hz</span></div>
</div></body></html>"""


if __name__ == '__main__':
    if '--matrix' in sys.argv[1:]:
        print(matrix())
    else:
        print(__doc__.strip(), file=sys.stderr)
        sys.exit(2)
