#include "Common.h"

#include <winevt.h>

namespace {
std::wstring RegString(const wchar_t* key, const wchar_t* value) {
    wchar_t buffer[512];
    DWORD size = sizeof(buffer);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, key, value, RRF_RT_REG_SZ, nullptr, buffer, &size) != ERROR_SUCCESS)
        return L"";
    return buffer;
}

bool RegDword(const wchar_t* key, const wchar_t* value, DWORD& out) {
    DWORD size = sizeof(out);
    return RegGetValueW(HKEY_LOCAL_MACHINE, key, value, RRF_RT_REG_DWORD, nullptr, &out, &size) == ERROR_SUCCESS;
}

std::wstring WindowsVersion() {
    using RtlGetVersionFn = LONG(WINAPI*)(PRTL_OSVERSIONINFOW);
    RTL_OSVERSIONINFOW vi{};
    vi.dwOSVersionInfoSize = sizeof(vi);
    if (auto fn = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion")))
        fn(&vi);

    const wchar_t* key = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    std::wstring product = RegString(key, L"ProductName");
    // ProductName still says "Windows 10" on Windows 11.
    size_t pos = product.find(L"Windows 10");
    if (vi.dwBuildNumber >= 22000 && pos != std::wstring::npos) product.replace(pos, 10, L"Windows 11");
    DWORD ubr = 0;
    RegDword(key, L"UBR", ubr);
    return Format(L"%s %s (OS Build %lu.%lu)", product.c_str(), RegString(key, L"DisplayVersion").c_str(),
                  vi.dwBuildNumber, ubr);
}

const wchar_t* MachineName(USHORT machine) {
    switch (machine) {
    case IMAGE_FILE_MACHINE_AMD64: return L"x64";
    case IMAGE_FILE_MACHINE_ARM64: return L"ARM64";
    case IMAGE_FILE_MACHINE_I386: return L"x86";
    default: return L"unknown";
    }
}

std::wstring Architecture() {
#if defined(_M_ARM64)
    const wchar_t* app = L"ARM64";
#elif defined(_M_X64)
    const wchar_t* app = L"x64";
#else
    const wchar_t* app = L"x86";
#endif
    USHORT processMachine = 0, nativeMachine = 0;
    const wchar_t* native = L"unknown";
    if (IsWow64Process2(GetCurrentProcess(), &processMachine, &nativeMachine)) native = MachineName(nativeMachine);
    bool emulated = wcscmp(native, app) != 0 && wcscmp(native, L"unknown") != 0;
    return Format(L"%s OS, %s app%s", native, app, emulated ? L" (EMULATED - use the native build)" : L"");
}

const wchar_t* VendorName(UINT vendorId) {
    switch (vendorId) {
    case 0x8086: return L"Intel";
    case 0x10DE: return L"NVIDIA";
    case 0x1002:
    case 0x1022: return L"AMD";
    case 0x5143:
    case 0x4D4F4351: return L"Qualcomm";
    case 0x1414: return L"Microsoft";
    default: return L"Unknown";
    }
}

std::wstring DriverVersion(IDXGIAdapter* adapter) {
    LARGE_INTEGER v{};
    if (FAILED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &v))) return L"unknown";
    return Format(L"%u.%u.%u.%u", HIWORD(v.HighPart), LOWORD(v.HighPart), HIWORD(v.LowPart), LOWORD(v.LowPart));
}
} // namespace

