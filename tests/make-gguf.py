#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""A small GGUF file for the test suite: every kind of tensor the weight
coder has a model for, with the statistics those models are built on.

    python3 tests/make-gguf.py OUT.gguf [seed]
    python3 tests/make-gguf.py OUT.safetensors [seed]
    python3 tests/make-gguf.py OUT.bin [seed]            whisper.cpp's ggml, with repeated blocks

Nothing here is a real model.  The floats are Gaussian with a scale per row
and per column (what the scale classes look for); the quantised tensors are
records of the Q5_K and Q6_K sizes whose low bits follow their high bits
(what the record layouts look for).  Deterministic for a given seed.
"""
import random, struct, sys

def kv_string(key, value):
    k, v = key.encode(), value.encode()
    return struct.pack('<Q', len(k)) + k + struct.pack('<IQ', 8, len(v)) + v

def kv_u32(key, value):
    k = key.encode()
    return struct.pack('<Q', len(k)) + k + struct.pack('<II', 4, value)

def floats(rng, rows, cols, fmt):
    rs = [2.0 ** rng.uniform(-2, 2) for _ in range(rows)]
    cs = [2.0 ** rng.uniform(-3, 1) for _ in range(cols)]
    return struct.pack('<%d%s' % (rows * cols, fmt),
                       *[rng.gauss(0, 0.02) * rs[r] * cs[c] for r in range(rows) for c in range(cols)])

def quant(rng, bits):
    """One weight's quant: a clipped Gaussian over 2**bits levels."""
    top = (1 << bits) - 1
    return max(0, min(top, int(rng.gauss(top / 2, top / 6) + 0.5)))

def q5k(rng, records):
    out = bytearray()
    for _ in range(records):
        q = [quant(rng, 5) for _ in range(256)]
        qh, qs = bytearray(32), bytearray(128)
        for j in range(4):
            for l in range(32):
                a, b = q[64 * j + l], q[64 * j + 32 + l]
                qs[32 * j + l] = (a & 15) | (b & 15) << 4
                qh[l] |= (a >> 4) << (2 * j) | (b >> 4) << (2 * j + 1)
        out += bytes(rng.getrandbits(8) for _ in range(4)) + bytes(rng.randrange(40) for _ in range(12)) + qh + qs
    return bytes(out)

def q6k(rng, records):
    out = bytearray()
    for _ in range(records):
        ql, qh = bytearray(128), bytearray(64)
        for h in range(2):
            for l in range(32):
                q = [quant(rng, 6) for _ in range(4)]
                ql[64 * h + l]      = (q[0] & 15) | (q[2] & 15) << 4
                ql[64 * h + l + 32] = (q[1] & 15) | (q[3] & 15) << 4
                qh[32 * h + l] = (q[0] >> 4) | (q[1] >> 4) << 2 | (q[2] >> 4) << 4 | (q[3] >> 4) << 6
        out += ql + qh + bytes(rng.randrange(256) for _ in range(16)) + bytes(rng.getrandbits(8) for _ in range(2))
    return bytes(out)

def q50(rng, blocks):
    """Q5_0 blocks, 22 bytes for 32 weights: scale, the 32 high bits, the low
    nibbles.  One block in ten is a copy of an earlier one, as whisper's are."""
    out = []
    for _ in range(blocks):
        if out and rng.random() < 0.1: out.append(out[rng.randrange(len(out))]); continue
        q = [quant(rng, 5) for _ in range(32)]
        qh = sum((x >> 4) << j for j, x in enumerate(q))
        qs = bytes((q[j] & 15) | (q[j + 16] & 15) << 4 for j in range(16))
        out.append(struct.pack('<eI', rng.uniform(0.001, 0.02), qh) + qs)
    return b''.join(out)

def ggml(rng, path):
    """whisper.cpp's framing: magic, hyperparameters, mel filters, vocabulary,
    then tensors with their headers in front of them and nothing between."""
    tensors = [('encoder.conv1.weight', [3, 80, 64], 1, floats(rng, 64, 240, 'e')),
               ('decoder.token_embedding.weight', [256, 700], 1, floats(rng, 700, 256, 'e')),
               ('encoder.blocks.0.mlp.0.weight', [320, 1280], 6, q50(rng, 12800)),
               ('encoder.blocks.0.mlp.0.bias', [64], 0, floats(rng, 1, 64, 'f'))]
    out = b'lmgg' + struct.pack('<11i', 300, 1500, 384, 6, 4, 448, 384, 6, 4, 80, 2008)
    out += struct.pack('<ii', 80, 201) + floats(rng, 80, 201, 'f')
    out += struct.pack('<i', 300) + b''.join(struct.pack('<I', len(w)) + w for w in (b'tok%d' % i for i in range(300)))
    for name, dims, typ, raw in tensors:
        n = name.encode()
        out += struct.pack('<3i', len(dims), len(n), typ) + struct.pack('<%di' % len(dims), *dims) + n + raw
    open(path, 'wb').write(out)

def main():
    rng = random.Random(int(sys.argv[2]) if len(sys.argv) > 2 else 20261219)
    if sys.argv[1].endswith('.bin'): return ggml(rng, sys.argv[1])
    tensors = [                                   # name, dims (GGUF order: columns first), type, bytes
        ('embd.weight',  [256, 900], 1,  floats(rng, 900, 256, 'e')),
        ('pos.weight',   [64, 300],  0,  floats(rng, 300, 64, 'f')),
        ('norm.bias',    [64],       0,  floats(rng, 1, 64, 'f')),
        ('blk.q5.weight', [256, 12000], 13, q5k(rng, 12000)),
        ('blk.q6.weight', [256, 10000], 14, q6k(rng, 10000)),
        ('ids',          [1000],     26, struct.pack('<1000i', *[rng.randrange(50000) for _ in range(1000)])),
    ]
    if sys.argv[1].endswith('.safetensors'):
        # The same floats and ids in the other framing: eight bytes of
        # length, a JSON header padded with spaces, the bytes.  Quantised
        # records have no dtype there and are left out.
        import json
        names = {0: 'F32', 1: 'F16', 26: 'I32'}
        head, data = {'__metadata__': {'format': 'pt', 'note': 'made by tests/make-gguf.py'}}, b''
        for name, dims, typ, raw in tensors:
            if typ not in names: continue
            head[name] = {'dtype': names[typ], 'shape': dims[::-1], 'data_offsets': [len(data), len(data) + len(raw)]}
            data += raw
        text = json.dumps(head, separators=(',', ':')).encode()
        text += b' ' * ((-len(text)) % 8)
        open(sys.argv[1], 'wb').write(struct.pack('<Q', len(text)) + text + data)
        return
    align = 32
    pad = lambda n: (-n) % align
    infos, data, off = b'', b'', 0
    for name, dims, typ, raw in tensors:
        n = name.encode()
        infos += struct.pack('<Q', len(n)) + n + struct.pack('<I', len(dims))
        infos += b''.join(struct.pack('<Q', d) for d in dims) + struct.pack('<IQ', typ, off)
        data += raw + bytes(pad(len(raw))); off = len(data)
    kvs = kv_string('general.architecture', 'test') + kv_u32('general.alignment', align) \
        + kv_string('tokenizer.note', 'the quick brown fox jumps over the lazy dog. ' * 400)
    head = b'GGUF' + struct.pack('<IQQ', 3, len(tensors), 3) + kvs + infos
    open(sys.argv[1], 'wb').write(head + bytes(pad(len(head))) + data)

if __name__ == '__main__':
    main()
