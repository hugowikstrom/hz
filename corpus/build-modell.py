#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Build corpus/modell: the shapes model weights and training data ship in.

    python3 corpus/build-modell.py --fp16 A.gguf --quant B.gguf [--text enwik8]

  vikter/fp16-256M.gguf-skiva   256 MiB of an fp16 GGUF, from 100 MiB in
  vikter/q5k-256M.gguf-skiva    256 MiB of a quantised GGUF, from 1000 MiB in
  traning/tokens-u16.bin        word ids, most frequent first, as uint16
  traning/tokens-u32.bin        the same ids as uint32
  traning/qwen-u32.bin          ids from the quantised model's own vocabulary
  traning/corpus.jsonl          records that are one long text field
  traning/short.jsonl           records of nine short fields

Nothing here is noise.  A token stream drawn from a uniform distribution
makes every packer look equally bad and proves nothing: the ids have to be
Zipf-distributed AND carry the local redundancy of the text they came
from, so every stream is built from real text.  The weights are slices of
real models for the same reason - a Gaussian in fp16 has the right byte
planes and none of the structure a trained matrix has.

qwen-u32.bin takes its ids from the vocabulary stored in the --quant GGUF,
by greedy longest match.  That is not the model's BPE, and the token
boundaries differ from it; the id NUMBERING is the real one, which is what
a packer sees - common ids scattered over a range of 150 000.

The corpus is not in git: the weights are other people's, and 970 MB.
"""
import argparse, collections, json, pathlib, random, re, struct, sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
MIB = 1 << 20


def slice_of(src, start_mib, dest):
    with open(src, 'rb') as f:
        f.seek(start_mib * MIB)
        data = f.read(256 * MIB)
    if len(data) != 256 * MIB:
        sys.exit(f'{src}: too short for a 256 MiB slice at {start_mib} MiB')
    dest.write_bytes(data)


def gguf_vocabulary(path):
    """The tokenizer's token list, read out of a GGUF's metadata."""
    f = open(path, 'rb')
    sizes = {0: 'B', 1: 'b', 2: 'H', 3: 'h', 4: 'I', 5: 'i', 6: 'f', 7: '?', 10: 'Q', 11: 'q', 12: 'd'}
    def rd(fmt): return struct.unpack('<' + fmt, f.read(struct.calcsize('<' + fmt)))[0]
    def rstr(): return f.read(rd('Q'))
    def rval(t):
        if t == 8: return rstr()
        if t == 9:
            et, n = rd('I'), rd('Q')
            if et in sizes:
                f.seek(struct.calcsize(sizes[et]) * n, 1)
                return None
            return [rval(et) for _ in range(n)]
        return rd(sizes[t])
    if f.read(4) != b'GGUF': sys.exit(f'{path}: not a GGUF')
    rd('I'); rd('Q')
    for _ in range(rd('Q')):
        key, t = rstr().decode(), rd('I')
        v = rval(t)
        if key == 'tokenizer.ggml.tokens': return v
    sys.exit(f'{path}: no tokenizer.ggml.tokens')


def greedy_ids(tokens, data):
    trie = {}
    for i, tok in enumerate(tokens):
        if not tok or tok.startswith(b'<'): continue          # control tokens
        # GGUF writes a leading space as U+0120 and a newline as U+010A.
        b = tok.decode('utf-8', 'replace').replace('\u0120', ' ').replace('\u010a', '\n').encode()
        node = trie
        for c in b: node = node.setdefault(c, {})
        node.setdefault(-1, i)
    out, i, n = [], 0, len(data)
    while i < n:
        node, j, best, length = trie, i, -1, 0
        while j < n:
            node = node.get(data[j])
            if node is None: break
            j += 1
            v = node.get(-1)
            if v is not None: best, length = v, j - i
        if best < 0: i += 1; continue                         # a byte the vocabulary lacks
        out.append(best); i += length
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--fp16', required=True, help='an fp16 GGUF of at least 356 MiB')
    ap.add_argument('--quant', required=True, help='a quantised GGUF of at least 1256 MiB, with a tokenizer')
    ap.add_argument('--text', default=None, help='the text to build from (default: corpus/enwik8)')
    a = ap.parse_args()
    text_path = pathlib.Path(a.text) if a.text else next(p for p in (ROOT / 'corpus' / 'enwik8').rglob('*') if p.is_file())
    out = ROOT / 'corpus' / 'modell'
    (out / 'vikter').mkdir(parents=True, exist_ok=True)
    (out / 'traning').mkdir(parents=True, exist_ok=True)

    slice_of(a.fp16, 100, out / 'vikter' / 'fp16-256M.gguf-skiva')
    slice_of(a.quant, 1000, out / 'vikter' / 'q5k-256M.gguf-skiva')

    raw = text_path.read_bytes()
    src = raw.decode(errors='replace')
    words = re.findall(r'\w+|\s+|[^\w\s]', src)
    freq = collections.Counter(words)
    vocab = {w: i for i, (w, _) in enumerate(freq.most_common(65535))}
    ids = [vocab.get(w, 65535) for w in words]
    (out / 'traning' / 'tokens-u16.bin').write_bytes(struct.pack('<%dH' % len(ids), *ids))
    (out / 'traning' / 'tokens-u32.bin').write_bytes(struct.pack('<%dI' % len(ids), *ids))

    q = greedy_ids(gguf_vocabulary(a.quant), raw[:48_000_000])
    (out / 'traning' / 'qwen-u32.bin').write_bytes(struct.pack('<%dI' % len(q), *q))

    lines = src.split('\n')
    with (out / 'traning' / 'corpus.jsonl').open('w') as f:
        for i in range(0, len(lines), 20):
            f.write(json.dumps({'id': i, 'text': '\n'.join(lines[i:i+20]),
                                'source': 'wiki', 'meta': {'lang': 'en', 'score': 0.87}}) + '\n')

    random.seed(1)
    short = raw.decode(errors='replace')[:40_000_000].split('\n')
    langs, sources = ['en'] * 8 + ['sv', 'de'], ['wiki', 'forum', 'code', 'news']
    rows = []
    for i in range(0, len(short) - 1, 2):
        rows.append(json.dumps({
            'id': 'rec-%08d' % i, 'instruction': short[i][:400], 'output': short[i+1][:400],
            'lang': random.choice(langs), 'source': random.choice(sources),
            'score': round(random.random(), 4),
            'n_tokens': len(short[i]) // 4 + len(short[i+1]) // 4,
            'ts': 1760000000 + i * 37 + random.randint(0, 30),
            'meta': {'split': 'train', 'dedup': random.random() < 0.02, 'license': 'cc-by-sa'}},
            ensure_ascii=False))
    (out / 'traning' / 'short.jsonl').write_bytes(('\n'.join(rows) + '\n').encode())

    for p in sorted(out.rglob('*')):
        if p.is_file(): print(f'{p.stat().st_size:>12}  {p.relative_to(out)}')


if __name__ == '__main__':
    main()
