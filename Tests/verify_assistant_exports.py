"""Independently meter saved assistant renders and recall their states in a VST3 host."""

import argparse
import hashlib
import json
import re
import subprocess
from pathlib import Path

import numpy as np
import pedalboard
from pedalboard.io import AudioFile


def read_audio(path):
    with AudioFile(str(path)) as audio:
        return audio.read(audio.frames), int(audio.samplerate)


def meter(path):
    result = subprocess.run(["ffmpeg", "-hide_banner", "-nostats", "-i", str(path),
                             "-af", "ebur128=peak=true", "-f", "null", "-"],
                            stderr=subprocess.PIPE, check=True, text=True)
    summary = result.stderr.rsplit("Summary:", 1)[-1]
    return {"ffmpeg_lufs": float(re.search(r"\bI:\s+(-?[\d.]+) LUFS", summary)[1]),
            "ffmpeg_true_peak_dbtp": float(re.search(r"Peak:\s+(-?[\d.]+) dBFS", summary)[1])}


def band_profile(audio, rate, edges):
    length = round(0.32 * rate)
    fft_size = 1 << (length - 1).bit_length()
    window = np.hanning(length)
    power = np.zeros(fft_size // 2 + 1)
    for start in range(0, audio.shape[1] - length + 1, length // 4):
        frame = audio[:, start:start + length] * window
        power += np.sum(np.abs(np.fft.rfft(frame, n=fft_size)) ** 2, axis=0)
    hz = np.fft.rfftfreq(fft_size, 1 / rate)
    energies = [power[(hz >= low) & (hz < high)].sum() for low, high in zip(edges, edges[1:])]
    return 10 * np.log10(np.maximum(energies, 1e-20))


def reference_tonal_distance(source, rate, reference, ref_rate):
    """Use fixed bands selected from the premaster and tonal reference."""
    centres = np.array([30, 40, 60, 100, 180, 300, 500, 900, 1500, 2500,
                        4000, 6000, 10000, 15000, 20000], dtype=float)
    edges = np.r_[20, np.sqrt(centres[:-1] * centres[1:]), min(rate, ref_rate) / 2]
    dry, guide = band_profile(source, rate, edges), band_profile(reference, ref_rate, edges)
    used = (dry > dry.max() - 45) & (guide > guide.max() - 45) & (centres <= 0.45 * min(rate, ref_rate))
    if np.count_nonzero(used) < 2:
        raise ValueError("At least two shared active bands are required to compare tone")
    def distance(audio, sample_rate):
        return float(np.std((band_profile(audio, sample_rate, edges) - guide)[used]))
    return distance, centres[used].tolist()


def verify_recall(plugin, state_file, source, rate, target, latency, block):
    effect = pedalboard.load_plugin(str(plugin.resolve()))
    effect.raw_state = state_file.read_bytes()
    padded = np.pad(source, ((0, 0), (0, latency + block)))
    output = effect(padded, rate, buffer_size=block, reset=True)
    # The host may compensate part of the reported offset. Cross-correlate
    # the differentiated left channel, constrained to the actual rack latency.
    a, b = np.diff(output[0]).astype(np.float64), np.diff(target[0]).astype(np.float64)
    size = 1 << (len(a) + len(b) - 1).bit_length()
    correlation = np.fft.irfft(np.fft.rfft(a, size) * np.conj(np.fft.rfft(b, size)))
    lag = int(np.argmax(correlation[:latency + 1]))
    delta = output[:, lag:lag + target.shape[1]].astype(np.float64) - target
    return {"pedalboard_alignment_samples": lag,
            "recall_difference_peak_fs": float(np.max(np.abs(delta))),
            "recall_difference_rms_fs": float(np.sqrt(np.mean(delta ** 2)))}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("source", "reference", "folder", "plugin"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    source, rate = read_audio(args.source)
    reference, ref_rate = read_audio(args.reference)
    spec = json.loads((args.folder / "results.json").read_text())
    tonal_distance, bands = reference_tonal_distance(source, rate, reference, ref_rate)
    result = {"pedalboard": pedalboard.__version__,
              "ffmpeg": subprocess.check_output(["ffmpeg", "-version"], text=True).splitlines()[0],
              "input_sha256": hashlib.sha256(args.source.read_bytes()).hexdigest(),
              "reference_sha256": hashlib.sha256(args.reference.read_bytes()).hexdigest(),
              "input": meter(args.source), "reference": meter(args.reference),
              "tone": {"method": "RMS of centred band-energy error over mutually active bands",
                       "bands_hz": bands, "input_tone_error_db": tonal_distance(source, rate)}, "cases": {}}
    for case in spec["cases"]:
        name = case["id"]
        path = args.folder / (name + ".wav")
        audio, sample_rate = read_audio(path)
        if sample_rate != rate or audio.shape != source.shape:
            raise ValueError("Rendered sample rate or length differs from input")
        result["cases"][name] = {
            **meter(path),
            **verify_recall(args.plugin, args.folder / (name + ".state"), source, rate, audio,
                            case["latency_samples"], spec["block_frames"]),
            "tone_error_db": tonal_distance(audio, rate),
            "sha256": hashlib.sha256(path.read_bytes()).hexdigest()}
    (args.folder / "independent.json").write_text(json.dumps(result, indent=2, allow_nan=False) + "\n")


if __name__ == "__main__":
    main()
