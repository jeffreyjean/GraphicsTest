#include "Common.h"

#include <cstdio>
#include <mutex>
#include <vector>

namespace {
std::mutex g_mutex;
FILE* g_logFile = nullptr;
FILE* g_csvFile = nullptr;
HWND g_window = nullptr;
std::wstring g_dir, g_logPath, g_csvPath;

std::wstring TimeText() {
    SYSTEMTIME st;
    GetLocalTime(&st);
    return Format(L"%04u-%02u-%02u %02u:%02u:%02u.%03u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute,
                  st.wSecond, st.wMilliseconds);
}

bool EnsureDir(const std::wstring& dir) {
    return CreateDirectoryW(dir.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS;
}

void LogLine(const std::wstring& message) {
    std::wstring line = L"[" + TimeText() + L"] " + message;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_logFile) {
            fwprintf(g_logFile, L"%s\n", line.c_str());
            fflush(g_logFile);
        }
    }
    OutputDebugStringW((line + L"\n").c_str());
    if (HWND hwnd = g_window) {
        auto* copy = new std::wstring(line);
        if (!PostMessageW(hwnd, WM_APP_LOG, 0, reinterpret_cast<LPARAM>(copy))) delete copy;
    }
}
} // namespace

std::wstring FormatV(const wchar_t* fmt, va_list args) {
    va_list copy;
    va_copy(copy, args);
    int length = _vscwprintf(fmt, copy);
    va_end(copy);
    if (length <= 0) return L"";
    std::vector<wchar_t> buffer(static_cast<size_t>(length) + 1);
    vswprintf_s(buffer.data(), buffer.size(), fmt, args);
    return std::wstring(buffer.data(), static_cast<size_t>(length));
}

std::wstring Format(const wchar_t* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    std::wstring s = FormatV(fmt, args);
    va_end(args);
    return s;
}

std::wstring Widen(const char* text) {
    if (!text || !*text) return L"";
    int length = MultiByteToWideChar(CP_UTF8, 0, text, -1, nullptr, 0);
    if (length <= 1) return L"";
    std::wstring s(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text, -1, s.data(), length);
    s.resize(static_cast<size_t>(length) - 1);
    return s;
}

std::wstring HrToString(HRESULT hr) {
    const wchar_t* name = nullptr;
    switch (hr) {
    case S_OK: name = L"S_OK"; break;
    case E_FAIL: name = L"E_FAIL"; break;
    case E_INVALIDARG: name = L"E_INVALIDARG"; break;
    case E_OUTOFMEMORY: name = L"E_OUTOFMEMORY"; break;
    case E_NOTIMPL: name = L"E_NOTIMPL"; break;
    case DXGI_ERROR_DEVICE_REMOVED: name = L"DXGI_ERROR_DEVICE_REMOVED"; break;
    case DXGI_ERROR_DEVICE_HUNG: name = L"DXGI_ERROR_DEVICE_HUNG"; break;
    case DXGI_ERROR_DEVICE_RESET: name = L"DXGI_ERROR_DEVICE_RESET"; break;
    case DXGI_ERROR_DRIVER_INTERNAL_ERROR: name = L"DXGI_ERROR_DRIVER_INTERNAL_ERROR"; break;
    case DXGI_ERROR_UNSUPPORTED: name = L"DXGI_ERROR_UNSUPPORTED"; break;
    case DXGI_ERROR_NOT_FOUND: name = L"DXGI_ERROR_NOT_FOUND"; break;
    case DXGI_ERROR_INVALID_CALL: name = L"DXGI_ERROR_INVALID_CALL"; break;
    default: break;
    }
    return name ? Format(L"%s (0x%08X)", name, static_cast<unsigned>(hr)) : Format(L"0x%08X", static_cast<unsigned>(hr));
}

const wchar_t* OutcomeName(Outcome outcome) {
    switch (outcome) {
    case Outcome::Pass: return L"PASS";
    case Outcome::Skip: return L"SKIP";
    default: return L"FAIL";
    }
}

std::wstring FileStamp() {
    SYSTEMTIME st;
    GetLocalTime(&st);
    return Format(L"%04u%02u%02u_%02u%02u%02u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
}

bool Log_Init(std::wstring& error) {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring dir(exe);
    dir = dir.substr(0, dir.find_last_of(L'\\')) + L"\\Logs";
    if (!EnsureDir(dir)) {
        // The exe folder may be read-only (e.g. Program Files); fall back to %TEMP%.
        wchar_t temp[MAX_PATH];
        GetTempPathW(MAX_PATH, temp);
        dir = std::wstring(temp) + L"GraphicsTest";
        EnsureDir(dir);
        dir += L"\\Logs";
        if (!EnsureDir(dir)) {
            error = L"Cannot create log folder " + dir;
            return false;
        }
    }

    std::wstring stamp = FileStamp();
    g_dir = dir;
    g_logPath = dir + L"\\GraphicsTest_" + stamp + L".log";
    g_csvPath = dir + L"\\GraphicsTest_" + stamp + L"_results.csv";
    if (_wfopen_s(&g_logFile, g_logPath.c_str(), L"w, ccs=UTF-8") != 0 ||
        _wfopen_s(&g_csvFile, g_csvPath.c_str(), L"w, ccs=UTF-8") != 0) {
        error = L"Cannot create log files in " + dir;
        return false;
    }
    fwprintf(g_csvFile, L"Timestamp,Iteration,Test,Result,DurationSec,Work,Details,WindowFps,FullScreenFps,Switches,SwitchGapMaxMs\n");
    fflush(g_csvFile);
    return true;
}

void Log_SetWindow(HWND hwnd) { g_window = hwnd; }

void Log(const wchar_t* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    std::wstring message = FormatV(fmt, args);
    va_end(args);
    LogLine(message);
}

void Log_Result(int iteration, const wchar_t* test, Outcome outcome, double seconds, uint64_t work,
                const std::wstring& details, const DisplayModeStats* modes) {
    std::wstring escaped;
    for (wchar_t c : details) {
        if (c == L'"') escaped += L"\"\"";
        else if (c == L'\r' || c == L'\n') escaped += L' ';
        else escaped += c;
    }
    // The -Toggle columns stay empty when the run doesn't toggle.
    const std::wstring toggle = modes ? Format(L"%.1f,%.1f,%d,%.0f", modes->Fps(0), modes->Fps(1), modes->switches,
                                               modes->maxSwitchGapMs)
                                      : L",,,";
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_csvFile) return;
    fwprintf(g_csvFile, L"%s,%d,%s,%s,%.1f,%llu,\"%s\",%s\n", TimeText().c_str(), iteration, test, OutcomeName(outcome),
             seconds, static_cast<unsigned long long>(work), escaped.c_str(), toggle.c_str());
    fflush(g_csvFile);
}

const std::wstring& Log_Dir() { return g_dir; }
const std::wstring& Log_LogPath() { return g_logPath; }
const std::wstring& Log_ResultPath() { return g_csvPath; }
