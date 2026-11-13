# GraphicsTest

Windows GPU test application that exercises **Direct3D 12**, **Direct3D 11**, **OpenCL**,
**OpenGL** and **Vulkan** on Intel, NVIDIA (x64 / ARM64) and Qualcomm (ARM64) GPUs. A run **passes when there is no crash
and no TDR** (GPU timeout / device removed).

## UI

- **Test drop-down + Run / Stop** – run one API test or all tests (each test runs for 30 seconds).
- **Render area** – live rendering from the running test.
- **Log panel** – the same lines written to the log file.
- **System information panel (right)** – Windows version and build, architecture, system model / BIOS,
  CPU, memory, every GPU adapter (vendor, device ID, driver version, memory), the adapter the D3D
  tests use, HW GPU scheduling, TdrDelay, displays, OpenCL devices, the OpenGL renderer, and Vulkan devices.

The scenes make continuously running tests easy to distinguish:

| Test | Live scene |
|---|---|
| Direct3D 12 | Blue/cyan shaded spheres orbiting a central sphere, with a moving camera and depth testing |
| Direct3D 11 | Orange/gold rotating cube city on a platform, with animated heights, lighting, and depth testing |
| OpenCL | Progressive Cornell-box path tracer with verified compute results |
| OpenGL | Rotating blended triangles |
| Vulkan | Green/purple animated 3D neon torus rendered by a ray-marching fragment shader |

Each test runs for 30 seconds unless stopped, failed, skipped, or cut short by the total `-Loop` limit.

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
| No compatible Vulkan runtime / hardware presentation support | SKIP (does not fail the run) |
| Vulkan errors / GPU hang | API errors including `VK_ERROR_DEVICE_LOST`, or a frame fence / image acquisition exceeding 10 s → FAIL |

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
Vulkan headers and precompiled SPIR-V shaders are included; no Vulkan SDK is required to build or run.
Running the Vulkan test requires a GPU driver providing a Vulkan runtime for the app's architecture.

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
| `src\TestD3D12.cpp` / `TestD3D11.cpp` | Distinct depth-tested 3D scenes, device-removed / hang detection |
| `src\Scenes.h` | Procedural cube/sphere meshes, camera projection, and lighting shaders |
| `src\TestOpenCL.cpp` | Dynamically loads `OpenCL.dll`; LuxMark-style progressive path tracer (Cornell box with mirror, glass and diffuse spheres) shown live with an MSamples/s score, plus a verified compute kernel |
| `src\TestOpenGL.cpp` | WGL context, blended-overdraw rendering, GPU-vs-software check |
| `src\TestVulkan.cpp` | Dynamically loaded Vulkan 1.0, hardware selection, Win32 swapchain, resize recovery, and GPU-error checks |
| `src\Shaders\VulkanScene.hlsl` / `Vulkan*Spv.h` | Vulkan shader source and embedded SPIR-V, generated with DXC |
| `src\SystemInfo.cpp` | System information panel, adapter selection, TDR event-log query |
| `src\Log.cpp` | Log file, CSV results, formatting helpers |

### Regenerating Vulkan shaders

Normal builds use the checked-in SPIR-V headers. After changing `VulkanScene.hlsl`, use
[DXC v1.8.2505.1](https://github.com/microsoft/DirectXShaderCompiler/releases/tag/v1.8.2505.1):

```powershell
dxc.exe -spirv '-fspv-target-env=vulkan1.0' -T vs_6_0 -E VSMain src\Shaders\VulkanScene.hlsl -Fo vertex.spv
dxc.exe -spirv '-fspv-target-env=vulkan1.0' -T ps_6_0 -E PSMain src\Shaders\VulkanScene.hlsl -Fo fragment.spv
```

Convert each binary's little-endian 32-bit words to its corresponding `kVulkanVertexSpv` or
`kVulkanFragmentSpv` array in `src\Shaders\Vulkan*Spv.h`.
