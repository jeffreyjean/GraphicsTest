#include "Common.h"

#include <commctrl.h>
#include <dbghelp.h>
#include <shellapi.h>

#include <algorithm>
#include <thread>
#include <vector>

#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' " \
                        "version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

// Ask hybrid-graphics laptops to run this app (including OpenGL) on the high-performance GPU.
extern "C" {
__declspec(dllexport) DWORD NvOptimusEnablement = 1;
__declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}

namespace {
constexpr ULONGLONG kTestMs = 30 * 1000;
constexpr UINT_PTR kCountdownTimer = 1;
constexpr UINT_PTR kOverlayTimer = 2;
constexpr UINT_PTR kToggleTimer = 3;
constexpr UINT kToggleMs = 10 * 1000;
enum { IDC_LABEL = 100, IDC_COMBO, IDC_RUN, IDC_STOP, IDC_STATUS, IDC_LOG, IDC_SYSINFO, IDC_FPS };
enum ExitCode { kExitPass = 0, kExitFail = 1, kExitBadArgs = 2, kExitStopped = 3 };

struct TestEntry {
    const wchar_t* name;
    const wchar_t* key; // -Test name
    TestFn fn;
};
const TestEntry kTests[] = {
    {L"Direct3D 12", L"D3D12", RunD3D12},
    {L"Direct3D 11", L"D3D11", RunD3D11},
    {L"OpenCL", L"OpenCL", RunOpenCL},
    {L"OpenGL", L"OpenGL", RunOpenGL},
    {L"Vulkan", L"Vulkan", RunVulkan},
};

struct Options {
    bool stress = false;
    bool overlay = false;
    bool toggle = false;
    bool vulkanNoDozen = false;
    bool vulkanKeepLoaded = false;
    int loopMinutes = 0;
    std::vector<int> tests; // -Test; empty means all
    bool help = false;
    std::wstring error;
};

const wchar_t kUsage[] =
    L"Usage: GraphicsTest.exe [-Stress] [-Loop <minutes>] [-Test <list>] [-Overlay] [-Toggle] [-VulkanNoDozen]\n"
    L"                        [-VulkanKeepLoaded]\n"
    L"\n"
    L"  (no arguments)      Open the UI. Pick a test from the drop-down and press Run.\n"
    L"  -Stress             Run all tests (D3D12, D3D11, OpenCL, OpenGL, Vulkan) once, then exit.\n"
    L"  -Stress -Loop <N>   Repeat all tests for N minutes in total, then exit.\n"
    L"  -Test <list>        Run only these tests in -Stress / -Loop, e.g. -Test Vulkan or -Test D3D12,Vulkan.\n"
    L"  -Overlay            Show live FPS in the top-right corner of the render area (default: hidden).\n"
    L"  -Toggle             Switch between full-screen rendering and window mode every 10 seconds.\n"
    L"  -VulkanNoDozen      Keep the Vulkan loader from loading Microsoft's Vulkan-on-D3D12 driver (Dozen).\n"
    L"  -VulkanKeepLoaded   Keep the Vulkan loader and drivers loaded between Vulkan scenes.\n"
    L"\n"
    L"Exit code: 0 = pass, 1 = fail (crash / TDR / error), 2 = bad arguments, 3 = stopped by user.\n"
    L"Logs and results (CSV) are written to the Logs folder next to the exe.\n";

HINSTANCE g_inst;
HWND g_main, g_label, g_combo, g_run, g_stop, g_status, g_host, g_log, g_sysinfo, g_render;
HWND g_overlay;
HFONT g_uiFont, g_monoFont;
UINT g_dpi = 96;
Options g_opts;
std::atomic<bool> g_stopRequested{false};
std::atomic<ULONGLONG> g_loopEnd{0};
std::atomic<uint64_t> g_frames{0};
uint64_t g_overlayFrames = 0;
ULONGLONG g_overlayTick = 0;
std::wstring g_runStatus;
bool g_running = false;
bool g_closePending = false;
int g_exitCode = kExitPass;
std::thread g_worker;
std::wstring g_lastDump;
std::wstring g_lastCrashNote;
bool g_fullScreen = false;
std::atomic<int> g_toggleCount{0};
WINDOWPLACEMENT g_windowedPlacement{sizeof(WINDOWPLACEMENT)};

int S(int value) { return MulDiv(value, static_cast<int>(g_dpi), 96); }

Options ParseArgs() {
    Options o;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; i < argc && o.error.empty(); ++i) {
        const wchar_t* arg = argv[i];
        const wchar_t* name = (arg[0] == L'-' || arg[0] == L'/') ? arg + 1 : arg;
        if (_wcsicmp(name, L"Stress") == 0) {
            o.stress = true;
        } else if (_wcsicmp(name, L"Overlay") == 0) {
            o.overlay = true;
        } else if (_wcsicmp(name, L"Toggle") == 0) {
            o.toggle = true;
        } else if (_wcsicmp(name, L"VulkanNoDozen") == 0) {
            o.vulkanNoDozen = true;
        } else if (_wcsicmp(name, L"VulkanKeepLoaded") == 0) {
            o.vulkanKeepLoaded = true;
        } else if (_wcsicmp(name, L"Test") == 0) {
            if (i + 1 >= argc) {
                o.error = L"-Test needs a list of tests, e.g. -Test Vulkan or -Test D3D12,Vulkan";
                break;
            }
            std::wstring list = argv[++i];
            for (size_t start = 0; start <= list.size() && o.error.empty();) {
                size_t end = list.find(L',', start);
                std::wstring item = list.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start);
                int found = -1;
                for (int t = 0; t < static_cast<int>(_countof(kTests)); ++t)
                    if (_wcsicmp(item.c_str(), kTests[t].key) == 0 || _wcsicmp(item.c_str(), kTests[t].name) == 0) found = t;
                if (found < 0) o.error = L"Unknown test '" + item + L"' for -Test; use D3D12, D3D11, OpenCL, OpenGL or Vulkan";
                else if (std::find(o.tests.begin(), o.tests.end(), found) == o.tests.end()) o.tests.push_back(found);
                if (end == std::wstring::npos) break;
                start = end + 1;
            }
        } else if (_wcsicmp(name, L"Loop") == 0) {
            wchar_t* end = nullptr;
            long minutes = i + 1 < argc ? wcstol(argv[i + 1], &end, 10) : 0;
            if (i + 1 >= argc || *end || minutes <= 0 || minutes > 100000) {
                o.error = L"-Loop needs a positive number of minutes, e.g. -Loop 10";
            } else {
                o.loopMinutes = static_cast<int>(minutes);
                o.stress = true;
                ++i;
            }
        } else if (_wcsicmp(name, L"?") == 0 || _wcsicmp(name, L"h") == 0 || _wcsicmp(name, L"Help") == 0) {
            o.help = true;
        } else {
            o.error = std::wstring(L"Unknown argument: ") + arg;
        }
    }
    LocalFree(argv);
    return o;
}

