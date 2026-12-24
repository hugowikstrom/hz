#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Dominance: is nvz better AND faster than the best established tool?

    python3 experiment/dominance.py [corpus...]
    python3 experiment/dominance.py --markdown   # the project page's table
    python3 experiment/dominance.py --html       # the figure, for a 2x screenshot
    python3 experiment/dominance.py --with-7z    # 7-Zip joins the established field

The report's tables compare size and time separately. The harder question
was raised on 2026-11-18: better than the established tools, everywhere —
faster and at least as good. That demands beating the SAME opponent on
both axes at once.

The script measures nothing itself; it reads results/<corpus>.json, which
benchmark/measure.py fills. The opponent per corpus is whichever established
packer produced the smallest archive, with its own measured pack time. Of
nvz's modes, the smallest of those that dominate is counted; if none
dominates, the smallest is still shown, so the row says how close it came
and on which axis it fell.
"""
import json, sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CORPORA = ['kod', 'png', 'foto', 'gif', 'film', 'arkiv', 'logg', 'silesia', 'enwik8']

# How the project page names each corpus and each mode. The page used to
# carry these figures by hand, which is how it came to describe a packer
# two measurement runs old; --markdown emits the table it should paste.
TITLES = {'kod': 'source code', 'png': 'images (PNG)', 'foto': 'photos (JPEG)',
          'gif': 'images (GIF)', 'film': 'video (H.264/VP9)',
          'arkiv': 'archives (zip/tar.gz)', 'logg': 'log files',
          'silesia': 'Silesia', 'enwik8': 'enwik8'}
MODES = {'snabb': 'fast', 'normal': 'normal', 'liten': 'smal'}
OPPONENTS = {'tar.xz -9e': '`xz -9e`', 'tar.zst -22 --ultra': '`zstd -22`',
             'tar.zst -19 --long': '`zstd -19`', 'tar.bz2 -9': '`bzip2 -9`',
             'tar.gz -6': '`gzip -6`', 'tar.gz -9 (pigz)': '`pigz -9`',
             'tar.zst -3 (dagens)': '`zstd -3`', '7z -mx=9': '`7z -mx=9`', 'tar (okomprimerad)': '`tar`'}
MIB = 1024 * 1024
# The field is the tar pipeline's four - gzip, bzip2, zstd, xz - as it has
# been since the question was put. 7-Zip was measured on 2026-12-23 and is
# a harder opponent on time; --with-7z lets it in, and the report gives
# both counts.
WITH_7Z = '--with-7z' in sys.argv[1:]


def rows(chosen):
    """One record per corpus: the opponent, hz's pick, and the verdict."""
    for k in chosen:
        f = ROOT / 'results' / f'{k}.json'
        if not f.exists():
            continue
        m = json.loads(f.read_text())['matningar']
        established = {n: v for n, v in m.items()
                       if not n.startswith('nvz') and (WITH_7Z or not n.startswith('7z'))}
        nvz = {n: v for n, v in m.items() if n.startswith('nvz') and n != 'nvz utan knep'}
        if not established or not nvz:
            continue
        bn, bv = min(established.items(), key=lambda kv: kv[1]['byte'])
        bb, bs = bv['byte'], bv['packsek']
        dom = [(v['byte'], v['packsek'], n) for n, v in nvz.items()
               if v['byte'] <= bb and v['packsek'] <= bs]
        cand = [(v['byte'], v['packsek'], n) for n, v in nvz.items()]
        b, t, label = min(dom) if dom else min(cand)
        yield k, bn, bb, bs, label.replace('nvz ', ''), b, t, bool(dom)


