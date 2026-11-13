#include "Common.h"

#include <cmath>
#include <random>
#include <vector>

// OpenCL is loaded dynamically from the GPU driver's OpenCL.dll (ICD loader), so the
// app builds without the OpenCL SDK and still runs on machines without an OpenCL runtime.
namespace {
using cl_int = int32_t;
using cl_uint = uint32_t;
using cl_bitfield = uint64_t;
using cl_platform_id = struct _cl_platform_id*;
using cl_device_id = struct _cl_device_id*;
using cl_context = struct _cl_context*;
using cl_command_queue = struct _cl_command_queue*;
using cl_mem = struct _cl_mem*;
using cl_program = struct _cl_program*;
using cl_kernel = struct _cl_kernel*;
using cl_event = struct _cl_event*;
using cl_context_properties = intptr_t;

constexpr cl_int CL_SUCCESS = 0;
constexpr cl_bitfield CL_DEVICE_TYPE_GPU = 1 << 2;
constexpr cl_uint CL_PLATFORM_VERSION = 0x0901;
constexpr cl_uint CL_PLATFORM_NAME = 0x0902;
constexpr cl_uint CL_DEVICE_NAME = 0x102B;
constexpr cl_uint CL_DRIVER_VERSION = 0x102D;
constexpr cl_uint CL_DEVICE_VERSION = 0x102F;
constexpr cl_uint CL_PROGRAM_BUILD_LOG = 0x1183;
constexpr cl_bitfield CL_MEM_WRITE_ONLY = 1 << 1;
constexpr cl_bitfield CL_MEM_READ_ONLY = 1 << 2;
constexpr cl_bitfield CL_MEM_COPY_HOST_PTR = 1 << 5;
constexpr cl_uint CL_TRUE = 1;

#define CLAPI __stdcall
struct ClApi {
    HMODULE dll = nullptr;
    cl_int(CLAPI* GetPlatformIDs)(cl_uint, cl_platform_id*, cl_uint*);
    cl_int(CLAPI* GetPlatformInfo)(cl_platform_id, cl_uint, size_t, void*, size_t*);
    cl_int(CLAPI* GetDeviceIDs)(cl_platform_id, cl_bitfield, cl_uint, cl_device_id*, cl_uint*);
    cl_int(CLAPI* GetDeviceInfo)(cl_device_id, cl_uint, size_t, void*, size_t*);
    cl_context(CLAPI* CreateContext)(const cl_context_properties*, cl_uint, const cl_device_id*, void*, void*, cl_int*);
    cl_command_queue(CLAPI* CreateCommandQueue)(cl_context, cl_device_id, cl_bitfield, cl_int*);
    cl_mem(CLAPI* CreateBuffer)(cl_context, cl_bitfield, size_t, void*, cl_int*);
    cl_program(CLAPI* CreateProgramWithSource)(cl_context, cl_uint, const char**, const size_t*, cl_int*);
    cl_int(CLAPI* BuildProgram)(cl_program, cl_uint, const cl_device_id*, const char*, void*, void*);
    cl_int(CLAPI* GetProgramBuildInfo)(cl_program, cl_device_id, cl_uint, size_t, void*, size_t*);
    cl_kernel(CLAPI* CreateKernel)(cl_program, const char*, cl_int*);
    cl_int(CLAPI* SetKernelArg)(cl_kernel, cl_uint, size_t, const void*);
    cl_int(CLAPI* EnqueueNDRangeKernel)(cl_command_queue, cl_kernel, cl_uint, const size_t*, const size_t*,
                                        const size_t*, cl_uint, const cl_event*, cl_event*);
    cl_int(CLAPI* EnqueueReadBuffer)(cl_command_queue, cl_mem, cl_uint, size_t, size_t, void*, cl_uint,
                                     const cl_event*, cl_event*);
    cl_int(CLAPI* Finish)(cl_command_queue);
    cl_int(CLAPI* ReleaseMemObject)(cl_mem);
    cl_int(CLAPI* ReleaseKernel)(cl_kernel);
    cl_int(CLAPI* ReleaseProgram)(cl_program);
    cl_int(CLAPI* ReleaseCommandQueue)(cl_command_queue);
    cl_int(CLAPI* ReleaseContext)(cl_context);

