#!/usr/bin/env python3
"""Converts the disc's movies to ready-to-show files for the DS build (platform/nds/source/nds_fmv.c).

usage: tools/convert_movies.py <folder with *.MOV> <output folder> [NAME ...]     needs ffmpeg

Decoding the PS1 format takes the DS 40 to 70 ms of the 66 ms each frame has, so it is done here, once.
Output NAME.DSV: a 512-byte header, then one 36352-byte record per frame (15 frames/s):
  512 B palette (256 x BGR555, entry 0 black), 256x115 pixels of one byte, padding to 30208 B,
  1470 stereo 16-bit samples at 22050 Hz, padding to 6144 B.
The output is game data: keep it out of the repository.
"""
import array, os, struct, subprocess, sys, tempfile

W, H, SAMPLES = 256, 115, 1470
ALL = ["EACLOGO", "BLIZZARD", "DIABLO1", "FPRST3", "DIABVIC1", "DIABVIC2", "DIABVIC3", "DIABEND1"]
F0, F1 = (0, 60, 115, 98, 122), (0, 0, -52, -55, -60)


def adpcm(blocks, hist, out):
    s1, s2 = hist
    for o in range(0, len(blocks) - 15, 16):
        shift, filt = blocks[o] & 15, min((blocks[o] >> 4) & 7, 4)
        if shift > 12:
            shift = 9
        f0, f1 = F0[filt], F1[filt]
        for b in blocks[o + 2:o + 16]:
            for nib in (b & 15, b >> 4):
                s = ((nib - 16 if nib > 7 else nib) * 4096 >> shift) + ((s1 * f0 + s2 * f1 + 32) >> 6)
                s = 32767 if s > 32767 else -32768 if s < -32768 else s
                out.append(s)
                s2, s1 = s1, s
    hist[:] = s1, s2


def convert(src, dst):
    data = open(src, "rb").read()
    frames = len(data) // 20480
    left, right, hl, hr = array.array("h"), array.array("h"), [0, 0], [0, 0]
    # DIABEND files carry one language per channel: English is the left one of DIABEND1
    mono = os.path.basename(src).startswith("DIABEND")
    with tempfile.TemporaryDirectory() as tmp:
        raw = os.path.join(tmp, "m.str")      # the video sectors as a raw CD image, which ffmpeg can read
        with open(raw, "wb") as f:
            for n in range(frames):
                for s in range(8):
                    o = (n * 10 + s) * 2048
                    f.write(b"\0" + b"\xff" * 10 + b"\0" + b"\0\2\0\2" + b"\1\1\x48\0" * 2 + data[o:o + 2048] + bytes(280))
                o = (n * 10 + 8) * 2048
                size = struct.unpack_from("<I", data, o + 4)[0]
                adpcm(data[o + 32:o + 32 + size], hl, left)
                if not mono:
                    adpcm(data[o + 2080:o + 2080 + size], hr, right)
        if mono:
            right = left
        vf = (f"scale={W}:{H}:flags=lanczos:in_range=full:out_range=full,format=rgb24,split[a][b];"
              "[a]palettegen=max_colors=256:reserve_transparent=1:stats_mode=single[p];"
              "[b][p]paletteuse=new=1:dither=sierra2_4a")
        ff = subprocess.Popen(["ffmpeg", "-hide_banner", "-loglevel", "fatal", "-f", "psxstr", "-i", raw, "-an",
                               "-filter_complex", vf, "-fps_mode", "passthrough", "-pix_fmt", "pal8", "-f", "rawvideo", "-"],
                              stdout=subprocess.PIPE)
        shift = bytes((i + 1) & 255 for i in range(256))     # the unused (transparent) entry 255 becomes 0, black
        done = 0
        with open(dst + ".tmp", "wb") as out:
            out.write(struct.pack("<4s5I", b"DSV1", W, H, frames, 22050, SAMPLES).ljust(512, b"\0"))
            while True:
                fr = ff.stdout.read(W * H + 1024)
                if len(fr) < W * H + 1024:
                    break
                pal = [0] * 256
                for i in range(255):
                    b, g, r = fr[W * H + i * 4:W * H + i * 4 + 3]
                    q = [min(31, (c * 31 + 127) // 255) for c in (r, g, b)]
                    pal[i + 1] = q[0] | q[1] << 5 | q[2] << 10
                snd = array.array("h", bytes(SAMPLES * 4))
                for c, ch in enumerate((left, right)):
                    part = ch[done * SAMPLES:(done + 1) * SAMPLES]
                    snd[c:2 * len(part):2] = part
                out.write((struct.pack("<256H", *pal) + fr[:W * H].translate(shift)).ljust(30208, b"\0"))
                out.write(snd.tobytes().ljust(6144, b"\0"))
                done += 1
        ff.wait()
    if done != frames:
        os.remove(dst + ".tmp")
        sys.exit(f"{src}: ffmpeg decoded {done} of {frames} frames")
    os.replace(dst + ".tmp", dst)
    print(f"{os.path.basename(dst)}: {frames} frames, {os.path.getsize(dst) / 1e6:.1f} MB, "
          f"sound {len(left) / 22050:.2f} s, video {frames / 15:.2f} s", flush=True)


if __name__ == "__main__":
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    os.makedirs(sys.argv[2], exist_ok=True)
    for name in sys.argv[3:] or ALL:
        convert(os.path.join(sys.argv[1], name + ".MOV"), os.path.join(sys.argv[2], name + ".DSV"))
