"""Generate deterministic synthetic PCM fixtures and measure PCM16 WAV output."""
import argparse
import json
import math
import random
import struct
import wave
from pathlib import Path


def fixtures(output, rate, seconds):
    output.mkdir(parents=True, exist_ok=True)
    count = int(rate * seconds)
    if count < 1 or rate < 8000:
        raise ValueError("Use a positive duration and rate >= 8000")
    rng = random.Random(42)
    pink_rows = [rng.uniform(-1, 1) for _ in range(12)]
    signals = {name: [] for name in ("sine", "impulse", "sweep", "white", "pink", "silence")}
    ratio = min(20000, rate * 0.45) / 20
    for i in range(count):
        t = i / rate
        white = rng.uniform(-1, 1)
        # Voss-McCartney approximation: octave-spaced random holds.
        if i:
            row = (i & -i).bit_length() - 1
            if row < len(pink_rows):
                pink_rows[row] = rng.uniform(-1, 1)
        pink = (sum(pink_rows) + white) / (len(pink_rows) + 1)
        phase = 2 * math.pi * 20 * seconds * math.expm1(t / seconds * math.log(ratio)) / math.log(ratio)
        values = (0.5 * math.sin(2 * math.pi * 440 * t), 0.8 if i == 0 else 0,
                  0.5 * math.sin(phase), 0.5 * white, pink, 0)
        for samples, value in zip(signals.values(), values):
            samples.append(round(value * 32767))
    for name, samples in signals.items():
        with wave.open(str(output / f"{name}.wav"), "wb") as file:
            file.setparams((1, 2, rate, count, "NONE", "not compressed"))
            file.writeframes(struct.pack(f"<{count}h", *samples))


def analyze(path):
    with wave.open(str(path), "rb") as file:
        if file.getsampwidth() != 2:
            raise ValueError("Only signed PCM16 WAV is supported")
        channels, rate, frames = file.getnchannels(), file.getframerate(), file.getnframes()
        samples = struct.unpack(f"<{frames * channels}h", file.readframes(frames))
    metrics = []
    for channel in range(channels):
        values = samples[channel::channels]
        if not values:
            raise ValueError("Empty WAV")
        metrics.append({"channel": channel, "peak": max(map(abs, values)) / 32768,
                        "rms": math.sqrt(sum(v * v for v in values) / len(values)) / 32768,
                        "clipped_samples": sum(v in (-32768, 32767) for v in values),
                        "silent": not any(values)})
    return {"file": str(path), "sample_rate": rate, "frames": frames, "channels": metrics}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    generate = commands.add_parser("fixtures")
    generate.add_argument("output", type=Path)
    generate.add_argument("--rate", type=int, default=44100)
    generate.add_argument("--seconds", type=float, default=1)
    measure = commands.add_parser("analyze")
    measure.add_argument("path", type=Path)
    args = parser.parse_args()
    if args.command == "fixtures":
        fixtures(args.output, args.rate, args.seconds)
    else:
        print(json.dumps(analyze(args.path), indent=2))