    bool Load(std::wstring& error) {
        dll = LoadLibraryW(L"OpenCL.dll");
        if (!dll) {
            error = L"OpenCL.dll not found (no OpenCL runtime installed)";
            return false;
        }
#define CL_LOAD(name)                                                                  \
    name = reinterpret_cast<decltype(name)>(GetProcAddress(dll, "cl" #name));          \
    if (!name) {                                                                        \
        error = L"OpenCL.dll is missing cl" + Widen(#name);                             \
        return false;                                                                   \
    }
        CL_LOAD(GetPlatformIDs) CL_LOAD(GetPlatformInfo) CL_LOAD(GetDeviceIDs) CL_LOAD(GetDeviceInfo)
        CL_LOAD(CreateContext) CL_LOAD(CreateCommandQueue) CL_LOAD(CreateBuffer) CL_LOAD(CreateProgramWithSource)
        CL_LOAD(BuildProgram) CL_LOAD(GetProgramBuildInfo) CL_LOAD(CreateKernel) CL_LOAD(SetKernelArg)
        CL_LOAD(EnqueueNDRangeKernel) CL_LOAD(EnqueueReadBuffer) CL_LOAD(Finish) CL_LOAD(ReleaseMemObject)
        CL_LOAD(ReleaseKernel) CL_LOAD(ReleaseProgram) CL_LOAD(ReleaseCommandQueue) CL_LOAD(ReleaseContext)
#undef CL_LOAD
        return true;
    }

    ~ClApi() {
        if (dll) FreeLibrary(dll);
    }
};

struct ClDevice {
    cl_device_id id;
    std::wstring platform, platformVersion, name, driver, version;
};

template <typename Fn, typename Handle>
std::wstring InfoString(Fn fn, Handle handle, cl_uint param) {
    size_t size = 0;
    if (fn(handle, param, 0, nullptr, &size) != CL_SUCCESS || size == 0) return L"";
    std::string s(size, '\0');
    fn(handle, param, size, s.data(), nullptr);
    return Widen(s.c_str());
}

std::vector<ClDevice> EnumerateGpus(ClApi& cl) {
    std::vector<ClDevice> result;
    cl_uint platformCount = 0;
    if (cl.GetPlatformIDs(0, nullptr, &platformCount) != CL_SUCCESS || platformCount == 0) return result;
    std::vector<cl_platform_id> platforms(platformCount);
    cl.GetPlatformIDs(platformCount, platforms.data(), nullptr);
    for (cl_platform_id p : platforms) {
        cl_uint deviceCount = 0;
        if (cl.GetDeviceIDs(p, CL_DEVICE_TYPE_GPU, 0, nullptr, &deviceCount) != CL_SUCCESS || deviceCount == 0)
            continue;
        std::vector<cl_device_id> devices(deviceCount);
        cl.GetDeviceIDs(p, CL_DEVICE_TYPE_GPU, deviceCount, devices.data(), nullptr);
        for (cl_device_id d : devices) {
            result.push_back({d, InfoString(cl.GetPlatformInfo, p, CL_PLATFORM_NAME),
                              InfoString(cl.GetPlatformInfo, p, CL_PLATFORM_VERSION),
                              InfoString(cl.GetDeviceInfo, d, CL_DEVICE_NAME),
                              InfoString(cl.GetDeviceInfo, d, CL_DRIVER_VERSION),
                              InfoString(cl.GetDeviceInfo, d, CL_DEVICE_VERSION)});
        }
    }
    return result;
}

// Prefer the vendor's native platform over Microsoft's OpenCLOn12 translation layer.
const ClDevice* PickDevice(const std::vector<ClDevice>& devices) {
    for (const ClDevice& d : devices)
        if (d.platform.find(L"OpenCLOn12") == std::wstring::npos) return &d;
    return devices.empty() ? nullptr : &devices.front();
}

std::wstring ClError(const wchar_t* call, cl_int code) {
    const wchar_t* name = L"";
    switch (code) {
    case -4: name = L" CL_MEM_OBJECT_ALLOCATION_FAILURE"; break;
    case -5: name = L" CL_OUT_OF_RESOURCES"; break;
    case -6: name = L" CL_OUT_OF_HOST_MEMORY"; break;
    case -11: name = L" CL_BUILD_PROGRAM_FAILURE"; break;
    case -36: name = L" CL_INVALID_COMMAND_QUEUE"; break;
    default: break;
    }
    return Format(L"%s failed: %d%s", call, code, name);
}

constexpr char kKernelSource[] = R"(
__kernel void stress(__global const float* a, __global const float* b, __global float* c, int iterations)
{
    int i = get_global_id(0);
    float x = a[i];
    float y = b[i];
    for (int k = 0; k < iterations; ++k)
        x = x * 0.9f + y * 0.1f;
    c[i] = x;
}
)";
constexpr size_t kElements = 1 << 20;
constexpr int kIterations = 256;

struct ClObjects {
    ClApi& cl;
    cl_context context = nullptr;
    cl_command_queue queue = nullptr;
    cl_mem a = nullptr, b = nullptr, c = nullptr;
    cl_program program = nullptr;
    cl_kernel kernel = nullptr;
    ~ClObjects() {
        if (queue) cl.Finish(queue);
        if (kernel) cl.ReleaseKernel(kernel);
        if (program) cl.ReleaseProgram(program);
        for (cl_mem m : {a, b, c})
            if (m) cl.ReleaseMemObject(m);
        if (queue) cl.ReleaseCommandQueue(queue);
        if (context) cl.ReleaseContext(context);
    }
};
} // namespace

std::wstring OpenClSummary() {
    ClApi cl;
    std::wstring error;
    if (!cl.Load(error)) return L"  " + error + L"\n";
    std::vector<ClDevice> devices = EnumerateGpus(cl);
    if (devices.empty()) return L"  No OpenCL GPU device found\n";
    std::wstring s;
    for (const ClDevice& d : devices)
        s += Format(L"  %s\n    Platform : %s\n    Version  : %s\n    Driver   : %s\n", d.name.c_str(),
                    d.platform.c_str(), d.version.c_str(), d.driver.c_str());
    return s;
}

TestResult RunOpenCL(TestContext& ctx) {
    ClApi cl;
    std::wstring error;
    if (!cl.Load(error)) return Skipped(error);
    std::vector<ClDevice> devices = EnumerateGpus(cl);
    const ClDevice* device = PickDevice(devices);
    if (!device) return Skipped(L"No OpenCL GPU device found");
    std::wstring deviceName = Format(L"%s (%s, driver %s)", device->name.c_str(), device->platform.c_str(),
                                     device->driver.c_str());
    Log(L"OpenCL: device %s", deviceName.c_str());

    std::vector<float> a(kElements), b(kElements), expected(kElements), output(kElements);
    std::mt19937 rng(1234);
    std::uniform_real_distribution<float> dist(0.0f, 1.0f);
    for (size_t i = 0; i < kElements; ++i) {
        a[i] = dist(rng);
        b[i] = dist(rng);
        float x = a[i];
        for (int k = 0; k < kIterations; ++k) x = x * 0.9f + b[i] * 0.1f;
        expected[i] = x;
    }

    ClObjects o{cl};
    cl_int err = CL_SUCCESS;
    const size_t bytes = kElements * sizeof(float);
    o.context = cl.CreateContext(nullptr, 1, &device->id, nullptr, nullptr, &err);
    if (err != CL_SUCCESS) return Failed(ClError(L"clCreateContext", err));
    o.queue = cl.CreateCommandQueue(o.context, device->id, 0, &err);
    if (err != CL_SUCCESS) return Failed(ClError(L"clCreateCommandQueue", err));
    o.a = cl.CreateBuffer(o.context, CL_MEM_READ_ONLY | CL_MEM_COPY_HOST_PTR, bytes, a.data(), &err);
    if (err == CL_SUCCESS) o.b = cl.CreateBuffer(o.context, CL_MEM_READ_ONLY | CL_MEM_COPY_HOST_PTR, bytes, b.data(), &err);
    if (err == CL_SUCCESS) o.c = cl.CreateBuffer(o.context, CL_MEM_WRITE_ONLY, bytes, nullptr, &err);
    if (err != CL_SUCCESS) return Failed(ClError(L"clCreateBuffer", err));

    const char* source = kKernelSource;
    o.program = cl.CreateProgramWithSource(o.context, 1, &source, nullptr, &err);
    if (err != CL_SUCCESS) return Failed(ClError(L"clCreateProgramWithSource", err));
    err = cl.BuildProgram(o.program, 1, &device->id, nullptr, nullptr, nullptr);
    if (err != CL_SUCCESS) {
        size_t size = 0;
        cl.GetProgramBuildInfo(o.program, device->id, CL_PROGRAM_BUILD_LOG, 0, nullptr, &size);
        std::string log(size, '\0');
        cl.GetProgramBuildInfo(o.program, device->id, CL_PROGRAM_BUILD_LOG, size, log.data(), nullptr);
        return Failed(ClError(L"clBuildProgram", err) + L": " + Widen(log.c_str()));
    }
    o.kernel = cl.CreateKernel(o.program, "stress", &err);
    if (err != CL_SUCCESS) return Failed(ClError(L"clCreateKernel", err));
    int iterations = kIterations;
    cl.SetKernelArg(o.kernel, 0, sizeof(cl_mem), &o.a);
    cl.SetKernelArg(o.kernel, 1, sizeof(cl_mem), &o.b);
    cl.SetKernelArg(o.kernel, 2, sizeof(cl_mem), &o.c);
    cl.SetKernelArg(o.kernel, 3, sizeof(int), &iterations);

    TestResult result;
    ULONGLONG start = GetTickCount64();
    while (ctx.ShouldContinue()) {
        size_t global = kElements;
        err = cl.EnqueueNDRangeKernel(o.queue, o.kernel, 1, nullptr, &global, nullptr, 0, nullptr, nullptr);
        if (err != CL_SUCCESS) return Failed(ClError(L"clEnqueueNDRangeKernel", err) + L"; " + deviceName);
        err = cl.EnqueueReadBuffer(o.queue, o.c, CL_TRUE, 0, bytes, output.data(), 0, nullptr, nullptr);
        if (err != CL_SUCCESS) return Failed(ClError(L"clEnqueueReadBuffer", err) + L"; " + deviceName);
        for (size_t i = 0; i < kElements; ++i) {
            if (std::fabs(output[i] - expected[i]) > 1e-3f * (std::max)(1.0f, std::fabs(expected[i])))
                return Failed(Format(L"Result mismatch at element %zu: got %f, expected %f; %s", i, output[i],
                                     expected[i], deviceName.c_str()));
        }
        ++result.work;
    }

    double seconds = (GetTickCount64() - start) / 1000.0;
    result.outcome = Outcome::Pass;
    result.details = Format(L"%s; %llu kernel passes verified, %.1f passes/s", deviceName.c_str(),
                            static_cast<unsigned long long>(result.work), seconds > 0 ? result.work / seconds : 0.0);
    return result;
}
