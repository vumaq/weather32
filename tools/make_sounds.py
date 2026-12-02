#!/usr/bin/env python3
"""Cut the rain loops and thunder clips out of public domain (CC0) recordings; build weather32/sounds.h.

The recordings aren't kept in the repo; download them to one folder and pass it:

  OpenGameArt "rain long thunder" by WuxiaScrub (CC0)
      https://opengameart.org/content/rain-long-thunder  -> rain-thunder.ogg
  itch.io "Rain and Thunder" by CluckFox (CC0)
      https://cluckfox.itch.io/rain-and-thunder  -> unzip; the .flac files
  OpenGameArt "rain loopable" by Ylmir (CC0)
      https://opengameart.org/content/rain-loopable  -> "Rain OGG.zip"; unzip, rename 1-4.ogg to rain1-4.ogg

  tools/make_sounds.py <folder>

Each clip is decoded to 16 kHz mono (GStreamer: gst-launch-1.0), cut, faded in and out, has what's below
~150 Hz taken out (the board's little speaker can't play it, and it only uses up headroom), is set to
the same loudness, and is stored as 4-bit IMA ADPCM (8 KB a second).
"""
import array, math, os, subprocess, sys, tempfile, wave

RATE = 16000
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "weather32", "sounds.h")

# rain, light to heavy: (file, start s); LOOP_S long, made to loop without a seam
LOOP_S, XFADE_S = 12.0, 1.5
RAIN = [("rain4.ogg", 4.0), ("rain3.ogg", 4.0), ("rain1.ogg", 4.0), ("rain2.ogg", 4.0)]

# (file, start s, end s): each a single strike, from where it starts to where it has rolled away
CLIPS = [
    ("rain-thunder.ogg", 21.35, 33.0),
    ("01 - CluckFox - Porch 1.flac", 2.15, 9.5),
    ("01 - CluckFox - Porch 1.flac", 24.9, 30.0),
    ("01 - CluckFox - Porch 1.flac", 55.15, 63.5),
    ("02 - CluckFox - Porch 2.flac", 14.95, 19.6),
    ("02 - CluckFox - Porch 2.flac", 18.2, 26.5),
    ("02 - CluckFox - Porch 2.flac", 41.2, 47.0),
    ("05 - CluckFox - Chimney 2.flac", 0.35, 5.0),
]

STEPS = [7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80,
         88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544,
         598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749,
         3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487,
         12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767]
INDEX = [-1, -1, -1, -1, 2, 4, 6, 8]


def decode(path):
    with tempfile.NamedTemporaryFile(suffix=".wav") as t:
        subprocess.run(["gst-launch-1.0", "-q", "filesrc", f"location={path}", "!", "decodebin", "!",
                        "audioconvert", "!", "audioresample", "!",
                        f"audio/x-raw,format=S16LE,channels=1,rate={RATE}", "!", "wavenc", "!",
                        "filesink", f"location={t.name}"], check=True)
        w = wave.open(t.name)
        return [x / 32768 for x in array.array("h", w.readframes(w.getnframes()))]


def highpass(x):
    k = math.exp(-2 * math.pi * 150 / RATE)
    for _ in range(2):
        lp, y = 0.0, []
        for v in x:
            lp = k * lp + (1 - k) * v
            y.append(v - lp)
        x = y
    return x


def make_loop(x):
    # the end cross-fades (equal power) into the start, so it plays round and round without a seam
    n, f = int(LOOP_S * RATE), int(XFADE_S * RATE)
    x = highpass(x[:n + f])
    y = x[:n]
    for i in range(f):
        t = i / f
        y[i] = x[i] * math.sqrt(t) + x[n + i] * math.sqrt(1 - t)
    rms = math.sqrt(sum(v * v for v in y) / len(y))
    g = min(0.2 / rms, 0.95 / max(abs(v) for v in y))
    return [v * g for v in y]


