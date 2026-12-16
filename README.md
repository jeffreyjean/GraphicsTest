# GraphicsTest

Windows GPU test application that exercises **Direct3D 12**, **Direct3D 11**, **OpenCL**,
**OpenGL** and **Vulkan** on Intel, NVIDIA (x64 / ARM64) and Qualcomm (ARM64) GPUs. A run **passes when there is no crash
and no TDR** (GPU timeout / device removed).

## UI

- **Test drop-down + Run / Stop** – run one API test or all tests (each test runs for 30 seconds).
- **Render area** – live rendering from the running test.
- **FPS overlay (optional)** – add `-Overlay` to show live FPS in the top-right corner of the
  render area. Hidden by default.
- **Log panel** – the same lines written to the log file.
- **System information panel (right)** – Windows version and build, architecture, system model / BIOS,
  CPU, memory, every GPU adapter (vendor, device ID, driver version, memory), the adapter the D3D
  tests use, HW GPU scheduling, TdrDelay, displays, OpenCL devices, the OpenGL renderer, and Vulkan devices.

The scenes make continuously running tests easy to distinguish:

| Test | Live scene |
|---|---|
| Direct3D 12 | Futuristic neon city with a twisted central megatower, rounded/terraced skyscrapers, elevated ring roads, animated traffic, lit windows, and a hazy night sky |
| Direct3D 11 | 576 orange/gold animated towers plus a platform, with 40x quad tessellation, displaced surfaces, and heavy procedural lighting |
| OpenCL | Progressive Cornell-box path tracer with verified compute results |
| OpenGL | Rotating blended triangles |
| Vulkan | Stormy ocean with animated waves and foam, a rotating volumetric hurricane with a clear eye, cloud shadows/reflections, and soft lightning illumination |

Each test runs for 30 seconds unless stopped, failed, skipped, or cut short by the total `-Loop` limit.

### Direct3D stress workload and FPS

Both Direct3D tests compile vertex, hull, domain, and pixel shaders at test startup and create
a tessellation-enabled pipeline. Domain shaders evaluate eight octaves of animated displacement;
pixel shaders combine procedural material detail, moving GGX-style lights (64 in D3D11,
192 in D3D12), and six procedural visibility samples per light. Shader compilation happens once
per test, not per frame.

D3D12 uses 2,049 instanced objects at 64x tessellation, with a separate background pass.
Its 3D procedural materials create metallic facade detail, illuminated windows, animated signs,
neon architectural strips, and a circuit-like street grid without external texture assets.
The city contains 576 district buildings, a central megatower, four elevated/crown rings,
1,467 moving vehicles, and a ground platform. The camera slowly orbits the live scene.
D3D11 keeps its orange/gold cube-city design, using 40x tessellation.

D3D11 generates about **11.1 million triangles per frame** and D3D12 about **100.7 million**
before clipping, using instanced four-control-point quad patches. The distinct colors, geometry,
orbiting cameras, and depth testing remain visible.

The goal is to push rendering below 60 FPS through real GPU work, **not** through an FPS cap,
extra sleeps, or a fixed presentation delay. Actual FPS depends on GPU, driver, window size,
and display/compositor behavior; below 60 FPS is not guaranteed on every system and is not
a pass/fail criterion.

With `-Overlay`, FPS is the number of successfully presented frames per elapsed sampling
interval, refreshed about once per second after rendering begins. The display resets for each
test and shows `FPS: --` during startup. This is application presentation throughput, not a
GPU timestamp measurement or a count of physical display refreshes. For OpenCL it measures
displayed path-tracer image updates, not compute-kernel throughput; the existing MSamples/s
score remains separate. Without `-Overlay`, no FPS overlay is created.

### Vulkan storm workload

Vulkan renders a procedural ocean and hurricane from an animated aerial camera. The ocean
combines 24 directional wave components with sharp crests, analytic surface normals, foam,
Fresnel reflections, sunlight, and distance fog. Each water intersection uses up to 192
heightfield steps plus eight refinements.

The hurricane has a clear eye, rotating spiral arms, and six-octave 3D cloud noise.
Volumetric integration uses up to 192 primary samples with eight light-ray samples per
occupied step for self-shadowing. Water reflections use another 64 cloud samples with
four light-ray samples per occupied step; 12 additional samples cast cloud shadows onto
the ocean. These samples contribute to the visible image rather than adding artificial delays.

This is an animated procedural storm visualization, not a scientific fluid/weather solver.
Like the Direct3D workloads, it targets below 60 FPS through real GPU work, without an
FPS cap; actual performance depends on the system and render size. Use `-Overlay` and select
**Vulkan** to see its live FPS. The embedded SPIR-V needs no shader compiler at runtime.

## Command line

