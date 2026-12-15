# oXygen User Manual

Version 1.2.3 · VST3 mastering plugin

## Install on Linux

1. Extract the Linux release archive. Copy the complete `oXygen.vst3` bundle to your DAW's VST3 search location. A common per-user path is `~/.vst3`.
2. Rescan VST3 plugins in the DAW. Insert **oXygen** on a mono or stereo track, mix bus or master bus.
3. To update an installation, close active instances and replace the complete bundle. Reopen the project so the DAW can restore its rack state.

The release archive lists the binary's Linux compatibility and contains the test report. Use a DAW that supports VST3 and plugin delay compensation.

Choose **UI 100%** in the header to scale the interface from 100% to 200% in steps of 25%. Each plugin instance recalls its own scale.

## Start with the rack

**Graphic EQ → Dynamic EQ → Multiband Comp → Stereo Imager → Gain → Maximizer**

This is the factory order. It starts with broad tone correction and ends with output-level finishing. Use the input/output meters to monitor signal level. The spectrum overlays **Original** and **Processed** for a visual check of tonal changes.

| Rack control | Action |
| --- | --- |
| Add processor | Add any missing processor. Each stage can appear once. |
| Up / down arrows | Move the stage within the chain. Order affects signal flow and the result. |
| B | Bypass or activate the stage while preserving its timing in the current rack. |
| Chevron | Collapse or expand controls. |
| Remove | Remove any stage. An empty rack passes the signal through. The DAW receives any change in total latency. |

The DAW saves inserted stages, order, controls and bypass states with the project. The rack also exposes parameters for VST3 automation. Gain is available in the rack as a dedicated trim stage.

---

# Assisted mastering

Both assistants offer **Tone, dynamics and stereo intensity** from 0% to 150%. At 0% the suggested EQ is flat, compression ratios are 1:1 and stereo widths are neutral. Output gain and peak protection remain active.

Use the menu beside **Add processor** to compare **A** (original) and **B** (processed) at matched levels. Let the level estimate settle for a few seconds. Switch **A/B off** before recording or exporting in real time. Offline rendering ignores the monitor when the host signals offline mode.

## Master Assist

1. Select **MASTER ASSIST**. Set **Target loudness** to Automatic or choose a value in LUFS. Select Automatic, Transparent, Warm, Punchy, Wide or Aggressive for the mastering style.
2. Play a representative passage through the plugin. The capture indicator follows incoming audio and the listening pass can hold up to 60 seconds.
3. Choose **Analyze now** once enough audio is available, or let the capture fill. oXygen analyzes and renders a preview on a worker thread.
4. Review the target, preview LUFS and true peak. Choose **Apply** to write the suggested controls or **Cancel** to exit before applying.

The assistant adjusts enabled factory stages. With the full factory rack in its original order, it can also propose Clarity, Exciter, Impact or Vintage Tape. Review the proposed addition before applying or select **Keep current chain** before analysis. The preview measures their actual order and bypass states together with active inserts. A stale preview is rejected if the rack or its settings change before Apply.

## Reference Match

1. Select **REFERENCE** and choose a WAV or FLAC master. Import runs in the background and selects an excerpt of up to 60 seconds.
2. Play your own premaster through the plugin. Set **Reference EQ amount** and **Additional EQ smoothing (octaves)** in the listening dialog.
3. Select **Analyze now**, review the preview and choose **Apply** if you want to use the suggested settings.

**EQ amount** scales the tonal correction. At 0% the suggested Graphic EQ curve is flat, while the assistant can still propose changes to other mastering stages. **Frequency smoothing** favors broad tonal moves. At zero, automatic smoothing can still reduce narrow corrections when the arrangements differ. Compare references and results at matched playback levels when judging tone.

## Read the preview

**LUFS** describes integrated program loudness. **dBTP** estimates the peak between samples. A peak ceiling and the available reduction budget can limit the loudness the rack can reach. A bypassed or reordered finishing stage also affects the preview. After Apply, listen to more than the captured passage and check the final export in your DAW.

---

# Factory processors

## Graphic EQ

Use the fifteen fixed bands for broad tonal moves. The band centers run from 30 Hz to 20 kHz, with ±12 dB of gain per band. Start with small adjustments and listen to neighboring bands together. Filters above the usable bandwidth are bounded by the sample rate.

## Dynamic EQ

Each band has frequency, Q, threshold, direction and range controls. **Cut** or **Boost** determines the direction of the response, while Range bounds how far it can move. **Proportional** gradually applies the range as the detected level rises. **Classic** retains the earlier response for matching existing sessions.

## Multiband Comp

The three crossovers split the signal into four bands. Choose **Hybrid**, **Peak** or **RMS** detection. Set threshold, ratio, attack, release, knee, wet mix and makeup gain per band. Use Wet Mix for parallel compression. Check that reduction and makeup are balanced across the crossovers.

## Stereo Imager

Adjust stereo width per band with **Protected** or **Direct M/S**. **Broadband M/S** adjusts the full stereo signal. Width 0 removes side energy, 1 is unity and 2 requests additional width. **Stereoize Amount** and **Stereoize Delay** control the delayed difference signal. Check stereo changes in mono, especially when widening bass or centered material.