def prepare(x):
    x = highpass(x)  # ~150 Hz
    # fades: 50 ms in, the last 25% out
    n = len(x)
    fi, fo = int(0.01 * RATE), n // 4  # in: just enough not to click
    x = [v * min(1, i / fi) * min(1, (n - i) / fo) for i, v in enumerate(x)]
    # loudness: the loudest second to the same level, without the peaks going over
    loud = max(math.sqrt(sum(v * v for v in x[s:s + RATE]) / RATE) for s in range(0, max(1, n - RATE), RATE // 4))
    peak = max(abs(v) for v in x)
    g = min(0.25 / loud, 0.95 / peak)
    return [v * g for v in x]


def adpcm(x):
    # starts from the first sample, with a step to suit, so a loop restarts cleanly
    pred = max(-32768, min(32767, int(x[0] * 32767)))
    idx = 40
    start = (pred, idx)
    out, nib = bytearray(), None
    for v in x:
        s = max(-32768, min(32767, int(v * 32767)))
        step = STEPS[idx]
        d = s - pred
        code = 0
        if d < 0:
            code, d = 8, -d
        diff = step >> 3
        if d >= step: code |= 4; d -= step; diff += step
        if d >= step >> 1: code |= 2; d -= step >> 1; diff += step >> 1
        if d >= step >> 2: code |= 1; diff += step >> 2
        pred = max(-32768, min(32767, pred - diff if code & 8 else pred + diff))
        idx = max(0, min(88, idx + INDEX[code & 7]))
        if nib is None:
            nib = code
        else:
            out.append(nib | code << 4)
            nib = None
    if nib is not None:
        out.append(nib)
    return out, start


def main():
    src = sys.argv[1]
    cache, parts, table, total = {}, [], [], 0
    parts.append("// Generated by tools/make_sounds.py - do not edit.\n"
                 "// From public domain (CC0) recordings: \"rain long thunder\" by WuxiaScrub and \"rain loopable\"\n"
                 "// by Ylmir (OpenGameArt), \"Rain and Thunder\" by CluckFox (itch.io).\n"
                 "#pragma once\n#include <stdint.h>\n\n"
                 f"static const int CLIP_RATE = {RATE};  // 4-bit IMA ADPCM, low nibble first\n"
                 "// peak: the loudest moment (the clap), in samples: the screen flashes then\n"
                 "// sharp: it has a crack (a burst of high frequencies), so it can be a close strike\n"
                 "struct Clip { uint32_t samples; const uint8_t *data; int16_t pred0; uint8_t idx0; uint32_t peak; bool sharp; };\n\n")

    def load(f):
        if f not in cache:
            cache[f] = decode(os.path.join(src, f))
        return cache[f]

    def emit(name, x, note):
        nonlocal total
        data, (p0, i0) = adpcm(x)
        win = RATE // 50  # 20 ms
        peak = max(range(0, len(x) - win, win // 2), key=lambda j: sum(v * v for v in x[j:j + win])) + win // 2
        # crack: the high frequencies (first difference) at their burst against their usual level
        hf = sorted(sum((x[j + i] - x[j + i - 1]) ** 2 for i in range(1, win)) for j in range(0, len(x) - win, win))
        sharp = 10 * math.log10((hf[-1] + 1e-12) / (hf[len(hf) // 10] + 1e-12)) > 10
        total += len(data)
        rows = [", ".join(str(v) for v in data[j:j + 32]) for j in range(0, len(data), 32)]
        parts.append(f"static const uint8_t {name}[] = {{\n" + ",\n".join(rows) + "\n};\n")
        print(f"{name}: {note}, {len(data) / 1024:.0f} KB, loudest at {peak / RATE:.2f} s{', sharp' if sharp else ''}")
        return f"  {{{len(x)}, {name}, {p0}, {i0}, {peak}, {'true' if sharp else 'false'}}},  // {note}"

    rain = [emit(f"rain{i}", make_loop(load(f)[int(a * RATE):]), f"{f} from {a} s, loop")
            for i, (f, a) in enumerate(RAIN)]
    thunder = [emit(f"thunder{i}", prepare(load(f)[int(a * RATE):int(b * RATE)]), f"{f} {a}-{b} s")
               for i, (f, a, b) in enumerate(CLIPS)]
    parts.append("static const Clip RAIN_LOOPS[] = {  // light to heavy\n" + "\n".join(rain) + "\n};\n"
                 f"static const int N_RAIN = {len(RAIN)};\n")
    parts.append("static const Clip THUNDER[] = {\n" + "\n".join(thunder) + "\n};\n"
                 f"static const int N_THUNDER = {len(CLIPS)};\n")
    with open(OUT, "w") as o:
        o.write("".join(parts))
    print(f"sounds.h: {len(RAIN)} rain loops, {len(CLIPS)} thunder clips, {total / 1024:.0f} KB")


if __name__ == "__main__":
    main()
