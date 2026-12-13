#!/usr/bin/env python3 -I
"""Reference decoder for the streamed music/speech VAGs on the disc (STREAM*.BIN/DIR), to compare with what the
wasm SPU emulation decodes (PsyCross patch 0010 capture, tools/browse.mjs DUMP=).

  vagref.py ref  <datadir> <NAME.VAG> <out.wav>          decode the file straight from the stream bin (mono, 16-bit)
  vagref.py cmp  <datadir> <NAME.VAG> <cap.json> [out.wav]   compare a browse.mjs capture with the reference

Stream file layout: DIR = 'LDIR', u32 count, then 20-byte entries (u32 offset, u32 size, name[12]);
the BIN holds 0x3000-byte chunks per file: 0x80 byte header (u16 chunk number) + 0x2F80 bytes of ADPCM blocks.
Never print or commit the data this reads."""
import sys, struct, json, base64, wave, os

K0 = [0, 60, 115, 98, 122]
K1 = [0, 0, -52, -55, -60]

def find(datadir, name):
    for n in (1, 2, 3, 4):
        d = open(f"{datadir}/files/STREAM{n}.DIR", "rb").read()
        cnt = struct.unpack_from("<I", d, 4)[0]
        for i in range(cnt):
            o = 8 + 20 * i
            nm = d[o + 8:o + 20].split(b"\0")[0].decode()
            if nm == name:
                off, size = struct.unpack_from("<II", d, o)
                return n, off, size
    raise SystemExit("not found: " + name)

def payload(datadir, name):
    n, off, size = find(datadir, name)
    nch = (size + 0x2F80 - 1) // 0x2F80
    out = bytearray()
    with open(f"{datadir}/files/STREAM{n}.BIN", "rb") as f:
        for c in range(nch):
            f.seek(off + c * 0x3000)
            ch = f.read(0x3000)
            out += ch[0x80:]
    return bytes(out[:size - size % 16]), (n, off, size, nch)

def decode(adpcm):
    """standard SPU ADPCM; flags ignored (the game rewrites them while streaming). Returns list of 28-sample blocks."""
    p1 = p2 = 0.0
    blocks = []
    for b in range(0, len(adpcm) - 15, 16):
        sp = adpcm[b]
        filt = min((sp >> 4) & 0xF, 4)
        shift = sp & 0xF
        blk = []
        for i in range(14):
            for nib in (adpcm[b + 2 + i] & 0xF, adpcm[b + 2 + i] >> 4):
                s = nib - 16 if nib >= 8 else nib
                v = s * 2.0 ** (12 - shift)
                v = v + p1 * K0[filt] / 64.0 + p2 * K1[filt] / 64.0
                p2, p1 = p1, v
                blk.append(max(-32768, min(32767, int(round(v)))))
        blocks.append(tuple(blk))
    return blocks

def write_wav(path, samples, rate):
    with wave.open(path, "wb") as w:
        w.setnchannels(1); w.setsampwidth(2); w.setframerate(rate)
        w.writeframes(struct.pack("<%dh" % len(samples), *samples))

def main():
    mode, datadir, name = sys.argv[1:4]
    adpcm, info = payload(datadir, name)
    ref = decode(adpcm)
    print(f"{name}: STREAM{info[0]}.BIN off=0x{info[1]:x} size={info[2]} chunks={info[3]} blocks={len(ref)} ({len(ref)*28/10983:.1f} s at 10983 Hz)")
    if mode == "ref":
        write_wav(sys.argv[4], [s for b in ref for s in b], 10983)
        return
    cap = json.load(open(sys.argv[4]))
    pcm = struct.unpack("<%dh" % (len(base64.b64decode(cap["pcm"])) // 2), base64.b64decode(cap["pcm"]))
    nb = len(pcm) // 28
    # waveform check: the voice reads the file in order and wraps the ring (verified below by the raw block order), so
    # the captured PCM must equal the reference decode of the file from block 0; the SPU float math differs by 1 LSB
    rflat = [x for b in ref for x in b]
    n = min(len(pcm), len(rflat))
    diff = [abs(pcm[i] - rflat[i]) for i in range(n)]
    print("PCM vs straight decode of the file: %d samples (%.1f s), max |diff| %d, samples differing by more than 2: %d, rms ref %.0f" % (
        n, n / 10983, max(diff), sum(1 for d in diff if d > 2), (sum(x * x for x in rflat[:n]) / n) ** 0.5))
    if "raw" in cap:   # ADPCM domain first: does the SPU RAM the voice reads hold the file's blocks (flag byte masked)?
        raw = base64.b64decode(cap["raw"])
        fidx = {}
        for i in range(0, len(adpcm) - 15, 16):
            fidx.setdefault(adpcm[i:i + 1] + adpcm[i + 2:i + 16], []).append(i // 16)
        rseq = []
        for i in range(0, len(raw) - 15, 16):
            k = raw[i:i + 1] + raw[i + 2:i + 16]
            rseq.append(fidx[k][0] if k in fidx else None)
        print("raw ADPCM blocks read by the voice: %d, found in file: %d" % (len(rseq), sum(1 for r in rseq if r is not None)))
        # only blocks that occur once in the file identify their position; report runs of (file chunk) as the voice reads
        uniq = [fidx[adpcm[i * 16:i * 16 + 1] + adpcm[i * 16 + 2:i * 16 + 16]] for i in range(len(adpcm) // 16)]
        runs = []
        for i in range(0, len(raw) - 15, 16):
            k = raw[i:i + 1] + raw[i + 2:i + 16]
            c = fidx.get(k)
            if c is None or len(c) != 1: continue
            ch = c[0] // 760
            if runs and runs[-1][0] == ch and c[0] >= runs[-1][3]: runs[-1][2] = i // 16; runs[-1][3] = c[0]
            else: runs.append([ch, i // 16, i // 16, c[0]])
        print("voice read order (file chunk of 760 blocks: captured block range):")
        for r in runs[:40]: print("  chunk %d: read blocks %d..%d (ring pos %d..%d)" % (r[0], r[1], r[2], r[1] % 2280, r[2] % 2280))
    index = {}
    for i, b in enumerate(ref):
        index.setdefault(b, []).append(i)
    seq = []
    for i in range(nb):
        b = tuple(pcm[i * 28:(i + 1) * 28])
        seq.append(index.get(b, [None])[0] if b in index else None)
    # classify transitions of reference block index between consecutive captured blocks
    ok = rep = skip = unk = 0
    events = []
    last = None
    for i, r in enumerate(seq):
        if r is None:
            unk += 1
            continue
        if last is not None:
            d = r - last
            if d == 1: ok += 1
            else:
                if d <= 0: rep += 1
                else: skip += 1
                if len(events) < 40: events.append((i, last, r, d))
        last = r
    print(f"captured blocks={nb} matched-in-order={ok} jumps-back={rep} jumps-forward={skip} not-in-reference={unk}")
    for e in events: print("  captured block %d: ref %d -> %d (%+d)" % e)
    # chunk boundary report: captured chunk metadata
    meta = cap["meta"]
    print("chunks=%d, wall time %.2f s .. %.2f s" % (len(meta), meta[0][0] / 1000, meta[-1][0] / 1000))
    if len(sys.argv) > 5:
        write_wav(sys.argv[5], list(pcm), 10983)

main()