// Prints to the parent console when launched from a shell; otherwise shows a message box.
void ShowMessage(const std::wstring& text, bool isError) {
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        HANDLE out = CreateFileW(L"CONOUT$", GENERIC_WRITE, FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (out != INVALID_HANDLE_VALUE) {
            std::wstring s = L"\r\n" + text + L"\r\n";
            DWORD written;
            WriteConsoleW(out, s.c_str(), static_cast<DWORD>(s.size()), &written, nullptr);
            CloseHandle(out);
            return;
        }
    }
    MessageBoxW(nullptr, text.c_str(), L"GraphicsTest", isError ? MB_ICONERROR : MB_ICONINFORMATION);
}

std::wstring ToCrLf(const std::wstring& text) {
    std::wstring out;
    for (wchar_t c : text) {
        if (c == L'\n') out += L'\r';
        out += c;
    }
    return out;
}

void PostText(UINT message, const std::wstring& text) {
    auto* copy = new std::wstring(text);
    if (!PostMessageW(g_main, message, 0, reinterpret_cast<LPARAM>(copy))) delete copy;
}

// ---------------------------------------------------------------- crash handling

// "module+0xOFFSET", or a note that no loaded module contains the address (e.g. code of a DLL already unloaded).
std::wstring ModuleAt(ULONG_PTR address) {
    HMODULE module = nullptr;
    wchar_t path[MAX_PATH] = L"";
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(address), &module) ||
        !GetModuleFileNameW(module, path, MAX_PATH))
        return Format(L"0x%llX, in no loaded module", static_cast<unsigned long long>(address));
    const wchar_t* name = wcsrchr(path, L'\\');
    return Format(L"%s+0x%llX", name ? name + 1 : path,
                  static_cast<unsigned long long>(address - reinterpret_cast<ULONG_PTR>(module)));
}

