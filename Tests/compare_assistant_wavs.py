"""Compare aligned WAV exports from mastering assistants against a common reference."""

import argparse
import hashlib
import json
from pathlib import Path

import numpy as np

from verify_assistant_exports import meter, read_audio, reference_tonal_distance


def compare(source_file, reference_file, exports):
    source, rate = read_audio(source_file)
    reference, reference_rate = read_audio(reference_file)
    if not np.isfinite(source).all() or not np.isfinite(reference).all():
        raise ValueError("Premaster and reference must contain finite samples")
    distance, bands = reference_tonal_distance(source, rate, reference, reference_rate)
    result = {
        "source_sha256": hashlib.sha256(source_file.read_bytes()).hexdigest(),
        "reference_sha256": hashlib.sha256(reference_file.read_bytes()).hexdigest(),
        "rate_hz": rate,
        "frames": source.shape[1],
        "bands_hz": bands,
        "premaster": {**meter(source_file), "tone_error_db": distance(source, rate)},
        "reference": meter(reference_file),
        "exports": {},
    }
    for label, path in exports:
        if label in result["exports"]:
            raise ValueError(f"Duplicate label: {label}")
        audio, audio_rate = read_audio(path)
        if audio_rate != rate or audio.shape != source.shape:
            raise ValueError(f"{label} differs from the premaster's sample rate, duration or channel count")
        if not np.isfinite(audio).all() or not np.any(audio):
            raise ValueError(f"{label} is silent or contains non-finite samples")
        result["exports"][label] = {
            **meter(path),
            "tone_error_db": distance(audio, rate),
            "sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
        }
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("premaster", type=Path)
    parser.add_argument("reference", type=Path)
    parser.add_argument("--export", action="append", nargs=2, metavar=("LABEL", "WAV"), required=True)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    result = compare(args.premaster, args.reference, [(label, Path(wav)) for label, wav in args.export])
    data = json.dumps(result, indent=2, allow_nan=False) + "\n"
    if args.output:
        args.output.write_text(data, encoding="utf-8")
    else:
        print(data, end="")


if __name__ == "__main__":
    main()
