# oXygen Mastering Suite

oXygen is an open-source mastering plugin built with C++20 and JUCE. The VST3 combines a reorderable processing rack, input and output spectrum analysis, and two workflows that suggest mastering settings from the audio in your DAW.

**Version 1.2.3** · **VST3** · **BSD 3-Clause**

![oXygen logo](assets/oxygen_logo.svg)

## Install on Linux

Extract the release archive and copy the complete `oXygen.vst3` directory to your DAW's VST3 folder. A typical per-user location is `~/.vst3`.

```sh
mkdir -p ~/.vst3
cp -R oXygen.vst3 ~/.vst3/
```

Rescan plugins in the DAW and insert **oXygen** on a mono or stereo track, bus or master. Close active plugin instances before replacing an existing bundle. [Linux compatibility](docs/linux-install.md)

## Interface scale

Select **UI 100%** in the header to choose 100%, 125%, 150%, 175% or 200%. The setting is saved per plugin instance. The editor requests a matching window size and provides scrollbars when the display or host limits the available space.

## Processing rack

The factory order is **Graphic EQ → Dynamic EQ → Multiband Comp → Stereo Imager → Gain → Maximizer**. Use **Add processor** for any missing stage. Each processor can appear once. The arrows reorder stages, **B** bypasses an individual stage, the chevron collapses its editor, and **Remove** takes any stage out of the chain. An empty rack passes audio through with zero latency. Removing Maximizer also removes its peak protection. The DAW saves the order, controls and bypass states with the project.

- **Tone and dynamics.** Graphic EQ, Dynamic EQ, Multiband Comp, Bass Control, Clarity, Impact, Low End Focus, Spectral Shaper and Stabilizer.
- **Stereo and source control.** Stereo Imager, Stem EQ and Master Rebalance.
- **Color and finishing.** Gain, Exciter, Vintage Compressor, Vintage EQ, Vintage Limiter, Vintage Tape, Unlimiter and Maximizer.

Per-module bypass and the global VST3 bypass preserve the latency of the current rack. Removing a latency-bearing insert changes the latency reported to the DAW. [Optional processor guide](docs/optional-processors.md)

## Assisted mastering

- **Master Assist** analyzes the signal feeding the plugin. Automatic selects a loudness target from the program's dynamics and detected style. You can also select a target in LUFS and a mastering style (Transparent, Warm, Punchy, Wide or Aggressive). Play a representative passage and select **Analyze now** to see the measured rack preview. After Apply, adjust any suggested setting directly in its module.
- **Reference** imports a WAV or FLAC on a worker thread. Play your mix, set the reference EQ amount and optional frequency smoothing, then analyze and review the proposal. The assistant compares tone without treating a difference in overall volume as EQ.
- The preview includes inserted modules, their order and bypass states. Apply adjusts only enabled factory stages still in the rack. Keep Graphic EQ for tonal matching and Maximizer last for final peak control. The achievable loudness depends on the available gain and peak-reduction budget. If the rack changes after analysis, run a new preview before applying.

### Dynamics and intensity

Both assistants offer **Tone, dynamics and stereo intensity** from 0% to 150% in 25-point steps. At 0% the suggested EQ, compression ratios and width are neutral. Output calibration and peak protection remain active. Use the original signal in A/B for a completely dry comparison.

Automatic loudness leaves headroom for peaks. The assistant checks the contrast between loud and quiet passages in the capture and can soften a proposal. A quiet result may be intentional. Check your loudest section before export, especially when the capture covers only part of the track.

With all six factory stages active in their original order, Master Assist can propose one additional processor before Gain. The confirmation shows its name. **Keep current chain** disables insertion. Existing custom chains keep their stages. The profile is an estimate based on spectrum, crest factor and stereo information.

### Level-matched monitoring

Select **A** (original) or **B** (processed) beside the module picker. Allow a few seconds of music for the K-weighted level comparison to settle. The louder path is attenuated and the original is delayed to match rack latency. **A/B off** restores normal output. The comparison resets when the editor closes and is ignored when the host signals offline rendering. Switch it off before recording or bouncing in real time.

## Documentation and changes

- [User manual 1.2.3](docs/user-manual.md) · [Previous PDF manual 1.2.2](user_manual.pdf)
- [Release notes](CHANGELOG.md)
- [Original 1.2.2 release test report (PDF)](output/pdf/test-report-1.2.2.pdf)
- [Original Linux build validation and test commands](docs/validacion-oxygen.md)
- [Optional processors](docs/optional-processors.md)

## Build from source

Use CMake 3.22 or newer, a C++20 compiler and Git. CMake uses a local `JUCE/` checkout when present and fetches JUCE 8.0.9 otherwise. Linux builds need the ALSA, FreeType, fontconfig, OpenGL and X11 development libraries, including Xext, Xinerama, Xrandr and Xcursor. For macOS use the Xcode command-line tools. For Windows use Visual Studio 2022 with MSVC and the desktop C++ workload.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

The VST3 bundle is copied to `releases/oXygen.vst3`. The `build.sh` helper also builds on Linux and macOS. CPU-specific build options are opt-in with `OXYGEN_ENABLE_NATIVE_OPTIMIZATIONS`. The release in this repository is for Linux x86-64.

## Tests

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo -DOXYGEN_BUILD_TESTS=ON
cmake --build build --config RelWithDebInfo
ctest --test-dir build -C RelWithDebInfo --output-on-failure
```

The editor workflow test needs X11 on Linux. Run the test suite in a desktop session or on an appropriately configured virtual display.

## License

See [LICENSE](LICENSE) for the oXygen source and [third-party notices](THIRD_PARTY_NOTICES.md) for the linked framework and SDK.