// Where the crash happened and, for an access violation, what was accessed.
std::wstring CrashNote(const EXCEPTION_RECORD* record) {
    std::wstring note = L"at " + ModuleAt(reinterpret_cast<ULONG_PTR>(record->ExceptionAddress));
    if (record->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && record->NumberParameters >= 2) {
        const ULONG_PTR kind = record->ExceptionInformation[0];
        note += Format(L"; %s of ", kind == 0 ? L"read" : kind == 1 ? L"write" : kind == 8 ? L"execute" : L"access") +
                ModuleAt(record->ExceptionInformation[1]);
    }
    return note;
}

std::wstring WriteDump(EXCEPTION_POINTERS* ep) {
    std::wstring path = Log_Dir() + L"\\GraphicsTest_crash_" + FileStamp() + L".dmp";
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return L"(dump not written)";
    MINIDUMP_EXCEPTION_INFORMATION mei{GetCurrentThreadId(), ep, FALSE};
    // Full memory plus the unloaded-module list, so code or data of a DLL that was already unloaded can still be
    // attributed to that DLL.
    BOOL ok = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file,
                                static_cast<MINIDUMP_TYPE>(MiniDumpWithFullMemory | MiniDumpWithFullMemoryInfo |
                                                           MiniDumpWithHandleData | MiniDumpWithThreadInfo |
                                                           MiniDumpWithUnloadedModules),
                                &mei, nullptr, nullptr);
    CloseHandle(file);
    return ok ? path : L"(dump failed)";
}

LONG GuardFilter(EXCEPTION_POINTERS* ep) {
    g_lastDump = WriteDump(ep);
    g_lastCrashNote = CrashNote(ep->ExceptionRecord);
    return EXCEPTION_EXECUTE_HANDLER;
}

// Crashes on other threads (e.g. inside a driver worker thread) end the process; record them first.
LONG WINAPI UnhandledFilter(EXCEPTION_POINTERS* ep) {
    std::wstring dump = WriteDump(ep);
    std::wstring details = Format(L"CRASH: unhandled exception 0x%08X on thread %lu (%s). Dump: %s",
                                  ep->ExceptionRecord->ExceptionCode, GetCurrentThreadId(),
                                  CrashNote(ep->ExceptionRecord).c_str(), dump.c_str());
    Log(L"%s", details.c_str());
    Log_Result(0, L"Process", Outcome::Fail, 0, 0, details);
    return EXCEPTION_CONTINUE_SEARCH;
}

void InvokeTest(TestFn fn, TestContext* ctx, TestResult* result) { *result = fn(*ctx); }

// Returns 0, or the SEH exception code if the test crashed.
DWORD RunGuarded(TestFn fn, TestContext* ctx, TestResult* result) {
    __try {
        InvokeTest(fn, ctx, result);
        return 0;
    } __except (GuardFilter(GetExceptionInformation())) {
        return GetExceptionCode();
    }
}

// ---------------------------------------------------------------- test runner (worker thread)

