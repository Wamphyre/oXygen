# Linux x86-64 installation

oXygen 1.2.3 ships as a VST3 bundle for a 64-bit x86 Linux DAW. This build was compiled on Ubuntu 26.04.1 LTS and linked against the Ubuntu 24.04 math library. The VST3 factory was loaded with both sets of runtime libraries. The binary requires symbols through `GLIBC_2.38` and `GLIBCXX_3.4.32`. It needs fontconfig, FreeType and the X11 desktop libraries used by the editor. A system with older runtimes can build from source against its own libraries.

## Install the bundle

1. Extract `oXygen-1.2.3-linux-x86_64.zip`.
2. Copy the complete `oXygen.vst3` directory to the VST3 location scanned by your DAW, such as `~/.vst3`.
3. Rescan VST3 plugins in the DAW, then open **oXygen** on a mono or stereo track, bus or master.

```sh
unzip oXygen-1.2.3-linux-x86_64.zip
mkdir -p ~/.vst3
cp -R oXygen.vst3 ~/.vst3/
```

When updating, close any open instances and replace the entire older bundle. Reopen the project to load its saved rack and parameters. The plugin ID is unchanged.

## Check a download

Compare the download's SHA-256 digest with the value published for the release.

```sh
sha256sum oXygen-1.2.3-linux-x86_64.zip
```

If a plugin scan fails, check that the `Contents/x86_64-linux/oXygen.so` file is present within the bundle. Use `ldd` on that file to identify shared libraries that the desktop is missing.
