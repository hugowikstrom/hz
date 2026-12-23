#!/usr/bin/env python3
"""One table over every corpus and model: share of the original, pack, unpack.

Reads results/<corpus>.json and results/models.json.  zstd -19 --long is
the reference: its cell is archive bytes as a percentage of the input,
seconds to pack and seconds to unpack.  Every other cell (gzip -6,
xz -9e, hz fast, normal and smal) is how many percent smaller than
zstd's the archive is, and its pack and unpack time as a percentage of
zstd's.  The best of each of the three on a line is in bold.  Nothing is
measured here.

    python3 benchmark/overview.py          English, for the README
    python3 benchmark/overview.py --sv     Swedish decimal commas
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


def line(name, raw, rows):
    """rows: the six measurements in COLUMNS order; zstd, the second, is the reference."""
    ref = rows[1]
    least = [min(r[k] for r in rows) for k in ("byte", "packsek", "uppacksek")]
    cells = []
    for r in rows:
        best = [r[k] == m for k, m in zip(("byte", "packsek", "uppacksek"), least)]
        if r is ref:
            parts = [f"{100 * r['byte'] / raw:.1f} %", f"{seconds(r['packsek'])} s", f"{seconds(r['uppacksek'])} s"]
        else:
            parts = [f"{100 * (1 - r['byte'] / ref['byte']):+.1f} %".replace("-", "−"),
                     f"{100 * r['packsek'] / ref['packsek']:.0f} %",
                     f"{100 * r['uppacksek'] / ref['uppacksek']:.0f} %"]
        cells.append("\u00a0· ".join(bold(t, b) for t, b in zip(parts, best)).replace(" ", "\u00a0"))
    return f"| {name} | " + " | ".join(cells) + " |"


def main():
    comma = "--sv" in sys.argv
    lines = ["| | " + " | ".join(c[0] + (" (reference)" if i == 1 else "") for i, c in enumerate(COLUMNS)) + " |",
             "|:--|" + "--:|" * len(COLUMNS)]
    for name in CORPORA:
        d = json.loads((RESULTS / f"{name}.json").read_text())
        lines.append(line(name, d["rabyte"], [d["matningar"][c[1]] for c in COLUMNS]))
    for f in json.loads((RESULTS / "models.json").read_text()):
        rows = {r["packare"]: r for r in f["rader"]}
        lines.append(line(MODELS.get(f["fil"], f["fil"]), f["rabyte"], [rows[c[2]] for c in COLUMNS]))
    out = "\n".join(lines)
    print(out.replace(".", ",").replace("2,5\u20110,5B", "2.5\u20110.5B") if comma else out)


if __name__ == "__main__":
    main()