void WorkerMain(std::vector<int> tests, int loopMinutes) {
    const ULONGLONG runStart = GetTickCount64();
    const ULONGLONG loopEnd = loopMinutes ? runStart + loopMinutes * 60000ULL : 0;
    g_loopEnd = loopEnd;
    FILETIME runStartUtc;
    GetSystemTimeAsFileTime(&runStartUtc);

    std::wstring mode = loopMinutes ? Format(L"stress loop, %d minute(s)", loopMinutes)
                                    : (g_opts.stress ? std::wstring(L"stress, single pass") : std::wstring(L"UI run"));
    Log(L"===== Run started (%s) =====", mode.c_str());

    int pass = 0, fail = 0, skip = 0, iteration = 0, tdrTotal = 0;
    bool crashed = false;
    do {
        ++iteration;
        for (int index : tests) {
            ULONGLONG now = GetTickCount64();
            if (g_stopRequested || crashed || (loopEnd && now >= loopEnd)) break;
            ULONGLONG deadline = now + kTestMs;
            if (loopEnd && deadline > loopEnd) deadline = loopEnd;

            const TestEntry& test = kTests[index];
            PostText(WM_APP_STATUS,
                     loopEnd ? Format(L"Iteration %d: %s", iteration, test.name)
                             : Format(L"Running %s...", test.name));
            Log(L"--- [%d] %s started ---", iteration, test.name);

            FILETIME testStartUtc;
            GetSystemTimeAsFileTime(&testStartUtc);
            HWND hwnd = reinterpret_cast<HWND>(SendMessageW(g_main, WM_APP_CREATE_RENDER, 0, 0));
            TestContext ctx{hwnd, deadline, &g_stopRequested, g_opts.overlay ? &g_frames : nullptr};
            DisplayModeStats modes;
            modes.switchCount = &g_toggleCount;
            if (g_opts.toggle) ctx.modes = &modes;
            TestResult result;
            DWORD exception = RunGuarded(test.fn, &ctx, &result);
            if (exception) {
                crashed = true;
                result = Failed(Format(L"CRASH: exception 0x%08X (%s). Dump: %s", exception, g_lastCrashNote.c_str(),
                                       g_lastDump.c_str()));
            }
            SendMessageW(g_main, WM_APP_DESTROY_RENDER, 0, reinterpret_cast<LPARAM>(hwnd));
            double seconds = (GetTickCount64() - now) / 1000.0;

            std::wstring tdrError;
            int tdr = CountTdrEvents(testStartUtc, tdrError);
            if (tdr > 0) {
                tdrTotal += tdr;
                result.outcome = Outcome::Fail;
                result.details = Format(L"TDR detected (%d x Display event 4101). ", tdr) + result.details;
            } else if (tdr < 0) {
                Log(L"WARNING: TDR event-log check unavailable: %s", tdrError.c_str());
            }
            if (g_stopRequested) result.details += L" (stopped by user)";

            if (result.outcome == Outcome::Pass) ++pass;
            else if (result.outcome == Outcome::Skip) ++skip;
            else ++fail;
            Log(L"--- [%d] %s: %s (%.1f s) %s", iteration, test.name, OutcomeName(result.outcome), seconds,
                result.details.c_str());
            if (ctx.modes)
                Log(L"Display modes: window %.1f FPS (%.0f s), full screen %.1f FPS (%.0f s), %d switch(es), "
                    L"worst frame gap within 1 s of a switch %.0f ms", modes.Fps(0), modes.seconds[0], modes.Fps(1),
                    modes.seconds[1], modes.switches, modes.maxSwitchGapMs);
            Log_Result(iteration, test.name, result.outcome, seconds, result.work, result.details, ctx.modes);
        }
    } while (loopEnd && !g_stopRequested && !crashed && GetTickCount64() < loopEnd);

    // Display event 4101 can be logged a moment after recovery; check the whole run once more.
    Sleep(2000);
    std::wstring tdrError;
    int lateTdr = CountTdrEvents(runStartUtc, tdrError) - tdrTotal;
    if (lateTdr > 0) {
        ++fail;
        std::wstring details = Format(L"TDR detected after the tests finished (%d x Display event 4101)", lateTdr);
        Log(L"%s", details.c_str());
        Log_Result(iteration, L"Run", Outcome::Fail, 0, 0, details);
    }

    int exitCode = (fail || crashed) ? kExitFail : (g_stopRequested ? kExitStopped : kExitPass);
    Log(L"===== Run finished: %s - %d pass, %d fail, %d skip, %d iteration(s), %.1f min =====",
        exitCode == kExitPass ? L"PASS" : (exitCode == kExitStopped ? L"STOPPED" : L"FAIL"), pass, fail, skip,
        iteration, (GetTickCount64() - runStart) / 60000.0);
    Log(L"Log: %s", Log_LogPath().c_str());
    Log(L"Results: %s", Log_ResultPath().c_str());
    g_loopEnd = 0;
    PostText(WM_APP_STATUS, Format(L"Finished: %d pass, %d fail, %d skip", pass, fail, skip));
    PostMessageW(g_main, WM_APP_DONE, static_cast<WPARAM>(exitCode), 0);
}

