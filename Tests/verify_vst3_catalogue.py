"""Exercise all oXygen VST3 controls and isolate each DSP stage through a host."""

import argparse
import json
from pathlib import Path

import numpy as np
import pedalboard

RATE = 48000


def fixture(flatten, voiced_bass=False):
    t = np.arange(5 * RATE) / RATE
    phase = 2 * np.pi * t
    bass = 0.31 * np.sin(55 * phase) + 0.15 * np.sin(97 * phase)
    pulse = np.mod(t, 0.397)
    env = 0.4 + 0.6 * np.exp(-pulse * 13)
    body = 0.17 * np.sin(443 * phase) + 0.14 * np.sin(997 * phase) + 0.10 * np.sin(2861 * phase)
    tick = np.random.Generator(np.random.PCG64(121220)).normal(size=t.size)
    attack = np.exp(-pulse * 180) * (0.12 * tick + 0.3 * np.cos(112 * phase))
    high = 0.075 * np.sin(7311 * phase) + 0.045 * np.sin(12011 * phase)
    stereo = np.array([env * (bass + body + high) + attack,
                       env * (0.86 * bass + 0.95 * body - high) + 0.83 * attack])
    if voiced_bass:
        pitch = 116 + 12 * np.sin(2.9 * phase) + 4 * np.sin(5.3 * phase)
        glottal_phase = np.cumsum(2 * np.pi * pitch / RATE)
        vowel = np.zeros_like(t)
        for harmonic in range(1, 48):
            hz = harmonic * pitch
            weight = (0.08 + np.exp(-((hz - 680) / 150) ** 2)
                      + 0.65 * np.exp(-((hz - 1210) / 170) ** 2)
                      + 0.5 * np.exp(-((hz - 2440) / 230) ** 2))
            vowel += weight * np.sin(harmonic * glottal_phase) / np.sqrt(harmonic)
        vowel *= np.clip(7 * np.sin(1.7 * phase), 0, 1)
        strong_bass = (0.35 + 0.65 * np.exp(-pulse * 4)) * np.sin(61 * phase)
        stereo = 0.2 * stereo + 0.5 * vowel + 0.85 * strong_bass
    if flatten:
        stereo = np.clip(stereo, -0.23, 0.23)
    fade = np.clip(np.minimum(t / 0.02, (4.7 - t) / 0.04), 0, 1)
    return np.asarray(stereo * (0.89125 / np.max(np.abs(stereo))) * fade, dtype=np.float32)


CORE = ["Graphic EQ", "Dynamic EQ", "Multiband Comp", "Stereo Imager", "Gain", "Maximizer"]
SETTINGS = {
    "Graphic EQ": {"graphic_eq_100hz": 5.0},
    "Dynamic EQ": {"dynamic_eq_low_threshold": -35.0, "dynamic_eq_low_range": 7.0},
    "Multiband Comp": {"multiband_comp_low_threshold": -32.0, "multiband_comp_low_ratio": 4.0},
    "Stereo Imager": {"stereo_imager_low_mid_width": 1.4, "stereo_imager_stereoize_amount": 34.0},
    "Gain": {"gain_gain": 0.5},
    "Maximizer": {"maximizer_threshold": -6.0, "maximizer_ceiling": -1.0},
    "Stem EQ": {"stem_eq_other_trim_db": 6.0},
    "Unlimiter": {"unlimiter_threshold_db": -7.0, "unlimiter_amount": 95.0},
    "Bass Control": {"bass_control_peak_threshold_dbfs": -18.0},
    "Clarity": {"clarity_amount": 70.0},
    "Impact": {"impact_low_amount": 70.0},
    "Low End Focus": {"low_end_focus_contrast": 70.0},
    "Spectral Shaper": {"spectral_shaper_amount": 80.0},
    "Stabilizer": {"stabilizer_amount": 75.0},
    "Vintage Compressor": {"vintage_compressor_threshold_db": -22.0, "vintage_compressor_ratio": 4.0},
    "Vintage EQ": {"vintage_eq_low_boost": 6.0},
    "Vintage Limiter": {"vintage_limiter_threshold_db": -7.0, "vintage_limiter_ceiling_db": -1.0},
    "Vintage Tape": {"vintage_tape_input_drive_db": 6.0},
    "Exciter": {"exciter_band_1_amount": 8.0},
    "Master Rebalance": {"master_rebalance_gain_db": 6.0},
}


def bypass_key(name):
    return name.lower().replace(" ", "_") + "_bypass"


