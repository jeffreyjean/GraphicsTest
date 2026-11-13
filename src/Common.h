#pragma once

#include <windows.h>
#include <dxgi1_6.h>
#include <d3dcommon.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <string>

using Microsoft::WRL::ComPtr;

// Messages posted/sent to the main window.
constexpr UINT WM_APP_LOG = WM_APP + 1;            // lParam: std::wstring* (receiver deletes)
constexpr UINT WM_APP_STATUS = WM_APP + 2;         // lParam: std::wstring* (receiver deletes)
constexpr UINT WM_APP_CREATE_RENDER = WM_APP + 3;  // returns HWND of a new render window
constexpr UINT WM_APP_DESTROY_RENDER = WM_APP + 4; // lParam: HWND
constexpr UINT WM_APP_DONE = WM_APP + 5;           // wParam: exit code

enum class Outcome { Pass, Fail, Skip };

struct TestContext {
    HWND hwnd;                       // window the test renders into
    ULONGLONG deadlineTick;          // GetTickCount64() value at which the test should stop
    const std::atomic<bool>* stop;   // user/close requested stop
    std::atomic<uint64_t>* frames = nullptr;

    bool ShouldContinue() const { return !stop->load() && GetTickCount64() < deadlineTick; }
    void FramePresented() const {
        if (frames) frames->fetch_add(1, std::memory_order_relaxed);
    }
};

struct TestResult {
    Outcome outcome = Outcome::Fail;
    std::wstring details;
    uint64_t work = 0; // frames rendered or compute passes verified
};

using TestFn = TestResult (*)(TestContext&);

TestResult RunD3D12(TestContext& ctx);
TestResult RunD3D11(TestContext& ctx);
TestResult RunOpenCL(TestContext& ctx);
TestResult RunOpenGL(TestContext& ctx);
TestResult RunVulkan(TestContext& ctx);

inline TestResult Failed(std::wstring details) {
    TestResult r;
    r.outcome = Outcome::Fail;
    r.details = std::move(details);
    return r;
}

inline TestResult Skipped(std::wstring details) {
    TestResult r;
    r.outcome = Outcome::Skip;
    r.details = std::move(details);
    return r;
}

// Log.cpp
std::wstring Format(const wchar_t* fmt, ...);
std::wstring FormatV(const wchar_t* fmt, va_list args);
std::wstring Widen(const char* text);
std::wstring HrToString(HRESULT hr);
const wchar_t* OutcomeName(Outcome outcome);
std::wstring FileStamp();
bool Log_Init(std::wstring& error);
void Log_SetWindow(HWND hwnd);
void Log(const wchar_t* fmt, ...);
void Log_Result(int iteration, const wchar_t* test, Outcome outcome, double seconds, uint64_t work,
                const std::wstring& details);
const std::wstring& Log_Dir();
const std::wstring& Log_LogPath();
const std::wstring& Log_ResultPath();

// SystemInfo.cpp
std::wstring CollectSystemInfo();
HRESULT PickHardwareAdapter(IDXGIFactory1* factory, IDXGIAdapter1** adapter);
std::wstring AdapterSummary(IDXGIAdapter1* adapter);
int CountTdrEvents(const FILETIME& sinceUtc, std::wstring& error); // -1 on query failure

// TestD3D11.cpp
HRESULT CompileShader(const char* entry, const char* target, ID3DBlob** blob, std::wstring& error);

// TestOpenCL.cpp / TestOpenGL.cpp / TestVulkan.cpp
std::wstring OpenClSummary();
std::wstring OpenGlSummary();
std::wstring VulkanSummary();