## Gain and Maximizer

**Gain** is a linear trim from 0 to 2. A value of 1 passes unity gain. Use it to adjust the level feeding the next stage.

**Maximizer Threshold** sets the amount of drive into the limiter. **Ceiling** sets its output target. **Release** sets the time scale of its recovery. Select **Transparent**, **Loud** or **Safe** in the header. **Soft Clip** blends an optional saturation stage into the limiting process. A stage placed after Maximizer can change final output peaks.

---

# Optional tone and dynamics

| Processor | Controls and use |
| --- | --- |
| Bass Control | **Balance** adjusts overall low-end weight. **Punch** and **Sustain** affect the low-end envelope. **Peak Threshold** and **Peak Character** shape its peak reduction. |
| Clarity | Set **Amount**, an analysis region and **Spectral Tilt**. Set **Attack** and **Release** to control how quickly the processing follows spectral changes. |
| Impact | Set a positive or negative amount for each of four bands to accentuate or soften transient contrast. **Envelope** controls its timing, and three crossovers define the bands. |
| Low End Focus | Set the low-frequency region with **Region Low** and **Region High**. Adjust **Contrast**, **Region Gain** and **Punchy** or **Smooth** character. |
| Spectral Shaper | Use **Amount**, **Intensity**, **Spectral Tilt**, **Attack** and **Release** to reduce spectral excess in a selected range. |
| Stabilizer | Set **Amount**, **Speed**, frequency smoothing and low/mid/high strengths. Choose **Shape** or **Cut** and a **Balanced**, **Warm** or **Bright** tonal target. |

## Exciter

Choose **Full band** for a single character or **Four bands** for independent settings at the three crossovers. Set **Amount** and **Wet Mix** for each active band. Available modes are **Analog**, **Retro**, **Tape**, **Tube**, **Warm**, **Triode** and **Dual Triode**. The post shelf lets you attenuate the top end of the excitation.

The exciter uses 4× FIR oversampling. Match playback level when comparing different drive or mix settings. For a subtle change, keep the mix low and increase Amount until the harmonic texture becomes apparent.

---

# Source balance and vintage processors

## Stem EQ, Master Rebalance and Unlimiter

**Stem EQ** estimates vocal, bass, drums and other components in the mix. Each estimate has Solo, Trim, low and high shelves, and a bell with frequency, Q and gain controls. Use Solo to hear the estimate before applying EQ. Results depend on how clearly the sources are separated in the recording.

**Master Rebalance** applies one gain adjustment to the estimated **Vocal**, **Bass** or **Drums** source. Set **Source gain** between −9 and +9 dB. Small changes help limit audible spill into other instruments.

**Unlimiter** estimates missing peaks in flattened or clipped material. Set **Threshold** near the affected peaks, raise **Amount**, and use input and output gains to set its operating level and final level. Check that transient recovery leaves enough output headroom.

## Vintage rack

| Processor | Controls and use |
| --- | --- |
| Vintage Compressor | Choose **Sharp**, **Balanced** or **Smooth**. Adjust threshold, ratio, attack, release and output gain. **Auto Gain** and the detector high-pass, bell and shelf controls let you shape how compression responds. |
| Vintage EQ | Boost or cut the lows independently. Use the low-mid, mid and high-mid bands for broad balance changes, and high boost, high cut and high boost Q to shape the top end. |
| Vintage Limiter | Use **Threshold**, **Ceiling**, **Mode** and **Character** for sample-peak control and dynamic color. Use Maximizer later when you need true-peak finishing. |
| Vintage Tape | Set **Input Drive** and tape **Speed**. Shape the saturation with **Bias**, **Even Harmonics**, **Low Emphasis** and **High Emphasis**. |

---

# Session notes and troubleshooting

## Timing and manual checks

The DAW receives the accumulated latency of the current rack. At 48 kHz the factory rack reports **301 samples**. Stem EQ and Master Rebalance add **2,048 samples each**. Exciter adds **61 samples** and Unlimiter adds **96 samples**. Rates and insert choices can change the total. Bypass preserves alignment and removing a stage updates the reported latency.

Use meter readings and level-matched listening together. Compare the final chain in stereo and mono, and check quiet passages, loud passages and transitions across the full program. If the rack changes during assistant analysis, capture a new preview. Measurements in the Apply dialog describe the captured excerpt.

| Symptom | Check |
| --- | --- |
| The DAW does not list oXygen | Verify the full bundle location, plugin format and processor architecture. Rescan VST3 locations. |
| The Linux bundle fails to load | Check the Linux compatibility notes in the release archive and the required shared libraries. |
| The listening indicator does not advance | Start playback on a route that feeds oXygen. Check the input meter and track or bus routing. |
| The reference does not import | Use a readable WAV or FLAC. Choose a file sampled at 16 kHz or higher. |
| The preview falls below its loudness target | Review final peak headroom, the limiter position and which stages are bypassed. |
| Peaks rise after limiting | Inspect post-limiter EQ, gain or source adjustment. Measure the output after the entire rack. |

## Release documentation

The archive includes release notes, compatibility details and a Linux validation report. More information and source code are available in the oXygen project repository.

Project homepage: https://github.com/Wamphyre/oXygen