```powershell
.\GraphicsTest.exe                       # open the UI; start tests manually
.\GraphicsTest.exe -Stress               # run all five tests once, then exit
.\GraphicsTest.exe -Stress -Loop 10      # repeat the test sequence for 10 minutes total
.\GraphicsTest.exe -Loop 60              # equivalent to -Stress -Loop 60 (one hour)
.\GraphicsTest.exe -Overlay              # manual UI with live FPS
.\GraphicsTest.exe -Loop 10 -Toggle      # 10-minute stress loop, switching full-screen rendering / window every 10 s
.\GraphicsTest.exe -Loop 10 -Overlay     # 10-minute stress loop with live FPS
.\GraphicsTest.exe -Loop 30 -Test Vulkan # 30-minute stress loop of the Vulkan scene only
.\GraphicsTest.exe -Loop 10 -VulkanNoDozen     # stress loop without Microsoft's Vulkan-on-D3D12 driver
.\GraphicsTest.exe -Loop 10 -VulkanKeepLoaded  # stress loop keeping Vulkan drivers loaded between scenes
.\GraphicsTest.exe -Help                 # show usage without running tests
```

| Argument | Behavior |
|---|---|
| `-Stress` | Opens the UI, starts all five tests automatically, then closes the app when finished. One pass takes about 2.5 minutes at 30 seconds per test, plus startup and cleanup. |
| `-Loop <minutes>` | Enables stress mode automatically and repeats the entire sequence for a total time budget. Accepts a whole number from `1` through `100000`; fractions, zero, negative values, and a missing value are invalid. |
| `-Stress -Loop <minutes>` | Same as `-Loop <minutes>`; explicitly states both automatic execution and the total duration. |
| `-Test <list>` | Run only the listed tests in `-Stress` / `-Loop` runs, in the order given: a comma-separated list of `D3D12`, `D3D11`, `OpenCL`, `OpenGL`, `Vulkan` (case-insensitive), e.g. `-Stress -Loop 30 -Test Vulkan`. An unknown name is an invalid argument (exit code 2). Omitted: all five. |
| `-Overlay` | Show live FPS in the render area's top-right corner for each test. Works with manual UI, `-Stress`, and `-Loop`; hidden when omitted. |
| `-Toggle` | Switch between full-screen rendering and window mode every 10 seconds, in the UI or during `-Stress` / `-Loop` runs. Full screen is borderless, covers the whole monitor and shows only the render surface: the toolbar, log and system information panels are hidden (the `-Overlay` FPS counter stays, in the top-right corner). Each switch is logged with the new render-area size. Direct3D 11/12 resize their swap chains to the new size (logged as `swap chain resized to WxH`), Vulkan recreates its swap chain and OpenGL follows the window size, so full screen renders at the monitor's resolution; OpenCL stretches its path-traced image (capped at about 1080p) to the window. The results CSV records FPS per display mode and the worst frame gap after a switch (see [Output](#output)). |
| `-VulkanNoDozen` | Keep the Vulkan loader from loading Dozen, Microsoft's Vulkan-on-D3D12 driver and layer from the *OpenCL, OpenGL & Vulkan Compatibility Pack* (`Microsoft.D3DMappingLayers`), by setting `VK_LOADER_DRIVERS_DISABLE=*dzn*` and `VK_LOADER_LAYERS_DISABLE=VK_LAYER_MSFT_driver_sorting,*dzn*,*dozen*` for the process (`VK_LAYER_MSFT_driver_sorting` is the implicit layer in `dzn_layer.dll`). Vulkan then runs only on the native driver. The `[Vulkan]` system information shows the variables and the devices that remain. Needs Vulkan loader 1.3.262 or later. |
| `-VulkanKeepLoaded` | Keep the Vulkan loader, drivers and layers loaded between Vulkan scenes: the first scene creates a second `VkInstance` that is never destroyed. By default every scene loads `vulkan-1.dll`, creates and destroys its instance, and unloads the loader, which unloads the drivers too. Use it with the default to tell a load/unload problem apart from a rendering one. |

Tests run sequentially in this order: **D3D12 -> D3D11 -> OpenCL -> OpenGL -> Vulkan**.
The loop duration is for the **whole run**, not each test or each iteration. Each test gets up to
30 seconds; the final test is shortened to fit the remaining budget, and no further tests start
after the deadline. For example, `-Loop 1` will not cover all five APIs. Use `-Stress` for a single
complete pass or `-Stress -Loop 10` (or longer) for repeated coverage.

The loop budget starts when the test worker starts, after initial system-information collection.
Cleanup and the final TDR check (including a 2-second wait) can make process runtime exceed that
budget. The status shows total seconds remaining, rounded up and refreshed every second while
tests run, including during an individual test. The countdown continues across test transitions
without resetting and stops when the run finishes or you request a stop.

