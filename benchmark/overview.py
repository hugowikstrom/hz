#!/usr/bin/env python3
"""One table over every corpus and model: share of the original, pack, unpack.

Reads results/<corpus>.json and results/models.json and prints, for each
of gzip -6, zstd -19 --long, xz -9e and hz fast, normal and smal, a cell
of three figures: archive bytes as a percentage of the input, seconds to
pack, seconds to unpack.  Nothing is measured here.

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
    "qwen2.5-0.5b-q4_k_m.gguf": "Qwen2.5 0.5B Q4_K_M",
    "smollm2-360m.safetensors": "SmolLM2 360M f16",
    "qwen2.5-0.5b-bf16.safetensors": "Qwen2.5 0.5B bf16",
    "bge-m3-FP16.gguf": "bge-m3 fp16",
    "ggml-large-v3.bin": "Whisper large-v3 f16",
    "Qwen3-8B-Q5_K_M.gguf": "Qwen3 8B Q5_K_M",
}


def seconds(s):
    return f"{s:.1f}" if s < 10 else f"{s:.0f}"


def cell(row, raw):
    return f"{100 * row['byte'] / raw:.1f}\u00a0· {seconds(row['packsek'])}\u00a0· {seconds(row['uppacksek'])}".replace(" ", "\u00a0")


def main():
    comma = "--sv" in sys.argv
    lines = ["| | " + " | ".join(c[0] for c in COLUMNS) + " |",
             "|:--|" + "--:|" * len(COLUMNS)]
    for name in CORPORA:
        d = json.loads((RESULTS / f"{name}.json").read_text())
        rows = d["matningar"]
        best = min(rows[c[1]]["byte"] for c in COLUMNS)
        lines.append(f"| {name} | " + " | ".join(
            ("**%s**" if rows[c[1]]["byte"] == best else "%s") % cell(rows[c[1]], d["rabyte"])
            for c in COLUMNS) + " |")
    for f in json.loads((RESULTS / "models.json").read_text()):
        rows = {r["packare"]: r for r in f["rader"]}
        best = min(rows[c[2]]["byte"] for c in COLUMNS)
        lines.append(f"| {MODELS.get(f['fil'], f['fil'])} | " + " | ".join(
            ("**%s**" if rows[c[2]]["byte"] == best else "%s") % cell(rows[c[2]], f["rabyte"])
            for c in COLUMNS) + " |")
    out = "\n".join(lines)
    print(out.replace(".", ",").replace("2,5 0,5B", "2.5 0.5B") if comma else out)


if __name__ == "__main__":
    main()