def markdown(chosen):
    """The project page's dominance table, sorted by how much hz wins."""
    out = ['| corpus | best established | MiB | s | hZ | MiB | s | outcome |',
           '|:--|:--|--:|--:|:--|--:|--:|:--|']
    recs = sorted(rows(chosen), key=lambda r: (r[5] - r[2]) / r[2])
    # The page sets percentages with a typographic minus, not a hyphen.
    pct = lambda v: f'{v:+.1f} %'.replace('-', '\u2212')
    for k, bn, bb, bs, mode, b, t, dom in recs:
        dsize = (b - bb) / bb * 100
        dtime = (t - bs) / bs * 100 if bs else 0.0
        faster = f'{abs(dtime):.0f} % {"faster" if dtime < 0 else "slower"}'
        if abs(dtime) < 0.5:
            faster = 'even on time'
        if dom:
            verdict = f'**{pct(dsize)}, {faster}**'
        elif b <= bb:
            verdict = f'{pct(dsize)}, but {faster}'
        elif abs(dsize) < 0.05:
            verdict = f'nothing left to win, {faster}'
        else:
            verdict = f'{pct(dsize)}, {faster}'
        out.append(f'| {TITLES.get(k, k)} | {OPPONENTS.get(bn, bn)} | {bb/MIB:.2f} | '
                   f'{bs:.0f} | {MODES.get(mode, mode)} | {b/MIB:.2f} | {t:.0f} | {verdict} |')
    return '\n'.join(out)


CARD_CSS = """
  * { box-sizing: border-box; margin: 0; padding: 0; }
  body { background: #f2f2ee; font-family: Inter, 'Helvetica Neue', Arial, sans-serif;
         padding: 28px; width: 1308px; -webkit-font-smoothing: antialiased; }
  .card { background: #fff; border-radius: 22px; padding: 44px 48px 34px;
          box-shadow: 0 1px 3px rgba(0,0,0,.06); }
  h1 { font-size: 40px; font-weight: 800; letter-spacing: -.022em; color: #111;
       margin-bottom: 14px; }
  h1 .z, .g { color: #1a7a4c; }
  h1 em { font-style: italic; }
  .lede { font-size: 17.5px; line-height: 1.5; color: #55564f; max-width: 1050px;
          margin-bottom: 30px; }
  .lede b { color: #111; font-weight: 700; }
  table { width: 100%; border-collapse: collapse; }
  th { font-size: 12.5px; font-weight: 600; letter-spacing: .085em; color: #8a8b84;
       text-transform: uppercase; text-align: left; padding: 0 10px 11px 0; }
  th.n, td.n { text-align: right; }
  /* A right-aligned number butts straight into the next word without this. */
  th.gap, td.gap { padding-left: 26px; }
  thead tr { border-bottom: 2px solid #1d1e1a; }
  td { font-size: 19px; color: #25261f; padding: 15px 10px 15px 0;
       border-bottom: 1px solid #ececE4; }
  tbody tr:last-child td { border-bottom: none; }
  td.name { font-weight: 700; }
  td.opp { font-size: 17px; color: #6d6e66; }
  td.verdict { font-weight: 700; color: #1a7a4c; white-space: nowrap; }
  tr.muted td { color: #a9aaa2; }
  tr.muted td.verdict { font-weight: 400; font-style: italic; color: #a9aaa2; }
  tr.trade td.verdict { color: #8a6d1f; font-weight: 600; }
  .band { margin-top: 26px; background: #eaf3ee; border-radius: 11px;
          padding: 16px 22px; font-size: 17px; color: #25261f; }
  .band b { color: #1a7a4c; }
  code { font-family: 'DejaVu Sans Mono', monospace; font-size: 15px;
         background: #f4f4ef; padding: 1px 6px; border-radius: 4px; }
  .foot { display: flex; justify-content: space-between; margin-top: 20px;
          font-size: 14.5px; color: #8a8b84; }
"""


