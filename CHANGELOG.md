# Changelog

## 1.2.3 - 2026-12-15

- Added level-matched original/processed monitoring and an intensity selector for both assistants.
- Automatic mastering now budgets peak headroom, compares energy per octave, and checks short-window contrast in the rendered preview. Reference matching adapts its smoothing and strength to differences between arrangements.
- Master Assist can suggest Clarity, Impact, Exciter or Vintage Tape on a factory rack. The preview includes the proposed insertion before Apply.
- Added 100–200% interface scaling with per-instance recall and scrolling in small host windows.
- All six factory stages can be removed and reinserted. Saved chains can be empty.
- Added a mastering style selector. Master Assist adapts compression thresholds to quieter bands and increases EQ correction on imbalanced material. Reference Match checks up to two refinements against the rendered spectrum.
- Applying a suggestion preserves removed and bypassed stages. Gain ramps smoothly when bypass is toggled.

## 1.2.2 - 2026-11-29

- Expanded the reorderable rack to 20 processors, including spectral processors, source balance, peak restoration, vintage processors and harmonic excitation.
- Added VST3 automation and state recall across the full rack. Gain now has an editor.
- Preserved the rack's latency in host bypass and added a smooth return to the processed signal. Reset clears processing histories.
- Added per-band frequency, Q and direction controls in Dynamic EQ, selectable detectors and wet mix in Multiband Comp, and additional Stereo Imager routing and delay controls.
- Improved Maximizer true-peak detection and made soft clipping adjustable. Exciter uses a stereo oversampling path optimized without changing its response in the tested settings.
- Improved vocal estimation in Master Rebalance. Stem EQ adjusts estimated vocal, bass, drum and other components independently.
- Master Assist and Reference Match now preview the actual rack. Added audio-driven capture, early analysis, asynchronous reference import, and tonal refinement against the complete output.
- Master Assist Automatic sets a loudness target using the detected style and a representative measure of program peaks. It measures program loudness after limiting, allowing more gain on mixes with isolated peaks while keeping the true-peak ceiling. Repeated peaks and naturally dynamic styles receive more conservative treatment.
- Transparent mastering uses a gentler tonal correction. Applied settings remain editable in their individual modules.
- Added automated tests for the module catalogue, all exposed parameters, state recall, host bypass and both assistant workflows.
- Updated the user manual and packaged the Linux x86-64 VST3 with a test report.