def new_plugin(path, states, name=None):
    plugin = pedalboard.load_plugin(str(path.resolve()))
    if name and name not in CORE:
        plugin.raw_state = (states / (name + ".state")).read_bytes()
    for stage in CORE:
        setattr(plugin, bypass_key(stage), name != stage)
    if name and name not in CORE:
        setattr(plugin, bypass_key(name), False)
    return plugin


def control_sweep(path, states):
    plugin = new_plugin(path, states)
    expected = {}
    samples_checked = 0
    for index, (name, control) in enumerate(plugin.parameters.items()):
        for value in (0.0, 1.0):
            control.raw_value = value
            if abs(control.raw_value - value) > 1e-5:
                raise RuntimeError(f"VST3 endpoint mismatch: {name}")
            samples_checked += 1
        control.raw_value = 0.19 + 0.15 * (index % 5)
        expected[name] = str(getattr(plugin, name))
    # A controller may cache an unsnapped raw write. Compare the selected
    # values after the processor snaps them to their supported steps.
    plugin.bypass = True
    expected["bypass"] = str(plugin.bypass)
    fresh = new_plugin(path, states)
    fresh.raw_state = plugin.raw_state
    if expected.keys() != fresh.parameters.keys():
        raise RuntimeError("VST3 parameter registration changed on reload")
    for name, value in expected.items():
        if str(getattr(fresh, name)) != value:
            raise RuntimeError(f"VST3 state value differs on reload: {name}")
    return {"controls": len(expected), "endpoints": samples_checked}


def render(plugin, audio, block):
    # Leave delay compensation to the test. Pedalboard can trim a different
    # prefix on reset, depending on how much latency it has already observed.
    output = plugin(audio, RATE, buffer_size=block, reset=False)
    if output.shape != audio.shape or not np.isfinite(output).all():
        raise RuntimeError("Unexpected VST3 output shape or non-finite values")
    return output


def bypass_alignment(path, states, block):
    input_audio = np.zeros((2, 16000), np.float32)
    input_audio[:, 512] = (0.25, -0.5)
    delays = {}
    for name in (None, "Stem EQ", "Exciter", "Master Rebalance", "Unlimiter"):
        rack = new_plugin(path, states, name)
        if name:
            setattr(rack, bypass_key(name), True)
        stage_bypass = render(rack, input_audio, block)
        rack.bypass = True
        global_bypass = render(rack, input_audio, block)
        if not np.array_equal(stage_bypass, global_bypass):
            raise RuntimeError(f"Global and stage bypass differ for {name or 'core rack'}")
        index = np.argmax(np.abs(global_bypass[0]))
        if global_bypass[0, index] != 0.25 or np.count_nonzero(global_bypass[0]) != 1:
            raise RuntimeError("Global bypass changed the impulse")
        delays[name or "core rack"] = int(index - 512)
    return delays


def stages(path, states, block):
    active_params = SETTINGS.keys() - set(CORE)
    exported_params = {file.stem for file in states.glob("*.state")}
    if active_params != exported_params:
        raise RuntimeError("Host test and module-state catalogue differ")
    premaster = fixture(False, True)
    hard_limited = fixture(True, False)
    rows = {}
    for name, settings in SETTINGS.items():
        input_audio = hard_limited if name == "Unlimiter" else premaster
        effect = new_plugin(path, states, name)
        for parameter, value in settings.items():
            setattr(effect, parameter, value)
        effect.bypass = True
        dry = render(effect, input_audio, block)
        effect.bypass = False
        wet = render(effect, input_audio, block)
        # Exclude the startup and flush so both outputs represent the same time span.
        delta = wet[:, RATE:-RATE].astype(np.float64) - dry[:, RATE:-RATE]
        delta_rms = float(np.sqrt(np.mean(delta ** 2)))
        if delta_rms < 1e-6:
            raise RuntimeError(f"Active stage has no DSP response: {name}")
        rows[name] = {"difference_rms_fs": delta_rms, "wet_peak_fs": float(np.max(np.abs(wet)))}
    return rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("vst3", type=Path)
    parser.add_argument("states", type=Path)
    parser.add_argument("--block", type=int, default=256)
    args = parser.parse_args()
    result = {"block": args.block, "rate": RATE,
              "host_controls": control_sweep(args.vst3, args.states),
              "bypass_offsets": bypass_alignment(args.vst3, args.states, args.block),
              "modules": stages(args.vst3, args.states, args.block)}
    print(json.dumps(result, indent=2, allow_nan=False))


if __name__ == "__main__":
    main()
