<#
.SYNOPSIS
    Builds GraphicsTest.exe for x64 and/or ARM64 Windows.
.PARAMETER Arch
    Target CPU architecture: x64, arm64, or all (default). This selects the executable
    architecture, not the GPU vendor.
.PARAMETER Config
    Build configuration: Release (default) or Debug.
.EXAMPLE
    .\build.ps1                      # Release, both architectures -> bin\<arch>\Release\GraphicsTest.exe
.EXAMPLE
    .\build.ps1 -Arch x64            # x64 only -> bin\x64\Release\GraphicsTest.exe
.EXAMPLE
    .\build.ps1 -Arch arm64          # ARM64 only -> bin\arm64\Release\GraphicsTest.exe
.EXAMPLE
    .\build.ps1 -Arch arm64 -Config Debug  # ARM64 Debug -> bin\arm64\Debug\GraphicsTest.exe
#>
param(
    [ValidateSet('x64', 'arm64', 'all')][string]$Arch = 'all',
    [ValidateSet('Release', 'Debug')][string]$Config = 'Release'
)
$ErrorActionPreference = 'Stop'

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) { throw 'Visual Studio C++ build tools not found.' }
$vcvars = Join-Path $vsPath 'VC\Auxiliary\Build\vcvarsall.bat'

$hostArch = if ($env:PROCESSOR_ARCHITECTURE -eq 'ARM64') { 'arm64' } else { 'x64' }
$targets = if ($Arch -eq 'all') { 'x64', 'arm64' } else { $Arch }

$common = '/nologo /std:c++17 /W4 /EHsc /utf-8 /Zi /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /DNOMINMAX ' +
          '/Ithird_party\Vulkan-Headers\include'
$cflags = if ($Config -eq 'Release') { "$common /O2 /MT /DNDEBUG" } else { "$common /Od /MTd" }
$libs = 'user32.lib gdi32.lib advapi32.lib shell32.lib comctl32.lib dxgi.lib d3d11.lib d3d12.lib ' +
        'd3dcompiler.lib opengl32.lib wevtapi.lib dbghelp.lib'

foreach ($target in $targets) {
    if ($target -eq 'arm64' -and -not (& $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.ARM64 -property installationPath)) {
        throw "ARM64 build tools are missing. Install the Visual Studio component 'MSVC ARM64/ARM64EC build tools' " +
              "(Microsoft.VisualStudio.Component.VC.Tools.ARM64), or build x64 only with -Arch x64."
    }
    $vcArch = if ($target -eq $hostArch) { $target } else { "${hostArch}_$target" }
    $out = Join-Path $PSScriptRoot "bin\$target\$Config"
    $obj = Join-Path $PSScriptRoot "obj\$target\$Config"
    New-Item -ItemType Directory -Force $out, $obj | Out-Null

    Write-Host "Building $target $Config -> $out" -ForegroundColor Cyan
    $cmd = "call `"$vcvars`" $vcArch >nul && cd /d `"$PSScriptRoot`" && " +
           "cl $cflags src\*.cpp /Fo`"$obj\\`" /Fd`"$obj\\`" /Fe`"$out\GraphicsTest.exe`" " +
           "/link /SUBSYSTEM:WINDOWS /DEBUG /OPT:REF /OPT:ICF /MANIFEST:EMBED /MANIFESTINPUT:src\GraphicsTest.manifest $libs"
    & $env:ComSpec /c $cmd
    if ($LASTEXITCODE -ne 0) { throw "Build failed for $target (exit $LASTEXITCODE)." }
}
Write-Host 'Build succeeded.' -ForegroundColor Green