// ---------------------------------------------------------------- UI

void UpdateRunStatus() {
    if (g_stopRequested) return;
    const ULONGLONG loopEnd = g_loopEnd.load();
    const ULONGLONG now = GetTickCount64();
    const ULONGLONG seconds = now < loopEnd ? (loopEnd - now + 999) / 1000 : 0;
    const std::wstring text = loopEnd
        ? Format(L"%s  (%llu s left)", g_runStatus.c_str(), static_cast<unsigned long long>(seconds))
        : g_runStatus;
    SetWindowTextW(g_status, text.c_str());
}

void UpdateFpsOverlay() {
    if (!g_overlay || g_stopRequested) return;
    const uint64_t frames = g_frames.load(std::memory_order_relaxed);
    const ULONGLONG now = GetTickCount64();
    if (!g_overlayTick) {
        if (frames) {
            g_overlayFrames = frames;
            g_overlayTick = now;
        }
        return;
    }
    const ULONGLONG elapsed = now - g_overlayTick;
    if (elapsed < 1000) return;
    const double fps = (frames - g_overlayFrames) * 1000.0 / elapsed;
    const std::wstring text = Format(L"FPS: %.1f", fps);
    SetWindowTextW(g_overlay, text.c_str());
    g_overlayFrames = frames;
    g_overlayTick = now;
}

void Layout();