def html(chosen, when):
    """The project-page figure, rendered by a headless browser at 2x."""
    recs = sorted(rows(chosen), key=lambda r: (r[5] - r[2]) / r[2])
    won = sum(1 for r in recs if r[7])
    body = []
    for k, bn, bb, bs, mode, b, t, dom in recs:
        dsize = (b - bb) / bb * 100
        dtime = (t - bs) / bs * 100 if bs else 0.0
        pace = ('even on time' if abs(dtime) < 0.5 else
                f'{abs(dtime):.0f} % {"faster" if dtime < 0 else "slower"}')
        size_txt = f'{dsize:+.1f} %'.replace('-', '\u2212')
        if dom:
            cls, verdict = '', f'\u2713 {size_txt} \u00b7 {pace}'
        elif abs(dsize) < 0.05:
            cls, verdict = ' class="muted"', f'nothing left to win \u00b7 {pace}'
        else:
            cls, verdict = ' class="trade"', f'{size_txt} \u00b7 {pace}'
        opp = OPPONENTS.get(bn, bn).strip('`').replace('-', '\u2212')
        body.append(
            f'<tr{cls}><td class="name">{TITLES.get(k, k)}</td><td class="opp">{opp}</td>'
            f'<td class="n">{bb/MIB:,.2f}</td><td class="n">{bs:,.0f}</td>'
            f'<td class="gap">{MODES.get(mode, mode)}</td><td class="n">{b/MIB:,.2f}</td>'
            f'<td class="n">{t:,.0f}</td><td class="verdict gap">{verdict}</td></tr>')
    return f"""<!DOCTYPE html><html><head><meta charset="utf-8">
<style>{CARD_CSS}</style></head><body><div class="card">
<h1>hyper<span class="z">Z</span>ip \u2014 smaller <em>and</em> faster, measured corpus by corpus</h1>
<p class="lede">Per corpus the opponent is whichever of gzip, bzip2, zstd and xz made the
<b>smallest</b> archive, with its own measured pack time, on the same machine. Winning means
beating it on both axes at once \u2014 <b>{won} of {len(recs)}</b> do.</p>
<table><thead><tr><th>corpus</th><th>best established</th><th class="n">MiB</th>
<th class="n">s</th><th class="gap">hyperZip</th><th class="n">MiB</th><th class="n">s</th>
<th class="gap">outcome</th></tr></thead><tbody>{''.join(body)}</tbody></table>
<div class="band">Full name <b>hyperZip</b> \u00b7 short <b>hZ</b> \u00b7 command <code>hz</code>
 \u00b7 archive suffix <code>.hz</code> (nvz-era <code>.nv</code> is always read)</div>
<div class="foot"><span>Ryzen AI 9 HX 470, 24 threads \u00b7 {when} \u00b7 every number
regenerates from results/*.json</span><span>github.com/hugowikstrom/hz \u00b7
nattviken.com/en/projects/hz</span></div>
</div></body></html>"""


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    chosen = args or CORPORA
    if '--markdown' in sys.argv[1:]:
        print(markdown(chosen))
        return
    if '--html' in sys.argv[1:]:
        # The figure is dated by the measurement, not by the render: the
        # whole point of the footer is to say when the numbers were taken.
        when = max((ROOT / 'results' / f'{k}.json').stat().st_mtime
                   for k in chosen if (ROOT / 'results' / f'{k}.json').exists())
        import datetime
        print(html(chosen, datetime.date.fromtimestamp(when).isoformat()))
        return
    print(f"{'corpus':<10} {'best established':<24} {'bytes':>13} {'sec':>6} | "
          f"{"hz":<8} {'bytes':>13} {'sec':>6} | outcome")
    dominated = total = 0
    for k in chosen:
        f = ROOT / 'results' / f'{k}.json'
        if not f.exists():
            continue
        m = json.loads(f.read_text())['matningar']
        established = {n: v for n, v in m.items()
                       if not n.startswith('nvz') and (WITH_7Z or not n.startswith('7z'))}
        nvz = {n: v for n, v in m.items() if n.startswith('nvz') and n != 'nvz utan knep'}
        if not established or not nvz:
            continue
        bn, bv = min(established.items(), key=lambda kv: kv[1]['byte'])
        bb, bs = bv['byte'], bv['packsek']
        dom = [(v['byte'], v['packsek'], n) for n, v in nvz.items()
               if v['byte'] <= bb and v['packsek'] <= bs]
        cand = [(v['byte'], v['packsek'], n) for n, v in nvz.items()]
        b, t, label = min(dom) if dom else min(cand)
        total += 1
        if dom:
            outcome, dominated = 'DOMINATES', dominated + 1
        elif b <= bb:
            outcome = 'smaller, but slower'
        elif t <= bs:
            outcome = 'faster, but larger'
        else:
            outcome = 'worse on both'
        spaced = lambda n: f'{n:,}'.replace(',', ' ')
        print(f'{k:<10} {bn:<24} {spaced(bb):>13} {bs:>6.0f} | '
              f'{label.replace("nvz ", "").replace("hz ", ""):<8} {spaced(b):>13} {t:>6.0f} | '
              f'{outcome} ({(b-bb)/bb*100:+.2f} % size, {(t-bs)/bs*100:+.0f} % time)')
    print(f'\ndominates on {dominated} of {total} corpora')


if __name__ == '__main__':
    main()
