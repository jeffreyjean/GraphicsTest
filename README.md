# GraphicsTest

Windows GPU test application that exercises **Direct3D 12**, **Direct3D 11**, **OpenCL** and
**OpenGL** on Intel, NVIDIA (x64) and Qualcomm (ARM64) GPUs. A run **passes when there is no crash
and no TDR** (GPU timeout / device removed).

## UI

- **Test drop-down + Run / Stop** – run one API test or all tests (each test runs for 30 seconds).
- **Render area** – live rendering from the running test.
- **Log panel** – the same lines written to the log file.
- **System information panel (right)** – Windows version and build, architecture, system model / BIOS,
  CPU, memory, every GPU adapter (vendor, device ID, driver version, memory), the adapter the D3D
  tests use, HW GPU scheduling, TdrDelay, displays, OpenCL devices, and the OpenGL renderer.

## Command line

```powershell
GraphicsTest.exe                       # open the UI
GraphicsTest.exe -Stress               # run all tests once, then exit
GraphicsTest.exe -Stress -Loop 10      # repeat all tests for 10 minutes in total, then exit
```

The app is a GUI app; to wait for it and read the exit code from PowerShell:

```powershell
$p = Start-Process .\GraphicsTest.exe -ArgumentList '-Stress','-Loop','10' -Wait -PassThru
$p.ExitCode
```

| Exit code | Meaning |
|---|---|
| 0 | Pass (skipped tests allowed) |
| 1 | Fail – crash, TDR, or API error |
| 2 | Invalid arguments |
| 3 | Stopped by user |

## Pass / fail rules

| Check | How it is detected |
|---|---|
| Crash in a test | SEH guard around each test → minidump `GraphicsTest_crash_*.dmp`, result FAIL, run stops |
| Crash on another thread | Unhandled-exception filter → minidump + FAIL row before the process exits |
| TDR (D3D) | `DXGI_ERROR_DEVICE_REMOVED/HUNG/RESET`, `GetDeviceRemovedReason`, GPU not idle within 10 s |
| TDR (any API) | System event log: `Display` event **4101** logged during the test (and once more after the run) |
| OpenGL not on GPU | Renderer is `GDI Generic` / non-accelerated pixel format → FAIL |
| OpenCL results | Every pass also runs a compute kernel verified against a CPU reference |
| No OpenCL runtime | SKIP (does not fail the run) |

On hybrid laptops the app requests the high-performance GPU (DXGI GPU preference, plus
`NvOptimusEnablement` / `AmdPowerXpressRequestHighPerformance` exports for OpenGL).

## Output

Written to `Logs\` next to the exe (falls back to `%TEMP%\GraphicsTest\Logs` if not writable):

- `GraphicsTest_<timestamp>.log` – system information and full run log.
- `GraphicsTest_<timestamp>_results.csv` – `Timestamp,Iteration,Test,Result,DurationSec,Work,Details`.
- `GraphicsTest_crash_<timestamp>.dmp` – only when a crash occurs.

## Build

Prebuilt Release executables (static CRT, `/MT` – no Visual C++ redistributable needed) are in
`release\x64\GraphicsTest.exe` (Intel / NVIDIA / AMD) and `release\arm64\GraphicsTest.exe` (Qualcomm).

Requires Visual Studio 2022+ (or Build Tools) with the C++ desktop workload and Windows SDK.
ARM64 builds also need the **MSVC ARM64/ARM64EC build tools** component.

```powershell
.\build.ps1                  # Release, x64 + ARM64 -> bin\<arch>\Release\GraphicsTest.exe
.\build.ps1 -Arch x64        # x64 only (Intel / NVIDIA / AMD)
.\build.ps1 -Arch arm64      # ARM64 only (Qualcomm)
```

Use the native build for the device: running the x64 build on ARM64 works under emulation, but the
system information panel flags it as `EMULATED`.

## Source layout

| File | Purpose |
|---|---|
| `src\main.cpp` | UI, command line, test runner thread, crash handling |
| `src\TestD3D12.cpp` / `TestD3D11.cpp` | Full-screen Mandelbrot pixel-shader load, device-removed / hang detection |
| `src\TestOpenCL.cpp` | Dynamically loads `OpenCL.dll`; LuxMark-style progressive path tracer (Cornell box with mirror, glass and diffuse spheres) shown live with an MSamples/s score, plus a verified compute kernel |
| `src\TestOpenGL.cpp` | WGL context, blended-overdraw rendering, GPU-vs-software check |
| `src\SystemInfo.cpp` | System information panel, adapter selection, TDR event-log query |
| `src\Log.cpp` | Log file, CSV results, formatting helpers |