// -Toggle full screen shows only the rendering: the toolbar, log and system information are hidden and the
// render host loses its border, so the render surface covers the whole monitor (Layout()).
void ShowRenderOnly(bool renderOnly) {
    for (HWND c : {g_label, g_combo, g_run, g_stop, g_status, g_log, g_sysinfo})
        ShowWindow(c, renderOnly ? SW_HIDE : SW_SHOW);
    const LONG_PTR ex = GetWindowLongPtrW(g_host, GWL_EXSTYLE);
    SetWindowLongPtrW(g_host, GWL_EXSTYLE, renderOnly ? ex & ~WS_EX_CLIENTEDGE : ex | WS_EX_CLIENTEDGE);
    SetWindowPos(g_host, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
}

// -Toggle: borderless full screen on the window's monitor, then back to the saved window placement.
void ToggleFullScreen() {
    const LONG style = GetWindowLongW(g_main, GWL_STYLE);
    if (!g_fullScreen) {
        MONITORINFO mi{sizeof(mi)};
        if (!GetWindowPlacement(g_main, &g_windowedPlacement) ||
            !GetMonitorInfoW(MonitorFromWindow(g_main, MONITOR_DEFAULTTOPRIMARY), &mi)) {
            Log(L"WARNING: full screen toggle skipped (Win32 error %lu)", GetLastError());
            return;
        }
        g_fullScreen = true;
        ++g_toggleCount; // before the resize, so render threads attribute the next frames to the new mode
        ShowRenderOnly(true);
        SetWindowLongW(g_main, GWL_STYLE, style & ~WS_OVERLAPPEDWINDOW);
        SetWindowPos(g_main, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    } else {
        g_fullScreen = false;
        ++g_toggleCount;
        ShowRenderOnly(false);
        SetWindowLongW(g_main, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
        SetWindowPlacement(g_main, &g_windowedPlacement);
        SetWindowPos(g_main, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
    Layout();
    RECT host{};
    GetClientRect(g_host, &host);
    Log(L"Display mode: %s (toggle %d), render area %ldx%ld", g_fullScreen ? L"full screen" : L"window", g_toggleCount.load(),
        host.right, host.bottom);
}

void UpdateButtons() {
    EnableWindow(g_combo, !g_running && !g_opts.stress);
    EnableWindow(g_run, !g_running && !g_opts.stress);
    EnableWindow(g_stop, g_running);
}

void StartRun(std::vector<int> tests, int loopMinutes) {
    if (g_worker.joinable()) g_worker.join();
    g_running = true;
    g_stopRequested = false;
    g_loopEnd = 0;
    g_runStatus.clear();
    UpdateButtons();
    g_worker = std::thread(WorkerMain, std::move(tests), loopMinutes);
    if (loopMinutes && !SetTimer(g_main, kCountdownTimer, 1000, nullptr))
        Log(L"WARNING: countdown timer could not be started (Win32 error %lu)", GetLastError());
}

std::vector<int> AllTests() {
    std::vector<int> all;
    for (int i = 0; i < static_cast<int>(_countof(kTests)); ++i) all.push_back(i);
    return all;
}

void AppendLog(const std::wstring& line) {
    int length = GetWindowTextLengthW(g_log);
    if (length > 2000000) {
        SetWindowTextW(g_log, L"");
        length = 0;
    }
    std::wstring text = ToCrLf(line) + L"\r\n";
    SendMessageW(g_log, EM_SETSEL, length, length);
    SendMessageW(g_log, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(text.c_str()));
}

void Layout() {
    RECT rc;
    GetClientRect(g_main, &rc);
    int width = rc.right, height = rc.bottom;
    int m = S(8), barH = S(26);
    int infoW = (std::min)(S(460), width / 2);
    int leftW = (std::max)(0, width - infoW - 3 * m);
    int x = m, y = m;
    MoveWindow(g_label, x, y + S(5), S(34), S(20), TRUE);
    x += S(38);
    MoveWindow(g_combo, x, y, S(170), S(200), TRUE);
    x += S(178);
    MoveWindow(g_run, x, y, S(80), barH, TRUE);
    x += S(88);
    MoveWindow(g_stop, x, y, S(80), barH, TRUE);
    x += S(92);
    MoveWindow(g_status, x, y + S(5), (std::max)(0, m + leftW - x), S(20), TRUE);

    int top = y + barH + m;
    int available = (std::max)(0, height - top - m);
    int hostH = available * 3 / 5;
    if (g_fullScreen) {
        MoveWindow(g_host, 0, 0, width, height, TRUE);
    } else {
        MoveWindow(g_host, m, top, leftW, hostH, TRUE);
        MoveWindow(g_log, m, top + hostH + m, leftW, (std::max)(0, available - hostH - m), TRUE);
        MoveWindow(g_sysinfo, width - infoW - m, m, infoW, (std::max)(0, height - 2 * m), TRUE);
    }
    if (g_render) {
        RECT host;
        GetClientRect(g_host, &host);
        MoveWindow(g_render, 0, 0, host.right, host.bottom, TRUE);
    }
    if (g_overlay) {
        RECT host;
        GetWindowRect(g_host, &host);
        MapWindowPoints(HWND_DESKTOP, g_main, reinterpret_cast<POINT*>(&host), 2);
        SetWindowPos(g_overlay, HWND_TOP, (std::max)(host.left + m, host.right - S(180) - m), host.top + m,
                     S(180), S(28), SWP_NOACTIVATE);
    }
}

void CreateControls(HWND hwnd) {
    auto make = [hwnd](const wchar_t* cls, const wchar_t* text, DWORD style, int id, DWORD exStyle = 0) {
        return CreateWindowExW(exStyle, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, hwnd,
                               reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_inst, nullptr);
    };
    g_label = make(L"STATIC", L"Test:", 0, IDC_LABEL);
    g_combo = make(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | WS_TABSTOP | WS_VSCROLL, IDC_COMBO);
    g_run = make(L"BUTTON", L"Run", BS_DEFPUSHBUTTON | WS_TABSTOP, IDC_RUN);
    g_stop = make(L"BUTTON", L"Stop", BS_PUSHBUTTON | WS_TABSTOP, IDC_STOP);
    g_status = make(L"STATIC", L"Idle", SS_LEFTNOWORDWRAP | SS_ENDELLIPSIS, IDC_STATUS);
    g_host = make(L"GraphicsTestHost", L"", WS_CLIPCHILDREN, 0, WS_EX_CLIENTEDGE);
    DWORD editStyle = ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL;
    g_log = make(L"EDIT", L"", editStyle | ES_AUTOHSCROLL | WS_HSCROLL, IDC_LOG, WS_EX_CLIENTEDGE);
    g_sysinfo = make(L"EDIT", L"Collecting system information...", editStyle, IDC_SYSINFO, WS_EX_CLIENTEDGE);
    SendMessageW(g_log, EM_SETLIMITTEXT, 0, 0);

    for (HWND c : {g_label, g_combo, g_run, g_stop, g_status})
        SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(g_uiFont), TRUE);
    for (HWND c : {g_log, g_sysinfo}) SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(g_monoFont), TRUE);

    SendMessageW(g_combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"All tests"));
    for (const TestEntry& t : kTests) SendMessageW(g_combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(t.name));
    SendMessageW(g_combo, CB_SETCURSEL, 0, 0);
    UpdateButtons();
}

LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        g_main = hwnd;
        CreateControls(hwnd);
        return 0;
    case WM_SIZE:
        Layout();
        return 0;
    case WM_GETMINMAXINFO:
        reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize = {S(900), S(560)};
        return 0;
    case WM_TIMER:
        if (wp == kCountdownTimer) {
            if (g_running) UpdateRunStatus();
            return 0;
        }
        if (wp == kOverlayTimer) {
            UpdateFpsOverlay();
            return 0;
        }
        if (wp == kToggleTimer) {
            ToggleFullScreen();
            return 0;
        }
        break;
    case WM_CTLCOLORSTATIC:
        if (g_overlay && reinterpret_cast<HWND>(lp) == g_overlay) {
            HDC dc = reinterpret_cast<HDC>(wp);
            SetTextColor(dc, RGB(255, 255, 255));
            SetBkColor(dc, RGB(0, 0, 0));
            return reinterpret_cast<LRESULT>(GetStockObject(BLACK_BRUSH));
        }
        break;
    case WM_COMMAND:
        if (LOWORD(wp) == IDC_RUN && !g_running) {
            int selection = static_cast<int>(SendMessageW(g_combo, CB_GETCURSEL, 0, 0));
            StartRun(selection <= 0 ? AllTests() : std::vector<int>{selection - 1}, 0);
        } else if (LOWORD(wp) == IDC_STOP && g_running) {
            g_stopRequested = true;
            KillTimer(hwnd, kCountdownTimer);
            SetWindowTextW(g_status, L"Stopping...");
        }
        return 0;
    case WM_APP_LOG:
    case WM_APP_STATUS: {
        auto* text = reinterpret_cast<std::wstring*>(lp);
        if (msg == WM_APP_LOG) AppendLog(*text);
        else {
            g_runStatus = *text;
            UpdateRunStatus();
        }
        delete text;
        return 0;
    }
    case WM_APP_CREATE_RENDER: {
        RECT host;
        GetClientRect(g_host, &host);
        g_render = CreateWindowExW(0, L"GraphicsTestRender", L"", WS_CHILD | WS_VISIBLE, 0, 0, host.right,
                                   host.bottom, g_host, nullptr, g_inst, nullptr);
        g_frames.store(0, std::memory_order_relaxed);
        g_overlayFrames = 0;
        g_overlayTick = 0;
        if (g_opts.overlay) {
            g_overlay = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT, L"STATIC", L"FPS: --",
                                        WS_CHILD | WS_VISIBLE | SS_CENTER | SS_CENTERIMAGE,
                                        0, 0, S(180), S(28), g_main,
                                        reinterpret_cast<HMENU>(IDC_FPS), g_inst, nullptr);
            if (!g_overlay) {
                Log(L"ERROR: FPS overlay creation failed (Win32 error %lu)", GetLastError());
            } else {
                SendMessageW(g_overlay, WM_SETFONT, reinterpret_cast<WPARAM>(g_monoFont), TRUE);
                if (!SetLayeredWindowAttributes(g_overlay, 0, 230, LWA_ALPHA))
                    Log(L"ERROR: FPS overlay composition failed (Win32 error %lu)", GetLastError());
                Layout();
                if (!SetTimer(hwnd, kOverlayTimer, 250, nullptr)) {
                    Log(L"ERROR: FPS overlay timer failed (Win32 error %lu)", GetLastError());
                    SetWindowTextW(g_overlay, L"FPS: timer error");
                }
            }
        }
        return reinterpret_cast<LRESULT>(g_render);
    }
    case WM_APP_DESTROY_RENDER:
        KillTimer(hwnd, kOverlayTimer);
        if (g_overlay) DestroyWindow(g_overlay);
        g_overlay = nullptr;
        DestroyWindow(reinterpret_cast<HWND>(lp));
        g_render = nullptr;
        return 0;
    case WM_APP_DONE:
        KillTimer(hwnd, kCountdownTimer);
        g_running = false;
        if (g_worker.joinable()) g_worker.join();
        g_exitCode = static_cast<int>(wp);
        SetWindowTextW(g_status, g_runStatus.c_str());
        UpdateButtons();
        if (g_opts.stress || g_closePending) DestroyWindow(hwnd);
        return 0;
    case WM_CLOSE:
        if (g_running) {
            // Let the current test stop cleanly; the window closes on WM_APP_DONE.
            g_closePending = true;
            g_stopRequested = true;
            KillTimer(hwnd, kCountdownTimer);
            SetWindowTextW(g_status, L"Stopping...");
            return 0;
        }
        break;
    case WM_DESTROY:
        KillTimer(hwnd, kToggleTimer);
        Log_SetWindow(nullptr);
        PostQuitMessage(g_exitCode);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

bool RegisterClasses() {
    WNDCLASSEXW wc{sizeof(wc)};
    wc.hInstance = g_inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);

    wc.lpfnWndProc = MainWndProc;
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"GraphicsTestMain";
    if (!RegisterClassExW(&wc)) return false;

    wc.lpfnWndProc = DefWindowProcW;
    wc.hIcon = nullptr;
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    wc.lpszClassName = L"GraphicsTestHost";
    if (!RegisterClassExW(&wc)) return false;

    wc.style = CS_OWNDC; // required for OpenGL
    wc.lpszClassName = L"GraphicsTestRender";
    return RegisterClassExW(&wc) != 0;
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    g_inst = instance;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);
    g_dpi = GetDpiForSystem();

    g_opts = ParseArgs();
    if (!g_opts.error.empty()) {
        ShowMessage(g_opts.error + L"\n\n" + kUsage, true);
        return kExitBadArgs;
    }
    if (g_opts.help) {
        ShowMessage(kUsage, false);
        return kExitPass;
    }
    // Before anything loads vulkan-1.dll (the system information below already creates a Vulkan instance).
    if (g_opts.vulkanNoDozen) {
        SetEnvironmentVariableW(L"VK_LOADER_DRIVERS_DISABLE", L"*dzn*");
        SetEnvironmentVariableW(L"VK_LOADER_LAYERS_DISABLE", L"VK_LAYER_MSFT_driver_sorting,*dzn*,*dozen*");
    }
    g_vulkanKeepLoaded = g_opts.vulkanKeepLoaded;

    std::wstring error;
    if (!Log_Init(error)) {
        ShowMessage(error, true);
        return kExitFail;
    }
    SetUnhandledExceptionFilter(UnhandledFilter);

    g_uiFont = CreateFontW(-MulDiv(9, g_dpi, 72), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY,
                           0, L"Segoe UI");
    g_monoFont = CreateFontW(-MulDiv(9, g_dpi, 72), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                             CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");
    if (!RegisterClasses()) {
        ShowMessage(L"RegisterClass failed", true);
        return kExitFail;
    }
    std::wstring title = g_opts.stress ? L"GraphicsTest - Stress" : L"GraphicsTest";
    HWND hwnd = CreateWindowExW(0, L"GraphicsTestMain", title.c_str(), WS_OVERLAPPEDWINDOW, CW_USEDEFAULT,
                                CW_USEDEFAULT, S(1280), S(800), nullptr, nullptr, instance, nullptr);
    if (!hwnd) {
        ShowMessage(L"CreateWindow failed", true);
        return kExitFail;
    }
    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);
    Log_SetWindow(hwnd);

    std::wstring args = GetCommandLineW();
    Log(L"GraphicsTest started. Command line: %s", args.c_str());
    std::wstring info = CollectSystemInfo();
    SetWindowTextW(g_sysinfo, ToCrLf(info).c_str());
    Log(L"System information:\n%s", info.c_str());

    if (g_opts.toggle) {
        if (SetTimer(hwnd, kToggleTimer, kToggleMs, nullptr))
            Log(L"Toggle: switching between full screen and window mode every %u seconds", kToggleMs / 1000);
        else
            Log(L"ERROR: toggle timer could not be started (Win32 error %lu)", GetLastError());
    }
    if (g_opts.stress) StartRun(g_opts.tests.empty() ? AllTests() : g_opts.tests, g_opts.loopMinutes);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (g_worker.joinable()) g_worker.join();
    return g_exitCode;
}
