"""Generate tiny, cute synthesized cat sound effects as embedded C++ WAV byte arrays."""
import io
import math
import os
import random
import struct
import wave

SAMPLE_RATE = 16000


def make_wav_bytes(samples):
    buf = io.BytesIO()
    with wave.open(buf, "wb") as wf:
        wf.setnchannels(1)
        wf.setsampwidth(2)
        wf.setframerate(SAMPLE_RATE)
        clipped = [max(-32767, min(32767, int(s * 32767))) for s in samples]
        wf.writeframes(struct.pack("<" + "h" * len(clipped), *clipped))
    return buf.getvalue()


def gen_meow():
    dur = 0.40
    n = int(SAMPLE_RATE * dur)
    out = []
    phase = 0.0
    for i in range(n):
        t = i / SAMPLE_RATE
        u = t / dur
        # Pitch contour: rise then gentle fall like "m-eow~"
        if u < 0.28:
            f = 500.0 + 340.0 * math.sin((u / 0.28) * math.pi * 0.5)
        else:
            v = (u - 0.28) / 0.72
            f = 840.0 - 300.0 * (v ** 1.25)
        phase += 2.0 * math.pi * f / SAMPLE_RATE
        # Soft cat-like harmonic timbre
        s = (
            0.55 * math.sin(phase)
            + 0.28 * math.sin(2.0 * phase + 0.3)
            + 0.12 * math.sin(3.0 * phase)
            + 0.05 * math.sin(4.0 * phase)
        )
        # Gentle envelope
        env = 1.0
        if u < 0.10:
            env = u / 0.10
        elif u > 0.65:
            env = max(0.0, (1.0 - u) / 0.35) ** 1.4
        out.append(s * env * 0.22)
    return out


def gen_chirp():
    dur = 0.20
    n = int(SAMPLE_RATE * dur)
    out = []
    phase = 0.0
    for i in range(n):
        t = i / SAMPLE_RATE
        u = t / dur
        # Cute feline trill "prrt!"
        f = 540.0 + 420.0 * (u ** 0.85) + 35.0 * math.sin(2.0 * math.pi * 28.0 * t)
        phase += 2.0 * math.pi * f / SAMPLE_RATE
        trill = 0.72 + 0.28 * math.sin(2.0 * math.pi * 28.0 * t)
        s = 0.65 * math.sin(phase) + 0.25 * math.sin(2.0 * phase) + 0.10 * math.sin(3.0 * phase)
        env = math.sin(u * math.pi) ** 0.7
        out.append(s * trill * env * 0.20)
    return out


def gen_purr():
    dur = 0.65
    n = int(SAMPLE_RATE * dur)
    out = []
    rng = random.Random(42)
    lp = 0.0
    for i in range(n):
        t = i / SAMPLE_RATE
        u = t / dur
        # 25 Hz cat purr pulsation + warm low harmonics
        mod = 0.5 + 0.5 * math.sin(2.0 * math.pi * 25.0 * t)
        carrier = (
            0.55 * math.sin(2.0 * math.pi * 52.0 * t)
            + 0.30 * math.sin(2.0 * math.pi * 78.0 * t)
            + 0.15 * math.sin(2.0 * math.pi * 104.0 * t)
        )
        noise = rng.uniform(-1.0, 1.0)
        lp = lp * 0.88 + noise * 0.12
        env = math.sin(u * math.pi) ** 0.6
        out.append((carrier * 0.75 + lp * 0.25) * (0.35 + 0.65 * mod) * env * 0.22)
    return out


def gen_munch():
    dur = 0.22
    n = int(SAMPLE_RATE * dur)
    out = []
    rng = random.Random(7)
    lp = 0.0
    for i in range(n):
        t = i / SAMPLE_RATE
        u = t / dur
        # Two tiny crisp bites
        b1 = math.exp(-((u - 0.22) / 0.09) ** 2)
        b2 = math.exp(-((u - 0.68) / 0.10) ** 2)
        env = max(b1, b2)
        noise = rng.uniform(-1.0, 1.0)
        lp = lp * 0.45 + noise * 0.55
        tone = math.sin(2.0 * math.pi * 420.0 * t) * 0.25
        out.append((lp * 0.75 + tone) * env * 0.18)
    return out


def emit_header(out_path, sounds):
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    with open(out_path, "w", encoding="utf-8") as f:
        f.write("#pragma once\n#include <cstdint>\n#include <cstddef>\n\n")
        for name, data in sounds.items():
            f.write(f"alignas(4) static const uint8_t SOUND_{name.upper()}[] = {{\n")
            for i in range(0, len(data), 16):
                chunk = ", ".join(f"0x{b:02x}" for b in data[i : i + 16])
                f.write(f"    {chunk},\n")
            f.write("};\n")
            f.write(f"static const size_t SOUND_{name.upper()}_LEN = {len(data)};\n\n")


if __name__ == "__main__":
    sounds = {
        "meow": make_wav_bytes(gen_meow()),
        "chirp": make_wav_bytes(gen_chirp()),
        "purr": make_wav_bytes(gen_purr()),
        "munch": make_wav_bytes(gen_munch()),
    }
    out_path = r"g:\sixpie\src\sounds_data.h"
    emit_header(out_path, sounds)
    total = sum(len(v) for v in sounds.values())
    print(f"Generated {out_path} ({total} bytes across {len(sounds)} sounds)")
