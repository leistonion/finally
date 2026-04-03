# CleanVoice: Build and Test on Windows (VST3)

## 1) Build the plugin (Visual Studio 2022)

### Option A: one-command script

From a Developer Command Prompt for VS 2022:

```bat
scripts\build_windows_vst3.bat Debug
scripts\build_windows_vst3.bat Release
```

### Option B: manual CMake + Visual Studio

```bat
cmake -S . -B build-win -G "Visual Studio 17 2022"
cmake --build build-win --config Debug --target CleanVoice
cmake --build build-win --config Release --target CleanVoice
```

Open `build-win\CleanVoice.sln` in Visual Studio and select **Debug** or **Release** in the configuration dropdown before building.

## 2) Install the .vst3

The JUCE target emits:

- `build-win\CleanVoice_artefacts\Debug\VST3\CleanVoice.vst3`
- `build-win\CleanVoice_artefacts\Release\VST3\CleanVoice.vst3`

Copy the built bundle to:

- `C:\Program Files\Common Files\VST3\CleanVoice.vst3`

(Administrator privileges may be required.)

## 3) Test with JUCE AudioPluginHost

1. Launch **AudioPluginHost**.
2. Rescan plugins and load `CleanVoice`.
3. In the graph view, connect:
   - Audio input node -> CleanVoice input
   - CleanVoice output -> Audio output node
4. Move **Reverb**, **Noise**, and **FineTune** controls and confirm signal path and parameter response.

## 4) Validate plugin conformance (Steinberg validator)

From the VST3 SDK tools, run:

```bat
validator.exe "C:\Program Files\Common Files\VST3\CleanVoice.vst3"
```

If validator reports warnings/errors, iterate on code fixes (API mismatches, missing includes, category flags, bus layout issues, etc.) and rebuild.

## 5) Verbose logging / parameter list confirmation

At plugin startup (`prepareToPlay()`), CleanVoice logs available APVTS parameters via `juce::Logger`, including IDs and current normalized values, to make host integration checks easier.
