"""Render one or more installed VST3 effects on the same deterministic mastering input.

Requires NumPy and Pedalboard. Optionally pass a WAV and one raw VST3 host state
per effect to measure matched chains on musical material. Timings include the
host's offline rendering call and buffer copies.
"""

import argparse
import hashlib
import json
import platform
import statistics
import time
from pathlib import Path

import numpy as np
import pedalboard
from pedalboard.io import AudioFile


def test_signal(rate):
    t = np.arange(4 * rate, dtype=np.float64) / rate
    rng = np.random.default_rng(42)
    beat = np.exp(-18 * np.remainder(t, 0.5))
    mid = (0.14 + 0.08 * beat) * np.sin(2 * np.pi * 97 * t)
    mid += 0.08 * np.sin(2 * np.pi * 997 * t) + 0.09 * beat * rng.normal(size=len(t))
    side = 0.045 * np.sin(2 * np.pi * 733 * t) + 0.025 * rng.normal(size=len(t))
    return np.asarray([mid + side, mid - side], dtype=np.float32)


def peak_16x(audio):
    # Interleave sinc reconstruction phases; one short FIR per phase and
    # channel. Include both ends with zero extension and the original samples.
    peak = np.max(np.abs(audio))
    taps = np.arange(-48, 49)
    for phase in range(1, 16):
        offset = taps - phase / 16
        kernel = np.sinc(offset) * np.kaiser(len(taps), 9)
        kernel /= np.sum(kernel)
        for channel in audio:
            peak = max(peak, np.max(np.abs(np.convolve(channel, kernel))))
    return peak


def db(gain):
    return 20 * np.log10(max(float(gain), 1e-12))


def measure(path, state, audio, rate, block, repeats, reset_each, synthetic):
    effect = pedalboard.load_plugin(str(path))
    if state is not None:
        effect.raw_state = state.read_bytes()
    state_hash = hashlib.sha256(effect.raw_state).hexdigest()
    durations = []
    for run in range(repeats + 3):
        start = time.perf_counter()
        output = effect(audio, rate, buffer_size=block, reset=reset_each)
        elapsed = time.perf_counter() - start
        if output.shape != audio.shape or not np.isfinite(output).all():
            raise RuntimeError(f"{path} returned an invalid render")
        if run < 3:
            # Some hosts publish their render graph from a separate message loop.
            time.sleep(0.05)
        else:
            if not np.any(output):
                raise RuntimeError(f"{path} returned silence in timed run {run - 2}")
            if synthetic:
                for start_sample in range(0, audio.shape[1], int(rate) // 4):
                    section = output[:, start_sample:start_sample + int(rate) // 4]
                    if np.max(np.abs(section)) < 1e-6:
                        raise RuntimeError(f"{path} dropped audio at sample {start_sample} in run {run - 2}")
            durations.append(elapsed)
    rms = np.sqrt(np.mean(np.float64(output) ** 2))
    if rms == 0:
        raise RuntimeError(f"{path} returned silence")
    return {
        "plugin": effect.name,
        "state_sha256": state_hash,
        "rms_dbfs": db(rms),
        "sample_peak_dbfs": db(np.max(np.abs(output))),
        "peak_16x_dbtp": db(peak_16x(output)),
        "median_render_ms": 1000 * statistics.median(durations),
        "runs_ms": [1000 * t for t in durations],
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("plugins", type=Path, nargs="+")
    parser.add_argument("--state", type=Path, action="append", help="raw host state, in plugin order")
    parser.add_argument("--audio", type=Path, help="mono or stereo WAV/FLAC at its native rate")
    parser.add_argument("--block", type=int, default=256)
    parser.add_argument("--reset-each", action="store_true", help="reset the processor for every render")
    parser.add_argument("--repeats", type=int, default=5)
    args = parser.parse_args()
    if args.block <= 0 or args.repeats <= 0:
        parser.error("block size and repeats must be positive")
    if args.state and len(args.state) != len(args.plugins):
        parser.error("supply one state per plugin or omit --state for factory settings")
    rate = 48000
    if args.audio:
        with AudioFile(str(args.audio)) as source:
            rate = source.samplerate
            if source.num_channels not in (1, 2) or source.frames == 0:
                parser.error("audio must contain nonempty mono or stereo data")
            audio = source.read(source.frames)
    else:
        audio = test_signal(rate)
    result = {
        "platform": platform.platform(),
        "pedalboard": pedalboard.__version__,
        "rate_hz": rate,
        "channels": audio.shape[0],
        "samples": audio.shape[1],
        "block": args.block,
        "reset_each": args.reset_each,
        "input_sha256": hashlib.sha256(np.ascontiguousarray(audio)).hexdigest(),
        "results": [
            measure(path.resolve(), state, audio, rate, args.block, args.repeats, args.reset_each, args.audio is None)
            for path, state in zip(args.plugins, args.state or [None] * len(args.plugins))
        ],
    }
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
