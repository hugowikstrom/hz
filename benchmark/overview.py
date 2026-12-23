#!/usr/bin/env python3
"""One table over every corpus and model: share of the original, pack, unpack.

Reads results/<corpus>.json and results/models.json.  zstd -19 --long is
the reference: its cell is archive bytes as a percentage of the input,
seconds to pack and seconds to unpack.  Every other cell (gzip -6,
xz -9e, 7z -mx=9, hz fast, normal and smal) is the archive's size against zstd's,
minus for smaller and plus for larger, and how many times faster or
slower than zstd it packs and unpacks.  The best of each of the three on a line is in bold.  Nothing is
measured here.

    python3 benchmark/overview.py           English, for the README
    python3 benchmark/overview.py --sv      Swedish decimal commas
    python3 benchmark/overview.py --figure  the same as a page of dots, on
                                            stdout; report/img/against-zstd.png
                                            is that page through
        google-chrome --headless --no-sandbox --hide-scrollbars \\
            --force-device-scale-factor=2 --window-size=1240,696 \\
            --screenshot=report/img/against-zstd.png page.html
"""
import json
import sys
from pathlib import Path

RESULTS = Path(__file__).resolve().parent.parent / "results"
CORPORA = ["kod", "enwik8", "silesia", "logg", "png", "gif", "foto", "film", "arkiv"]
COLUMNS = [  # heading, row name in a corpus file, row name in models.json
    ("gzip −6", "tar.gz -6", "gzip -6"),
    ("zstd −19", "tar.zst -19 --long", "zstd -19 --long"),
    ("xz −9e", "tar.xz -9e", "xz -9e"),
    ("7z −mx=9", "7z -mx=9", "7z -mx=9"),
    ("hz `fast`", "nvz snabb", "hz fast"),
    ("hz `normal`", "nvz normal", "hz normal"),
    ("hz `smal`", "nvz liten", "hz smal"),
]
MODELS = {
    "qwen2.5-0.5b-q4_k_m.gguf": "Qwen2.5\u20110.5B\u00a0Q4",
    "smollm2-360m.safetensors": "SmolLM2\u2011360M\u00a0f16",
    "qwen2.5-0.5b-bf16.safetensors": "Qwen2.5\u20110.5B\u00a0bf16",
    "bge-m3-FP16.gguf": "bge\u2011m3\u00a0f16",
    "ggml-large-v3.bin": "Whisper\u2011v3\u00a0f16",
    "Qwen3-8B-Q5_K_M.gguf": "Qwen3\u20118B\u00a0Q5",
}


def seconds(s):
    return f"{s:.2f}" if s < 1 else f"{s:.1f}" if s < 10 else f"{s:.0f}"


def bold(text, yes):
    return f"**{text}**" if yes else text


def times(t, ref, words):
    """A time against the reference's as a ratio: '4.0× faster', '28× slower'."""
    q = ref / t if t <= ref else t / ref
    n = f"{q:.1f}" if q < 9.95 else f"{q:.0f}"
    return words[2] if n == "1.0" else f"{n}× {words[0] if t <= ref else words[1]}"


def block(name, raw, rows, words):
    """Three table lines for one corpus: size, pack, unpack.  rows are the six
    measurements in COLUMNS order; zstd, the second, is the reference."""
    ref, out = rows[1], []
    for label, key in zip(words[3:], ("byte", "packsek", "uppacksek")):
        least = min(r[key] for r in rows)
        cells = []
        for r in rows:
            if r is ref:
                text = f"{100 * r[key] / raw:.1f} %" if key == "byte" else f"{seconds(r[key])} s"
            elif key == "byte":
                text = f"{100 * (r[key] / ref[key] - 1):+.1f} %".replace("-", "−")
            else:
                text = times(r[key], ref[key], words)
            cells.append(bold(text, r[key] == least).replace(" ", "\u00a0"))
        out.append(f"| {name if key == 'byte' else ''} | {label} | " + " | ".join(cells) + " |")
    return out


def table_rows():
    """(name, raw bytes, the six measurements) for every corpus and model."""
    for name in CORPORA:
        d = json.loads((RESULTS / f"{name}.json").read_text())
        yield name, d["rabyte"], [d["matningar"][c[1]] for c in COLUMNS]
    for f in json.loads((RESULTS / "models.json").read_text()):
        rows = {r["packare"]: r for r in f["rader"]}
        yield MODELS.get(f["fil"], f["fil"]), f["rabyte"], [rows[c[2]] for c in COLUMNS]


# The figure: one line a corpus, three strips, zstd the vertical rule in
# each.  xz is a grey square; the three hz modes are the coloured dots.
MARKS = [(2, "xz −9e", "#8a8a8a", "sq"), (3, "7z −mx=9", "#3d3d3d", "di"), (4, "hz fast", "#257de0", "o"),
         (5, "hz normal", "#f47230", "o"), (6, "hz smal", "#00b894", "o")]
ROW, TOP, LEFT, STRIP, GAP = 34, 104, 168, 320, 34


def mark(shape, x, y, colour, ring=True):
    """A square for xz, a diamond for 7-Zip, a dot for hz."""
    edge = ' stroke="#fff" stroke-width="1.500"' if ring else ""
    if shape == "sq":
        return f'<rect x="{x - 5:.1f}" y="{y - 5}" width="10" height="10" fill="{colour}"{edge}/>'
    if shape == "di":
        return (f'<path d="M{x:.1f} {y - 7} L{x + 7:.1f} {y} L{x:.1f} {y + 7} L{x - 7:.1f} {y} Z" '
                f'fill="{colour}"{edge}/>')
    return f'<circle cx="{x:.1f}" cy="{y}" r="6" fill="{colour}"{edge}/>'