Unsupported tests can be skipped. Ordinary test failures are recorded while the remaining
tests continue; a caught test crash stops the run. A loop continues until its deadline unless
stopped or crashed, but any recorded failure makes the final exit code `1`.
Click **Stop** or close the window to request a clean stop; this returns `3` unless a failure
has already occurred, in which case failure takes precedence.

Argument names are case-insensitive (`-stress` also works). Both modes still display the GUI;
`-Stress` is automatic execution, not a headless mode.

To wait for the GUI app and read its exit code from PowerShell, run from the folder containing
the desired native executable (`release\x64` or `release\arm64`):

```powershell
$p = Start-Process .\GraphicsTest.exe -ArgumentList '-Stress','-Loop','10' -Wait -PassThru
$p.ExitCode
```

| Exit code | Meaning |
|---|---|
| 0 | Pass (skipped tests allowed) |
| 1 | Fail – crash, TDR, or API error |
| 2 | Invalid arguments |
| 3 | Stopped by user (with no recorded failure) |

## Pass / fail rules

| Check | How it is detected |
|---|---|
| Crash in a test | SEH guard around each test → full-memory dump `GraphicsTest_crash_*.dmp`, result FAIL, run stops. The FAIL details name where it crashed and, for an access violation, what was read, written or executed (`module+0xOFFSET`, or `in no loaded module`, which usually means code or data of a DLL that was already unloaded) |
| Crash on another thread | Unhandled-exception filter → full-memory dump + FAIL row before the process exits |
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

- `GraphicsTest_<timestamp>.log` – system information and full run log. The `[Vulkan]` section lists the Vulkan
  devices, the available layers, any `VK_LOADER_*_DISABLE` variables and which Vulkan-path DLLs are loaded
  (`vulkan-1.dll`, `vulkan_dzn.dll`, `dzn_layer.dll`, `dxil.dll`, `dxilconv.dll`, `nvogla64.dll`) with their base
  addresses; every Vulkan scene logs the same module list before it starts and once its device is open, so a crash
  dump's addresses can be matched to the modules loaded at the time.
- `GraphicsTest_<timestamp>_results.csv` – `Timestamp,Iteration,Test,Result,DurationSec,Work,Details,WindowFps,FullScreenFps,Switches,SwitchGapMaxMs`.
  The last four columns are filled only with `-Toggle`: frames per second while the scene was in window and in full
  screen (OpenCL counts verified compute passes), the number of switches during the scene, and the longest frame
  interval in the second after a switch, in ms (it includes any Direct3D swap-chain resize). Each frame interval
  counts toward the mode the previous frame was shown in. The log adds a `Display modes:` line per scene.
- `GraphicsTest_crash_<timestamp>.dmp` – only when a crash occurs. A full-memory dump (all process memory, handles, thread information and the list of unloaded DLLs), so it can be several hundred MB; open it with WinDbg (`!analyze -v`, `lmu` lists unloaded modules).

## Build

Prebuilt Release executables (static CRT, `/MT` – no Visual C++ redistributable needed) are in
`release\x64\GraphicsTest.exe` (Intel / NVIDIA / AMD) and `release\arm64\GraphicsTest.exe` (Qualcomm).

Requires Visual Studio 2022+ (or Build Tools) with the C++ desktop workload and Windows SDK.
ARM64 builds also need the **MSVC ARM64/ARM64EC build tools** component.
Vulkan headers and precompiled SPIR-V shaders are included; no Vulkan SDK is required to build or run.
Running the Vulkan test requires a GPU driver providing a Vulkan runtime for the app's architecture.

```powershell
.\build.ps1                  # Release, x64 + ARM64 -> bin\<arch>\Release\GraphicsTest.exe
.\build.ps1 -Arch x64        # x64 Release only -> bin\x64\Release\GraphicsTest.exe
.\build.ps1 -Arch arm64      # ARM64 Release only -> bin\arm64\Release\GraphicsTest.exe
```

`-Arch` selects the target **CPU architecture**, not the GPU vendor; omitting it (or using
`-Arch all`) builds both. `-Config` defaults to `Release`; add `-Config Debug` for a debug build,
written to `bin\<arch>\Debug\GraphicsTest.exe`.

Use the native build for the device: running the x64 build on ARM64 works under emulation, but the
system information panel flags it as `EMULATED`.

## Source layout

| File | Purpose |
|---|---|
| `src\main.cpp` | UI, command line, optional FPS overlay, test runner thread, crash handling |
| `src\GraphicsTest.manifest` | Windows 10/11 compatibility, including layered child-window support for the FPS overlay |
| `src\TestD3D12.cpp` / `TestD3D11.cpp` | Distinct tessellated 3D scenes, device-removed / hang detection |
| `src\Scenes.h` | Quad patches, hull/domain displacement shaders, camera projection, and multi-light material shaders |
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
