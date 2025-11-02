# DayflowWin Prototype (Windows 10+)

This directory contains a minimal **Windows-native** prototype of the Dayflow recorder. It mirrors the macOS recorder's 1 FPS capture cadence and folder layout so you can plug it into the existing AI summarisation scripts while you work toward feature parity.

## Features

- Captures the primary display at **1 frame per second**.
- Stores 15-second segments under `%LOCALAPPDATA%/DayflowWin/YYYY-MM-DD/HHMMSS/`.
- Automatically cleans up recordings older than **3 days**.
- Built with **CMake** and standard C++17 so it compiles with Visual Studio 2022 or the MSVC Build Tools.

## Building

```powershell
cd windows
cmake -S . -B build
cmake --build build --config Release
```

> ℹ️  The prototype links against **GDI+** for capture. If you plan to switch to the Desktop Duplication API or Media Foundation, uncomment the extra libraries in `CMakeLists.txt` and add the appropriate implementation.

## Running

After building, run the recorder from a regular command prompt or PowerShell:

```powershell
# From the `windows` directory
./build/Release/dayflow_recorder.exe
```

The recorder stays in an infinite loop. Press **Ctrl+C** to stop it.

## Next steps

- Replace the GDI+ capture routine with **Desktop Duplication API** (DXGI) for GPU-efficient capture.
- Add **WASAPI loopback** audio capture and mux frames/audio into MP4 segments with **Media Foundation**.
- Feed generated segments into the existing Gemini or local summariser scripts to create the timeline UI.