HRESULT PickHardwareAdapter(IDXGIFactory1* factory, IDXGIAdapter1** adapter) {
    ComPtr<IDXGIFactory6> factory6;
    if (SUCCEEDED(factory->QueryInterface(IID_PPV_ARGS(&factory6)))) {
        ComPtr<IDXGIAdapter1> candidate;
        for (UINT i = 0; SUCCEEDED(factory6->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                                                                       IID_PPV_ARGS(&candidate)));
             ++i) {
            DXGI_ADAPTER_DESC1 desc;
            candidate->GetDesc1(&desc);
            if (!(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
                *adapter = candidate.Detach();
                return S_OK;
            }
            candidate.Reset();
        }
    }
    ComPtr<IDXGIAdapter1> candidate;
    for (UINT i = 0; factory->EnumAdapters1(i, &candidate) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC1 desc;
        candidate->GetDesc1(&desc);
        if (!(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
            *adapter = candidate.Detach();
            return S_OK;
        }
        candidate.Reset();
    }
    return DXGI_ERROR_NOT_FOUND;
}

std::wstring AdapterSummary(IDXGIAdapter1* adapter) {
    DXGI_ADAPTER_DESC1 desc;
    adapter->GetDesc1(&desc);
    return Format(L"%s (%s, driver %s)", desc.Description, VendorName(desc.VendorId), DriverVersion(adapter).c_str());
}

int CountTdrEvents(const FILETIME& sinceUtc, std::wstring& error) {
    SYSTEMTIME st;
    FileTimeToSystemTime(&sinceUtc, &st);
    // Event 4101 "Display driver stopped responding and has successfully recovered" = TDR.
    std::wstring query = Format(
        L"*[System[Provider[@Name='Display'] and (EventID=4101) and "
        L"TimeCreated[@SystemTime>='%04u-%02u-%02uT%02u:%02u:%02u.%03uZ']]]",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    EVT_HANDLE results = EvtQuery(nullptr, L"System", query.c_str(), EvtQueryChannelPath | EvtQueryForwardDirection);
    if (!results) {
        error = Format(L"EvtQuery failed (error %lu)", GetLastError());
        return -1;
    }
    int count = 0;
    EVT_HANDLE events[16];
    DWORD returned = 0;
    while (EvtNext(results, 16, events, 1000, 0, &returned)) {
        count += static_cast<int>(returned);
        for (DWORD i = 0; i < returned; ++i) EvtClose(events[i]);
    }
    EvtClose(results);
    return count;
}

std::wstring CollectSystemInfo() {
    std::wstring s;
    auto add = [&s](const std::wstring& line) {
        s += line;
        s += L"\n";
    };

    wchar_t computer[MAX_COMPUTERNAME_LENGTH + 1] = {};
    DWORD computerSize = MAX_COMPUTERNAME_LENGTH + 1;
    GetComputerNameW(computer, &computerSize);

    add(L"[Windows]");
    add(L"  Version  : " + WindowsVersion());
    add(L"  Edition  : " + RegString(L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"EditionID"));
    add(L"  Arch     : " + Architecture());
    add(Format(L"  Computer : %s", computer));

    const wchar_t* bios = L"HARDWARE\\DESCRIPTION\\System\\BIOS";
    SYSTEM_INFO si;
    GetNativeSystemInfo(&si);
    MEMORYSTATUSEX mem{};
    mem.dwLength = sizeof(mem);
    GlobalMemoryStatusEx(&mem);
    add(L"");
    add(L"[System]");
    add(L"  Maker    : " + RegString(bios, L"SystemManufacturer"));
    add(L"  Model    : " + RegString(bios, L"SystemProductName"));
    add(L"  BIOS     : " + RegString(bios, L"BIOSVersion") + L" (" + RegString(bios, L"BIOSReleaseDate") + L")");
    add(L"  CPU      : " +
        RegString(L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString"));
    add(Format(L"  Cores    : %lu logical", si.dwNumberOfProcessors));
    add(Format(L"  Memory   : %.1f GB", mem.ullTotalPhys / (1024.0 * 1024.0 * 1024.0)));

    add(L"");
    add(L"[GPU adapters]");
    ComPtr<IDXGIFactory1> factory;
    if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
        ComPtr<IDXGIAdapter1> adapter;
        for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
            DXGI_ADAPTER_DESC1 d;
            adapter->GetDesc1(&d);
            add(Format(L"  GPU %u    : %s%s", i, d.Description,
                       (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) ? L" (software)" : L""));
            add(Format(L"    Vendor : %s (VEN_%04X DEV_%04X REV_%02X)", VendorName(d.VendorId), d.VendorId,
                       d.DeviceId, d.Revision));
            add(L"    Driver : " + DriverVersion(adapter.Get()));
            add(Format(L"    Memory : %llu MB dedicated, %llu MB shared",
                       static_cast<unsigned long long>(d.DedicatedVideoMemory >> 20),
                       static_cast<unsigned long long>(d.SharedSystemMemory >> 20)));
            adapter.Reset();
        }
        if (SUCCEEDED(PickHardwareAdapter(factory.Get(), &adapter)))
            add(L"  D3D test adapter: " + AdapterSummary(adapter.Get()));
        else
            add(L"  D3D test adapter: none (no hardware adapter)");
    }

    const wchar_t* gfx = L"SYSTEM\\CurrentControlSet\\Control\\GraphicsDrivers";
    DWORD value = 0;
    add(Format(L"  HW GPU scheduling: %s",
               RegDword(gfx, L"HwSchMode", value) ? (value == 2 ? L"On" : L"Off") : L"Default"));
    add(RegDword(gfx, L"TdrDelay", value) ? Format(L"  TdrDelay : %lu s", value) : L"  TdrDelay : default (2 s)");

    add(L"");
    add(L"[Displays]");
    DISPLAY_DEVICEW dd{};
    dd.cb = sizeof(dd);
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); ++i, dd.cb = sizeof(dd)) {
        if (!(dd.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP)) continue;
        DEVMODEW dm{};
        dm.dmSize = sizeof(dm);
        EnumDisplaySettingsW(dd.DeviceName, ENUM_CURRENT_SETTINGS, &dm);
        add(Format(L"  %s : %lux%lu @ %lu Hz%s", dd.DeviceName, dm.dmPelsWidth, dm.dmPelsHeight,
                   dm.dmDisplayFrequency, (dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) ? L" (primary)" : L""));
        add(Format(L"    on %s", dd.DeviceString));
    }

    add(L"");
    add(L"[OpenCL]");
    s += OpenClSummary();
    add(L"");
    add(L"[OpenGL]");
    s += OpenGlSummary();
    add(L"");
    add(L"[Vulkan]");
    s += VulkanSummary();
    add(L"");
    add(L"[Output]");
    add(L"  Log     : " + Log_LogPath());
    add(L"  Results : " + Log_ResultPath());
    return s;
}