def figure():
    import math
    data = list(table_rows())
    height = TOP + ROW * len(data) + 82
    out = [f'<!doctype html><meta charset="utf-8"><body style="margin:0;background:#fff">'
           f'<svg xmlns="http://www.w3.org/2000/svg" width="1240" height="{height}" '
           f'font-family="Inter, Helvetica Neue, Arial, sans-serif">',
           '<text x="24" y="38" font-size="21" font-weight="700" fill="#191919">'
           'xz, 7-Zip and hz against zstd −19</text>',
           '<text x="24" y="62" font-size="13.5" fill="#666">Each line is one corpus or model; '
           'the black rule is zstd. Left of the rule is better in all three strips.</text>']
    x = 650
    for _, label, colour, shape in MARKS:
        out.append(mark(shape, x + 6, 33, colour, ring=False))
        out.append(f'<text x="{x + 18}" y="37.500" font-size="13.500" fill="#191919">{label}</text>')
        x += 120
    strips = [("archive size against zstd", "byte", [-60, -40, -20, 0, 20, 40, 60, 80], None),
              ("pack time against zstd", "packsek", [0.01, 0.1, 1, 10, 100], "log"),
              ("unpack time against zstd", "uppacksek", [0.1, 1, 10, 100, 1000], "log")]
    for i, (title, key, ticks, kind) in enumerate(strips):
        x0 = LEFT + i * (STRIP + GAP)
        lo, hi = (math.log10(ticks[0]), math.log10(ticks[-1])) if kind else (ticks[0] - 10, ticks[-1] + 5)

        def at(v, x0=x0, lo=lo, hi=hi, kind=kind):
            v = math.log10(v) if kind else v
            return x0 + STRIP * (min(max(v, lo), hi) - lo) / (hi - lo)

        out.append(f'<text x="{x0}" y="{TOP - 12}" font-size="13.500" font-weight="700" '
                   f'fill="#191919">{title}</text>')
        for t in ticks:
            ref = t == (1 if kind else 0)
            label = "zstd" if ref else f"{t:+d} %".replace("-", "−") if not kind else \
                f"{1 / t:g}×" if t < 1 else f"{t:g}×"
            out.append(f'<line x1="{at(t):.1f}" x2="{at(t):.1f}" y1="{TOP}" y2="{TOP + ROW * len(data)}" '
                       f'stroke="{"#191919" if ref else "#e6e6e6"}" stroke-width="{1.500 if ref else 1}"/>')
            out.append(f'<text x="{at(t):.1f}" y="{TOP + ROW * len(data) + 18}" font-size="11.500" '
                       f'text-anchor="middle" fill="#666">{label}</text>')
        out.append(f'<text x="{at(1 if kind else 0) - 12:.1f}" y="{TOP + ROW * len(data) + 36}" font-size="11.500" '
                   f'text-anchor="end" fill="#666">← {"faster" if kind else "smaller"}</text>')
        out.append(f'<text x="{at(1 if kind else 0) + 12:.1f}" y="{TOP + ROW * len(data) + 36}" font-size="11.500" '
                   f'fill="#666">{"slower" if kind else "larger"} →</text>')
        for j, (name, raw, rows) in enumerate(data):
            y = TOP + ROW * j + ROW / 2
            if i == 0:
                if j == len(CORPORA):
                    out.append(f'<line x1="24" x2="1216" y1="{TOP + ROW * j}" y2="{TOP + ROW * j}" '
                               f'stroke="#bdbdbd" stroke-dasharray="3 3"/>')
                out.append(f'<text x="{LEFT - 14}" y="{y + 4.500}" font-size="13" text-anchor="end" '
                           f'fill="#191919">{name}</text>')
            xs = []
            for col, _, colour, shape in MARKS:
                v = rows[col][key] / rows[1][key]
                xs.append((at(v if kind else 100 * (v - 1)), colour, shape))
            out.append(f'<line x1="{min(p[0] for p in xs):.1f}" x2="{max(p[0] for p in xs):.1f}" '
                       f'y1="{y}" y2="{y}" stroke="#d6d6d6" stroke-width="1.500"/>')
            for px, colour, shape in xs:
                out.append(mark(shape, px, y, colour))
    out.append(f'<text x="24" y="{height - 14}" font-size="11.500" fill="#666">Time strips are logarithmic. '
               'hz 2.4.0, 24 threads; results/*.json and results/models.json. Dots lie on top of each other where modes '
               'tie. gzip is left out: its archive is the larger on every line.</text></svg>')
    print("\n".join(out).replace(".500", ".5"))


def main():
    if "--figure" in sys.argv:
        return figure()

    comma = "--sv" in sys.argv
    words = (("snabbare", "långsammare", "som zstd", "storlek", "packning", "uppackning") if comma else
             ("faster", "slower", "as zstd", "size", "pack", "unpack"))
    lines = ["| | | " + " | ".join(c[0] + ((" (referens)" if comma else " (reference)") if i == 1 else "")
                                   for i, c in enumerate(COLUMNS)) + " |",
             "|:--|:--|" + "--:|" * len(COLUMNS)]
    for name, raw, rows in table_rows():
        lines += block(name, raw, rows, words)
    out = "\n".join(lines)
    print(out.replace(".", ",").replace("2,5\u20110,5B", "2.5\u20110.5B") if comma else out)


if __name__ == "__main__":
    main()
