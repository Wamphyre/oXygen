# Linux x86-64 installation

oXygen 1.2.2 ships as a VST3 bundle for a 64-bit x86 Linux DAW. The release build was made on Ubuntu 24.04 LTS. The ELF binary requires glibc symbols through `GLIBC_2.38` and libstdc++ symbols through `GLIBCXX_3.4.32`. A typical Ubuntu 24.04 desktop supplies these runtimes. It also needs fontconfig, FreeType and the X11 desktop libraries used by the editor. A system with older runtimes can build from source against its own libraries.

## Install the bundle

1. Extract `oXygen-1.2.2-linux-x86_64.tar.gz`.
2. Copy the complete `oXygen.vst3` directory to the VST3 location scanned by your DAW, such as `~/.vst3`.
3. Rescan VST3 plugins in the DAW, then open **oXygen** on a mono or stereo track, bus or master.

```sh
tar -xzf oXygen-1.2.2-linux-x86_64.tar.gz
mkdir -p ~/.vst3
cp -R oXygen-1.2.2-linux-x86_64/oXygen.vst3 ~/.vst3/
```

When updating, close any open instances and replace the entire older bundle. Reopen the project to load its saved rack and parameters. The plugin ID is unchanged.

## Check a download

Keep `SHA256SUMS` beside the release archives. Verify the downloads before extraction.

```sh
sha256sum --ignore-missing -c SHA256SUMS
```

If a plugin scan fails, check that the `Contents/x86_64-linux/oXygen.so` file is present within the bundle. Use `ldd` on that file to identify shared libraries that the desktop is missing.
