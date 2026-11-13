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
constexpr cl_bitfield CL_MEM_READ_WRITE = 1 << 0;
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

uint pack(float3 c)
{
    c = clamp(c, 0.0f, 1.0f);
    return ((uint)(c.x * 255.0f) << 16) | ((uint)(c.y * 255.0f) << 8) | (uint)(c.z * 255.0f);
}

// ---- Progressive path tracer (LuxMark-style): Cornell box, mirror/glass/diffuse spheres, area light.
#define MAT_DIFFUSE 0
#define MAT_MIRROR 1
#define MAT_GLASS 2
#define SAMPLES_PER_PASS 1
#define MAX_DEPTH 8

__constant float4 kSpheres[3] = {(float4)(27.0f, 16.5f, 47.0f, 16.5f),
                                 (float4)(73.0f, 16.5f, 78.0f, 16.5f),
                                 (float4)(50.0f, 8.0f, 105.0f, 8.0f)};
__constant int kSphereMat[3] = {MAT_MIRROR, MAT_GLASS, MAT_DIFFUSE};
// Planes: xyz = inward normal, w = offset (dot(n, p) == w).
__constant float4 kPlanes[6] = {(float4)(1.0f, 0.0f, 0.0f, 1.0f),   (float4)(-1.0f, 0.0f, 0.0f, -99.0f),
                                (float4)(0.0f, 0.0f, 1.0f, 0.0f),   (float4)(0.0f, 0.0f, -1.0f, -170.0f),
                                (float4)(0.0f, 1.0f, 0.0f, 0.0f),   (float4)(0.0f, -1.0f, 0.0f, -81.6f)};
__constant float3 kPlaneColor[6] = {(float3)(0.75f, 0.25f, 0.25f), (float3)(0.25f, 0.25f, 0.75f),
                                    (float3)(0.75f, 0.75f, 0.75f), (float3)(0.0f, 0.0f, 0.0f),
                                    (float3)(0.75f, 0.75f, 0.75f), (float3)(0.75f, 0.75f, 0.75f)};

float rnd(uint* s)
{
    *s ^= *s << 13;
    *s ^= *s >> 17;
    *s ^= *s << 5;
    return (*s & 0xFFFFFF) / 16777216.0f;
}

uint hash(uint s)
{
    s = (s ^ 61u) ^ (s >> 16);
    s *= 9u;
    s ^= s >> 4;
    s *= 0x27d4eb2du;
    s ^= s >> 15;
    return s;
}

// Returns 0 = miss, 1 = surface, 2 = light.
int intersect(float3 o, float3 d, float* t, float3* n, float3* albedo, int* mat)
{
    int kind = 0;
    *t = 1e20f;
    for (int i = 0; i < 6; ++i) {
        float3 pn = kPlanes[i].xyz;
        float denom = dot(pn, d);
        if (denom < -1e-6f) {
            float pt = (kPlanes[i].w - dot(pn, o)) / denom;
            if (pt > 1e-3f && pt < *t) { *t = pt; *n = pn; *albedo = kPlaneColor[i]; *mat = MAT_DIFFUSE; kind = 1; }
        }
    }
    for (int i = 0; i < 3; ++i) {
        float3 op = kSpheres[i].xyz - o;
        float b = dot(op, d);
        float det = b * b - dot(op, op) + kSpheres[i].w * kSpheres[i].w;
        if (det < 0.0f) continue;
        det = sqrt(det);
        float st = b - det > 1e-3f ? b - det : b + det;
        if (st > 1e-3f && st < *t) {
            *t = st;
            *n = normalize(o + d * st - kSpheres[i].xyz);
            *mat = kSphereMat[i];
            *albedo = kSphereMat[i] == MAT_DIFFUSE ? (float3)(0.85f, 0.7f, 0.25f) : (float3)(0.999f, 0.999f, 0.999f);
            kind = 1;
        }
    }
    // Small, bright rectangular area light just below the ceiling (slow, LuxMark-like convergence).
    if (d.y > 1e-6f) {
        float lt = (81.5f - o.y) / d.y;
        float3 lp = o + d * lt;
        if (lt > 1e-3f && lt < *t && lp.x > 42.0f && lp.x < 58.0f && lp.z > 80.0f && lp.z < 100.0f) {
            *t = lt;
            kind = 2;
        }
    }
    return kind;
}

float3 radiance(float3 o, float3 d, uint* seed)
{
    float3 result = (float3)(0.0f, 0.0f, 0.0f);
    float3 throughput = (float3)(1.0f, 1.0f, 1.0f);
    for (int depth = 0; depth < MAX_DEPTH; ++depth) {
        float t;
        float3 n, albedo;
        int mat;
        int kind = intersect(o, d, &t, &n, &albedo, &mat);
        if (kind == 0) break;
        if (kind == 2) { result += throughput * (float3)(52.0f, 49.0f, 41.0f); break; }

        float3 p = o + d * t;
        float3 nl = dot(n, d) < 0.0f ? n : -n;
        throughput *= albedo;
        if (depth > 2) { // Russian roulette
            float q = fmax(throughput.x, fmax(throughput.y, throughput.z));
            if (rnd(seed) >= q) break;
            throughput /= q;
        }
        float3 reflected = d - n * 2.0f * dot(n, d);
        if (mat == MAT_DIFFUSE) {
            float r1 = 6.2831853f * rnd(seed), r2 = rnd(seed), r2s = sqrt(r2);
            float3 u = normalize(cross(fabs(nl.x) > 0.1f ? (float3)(0.0f, 1.0f, 0.0f) : (float3)(1.0f, 0.0f, 0.0f), nl));
            float3 v = cross(nl, u);
            d = normalize(u * cos(r1) * r2s + v * sin(r1) * r2s + nl * sqrt(1.0f - r2));
            o = p + nl * 0.01f;
        } else if (mat == MAT_MIRROR) {
            d = reflected;
            o = p + nl * 0.01f;
        } else {
            bool into = dot(n, nl) > 0.0f;
            float nnt = into ? 1.0f / 1.5f : 1.5f, ddn = dot(d, nl);
            float cos2t = 1.0f - nnt * nnt * (1.0f - ddn * ddn);
            if (cos2t < 0.0f) { d = reflected; o = p + nl * 0.01f; continue; }
            float3 tdir = normalize(d * nnt - n * ((into ? 1.0f : -1.0f) * (ddn * nnt + sqrt(cos2t))));
            float r0 = 0.04f, c = 1.0f - (into ? -ddn : dot(tdir, n));
            float re = r0 + (1.0f - r0) * c * c * c * c * c;
            if (rnd(seed) < re) { d = reflected; o = p + nl * 0.01f; }
            else { d = tdir; o = p - nl * 0.01f; }
        }
    }
    return result;
}

__kernel void pathtrace(__global float4* accum, __global uint* out, int w, int h, int frame)
{
    int x = get_global_id(0), y = get_global_id(1);
    if (x >= w || y >= h) return;
    uint seed = hash((uint)(x * 1973 + y * 9277) ^ hash((uint)frame * 26699u)) | 1u;

    float3 camPos = (float3)(50.0f, 52.0f, 295.6f);
    float3 camDir = normalize((float3)(0.0f, -0.042612f, -1.0f));
    float3 cx = (float3)(w * 0.5135f / h, 0.0f, 0.0f);
    float3 cy = normalize(cross(cx, camDir)) * 0.5135f;

    float3 color = (float3)(0.0f, 0.0f, 0.0f);
    for (int s = 0; s < SAMPLES_PER_PASS; ++s) {
        float sx = (x + rnd(&seed)) / w - 0.5f;
        float sy = 0.5f - (y + rnd(&seed)) / h;
        float3 d = normalize(cx * sx + cy * sy + camDir);
        color += radiance(camPos + d * 140.0f, d, &seed);
    }
    int i = y * w + x;
    float4 sum = (frame == 0 ? (float4)(0.0f, 0.0f, 0.0f, 0.0f) : accum[i]) + (float4)(color, (float)SAMPLES_PER_PASS);
    accum[i] = sum;
    out[i] = pack(pow(clamp(sum.xyz / sum.w, 0.0f, 1.0f), (float3)(1.0f / 2.2f)));
}
)";
constexpr size_t kElements = 1 << 20;
constexpr int kIterations = 256;
constexpr int kSamplesPerPass = 1; // must match SAMPLES_PER_PASS in the kernel

struct ClObjects {
    ClApi& cl;
    cl_context context = nullptr;
    cl_command_queue queue = nullptr;
    cl_mem a = nullptr, b = nullptr, c = nullptr, image = nullptr, accum = nullptr;
    cl_program program = nullptr;
    cl_kernel kernel = nullptr, pathtrace = nullptr;
    ~ClObjects() {
        if (queue) cl.Finish(queue);
        for (cl_kernel k : {kernel, pathtrace})
            if (k) cl.ReleaseKernel(k);
        if (program) cl.ReleaseProgram(program);
        for (cl_mem m : {a, b, c, image, accum})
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
    if (err == CL_SUCCESS) o.pathtrace = cl.CreateKernel(o.program, "pathtrace", &err);
    if (err != CL_SUCCESS) return Failed(ClError(L"clCreateKernel", err));
    int iterations = kIterations;
    cl.SetKernelArg(o.kernel, 0, sizeof(cl_mem), &o.a);
    cl.SetKernelArg(o.kernel, 1, sizeof(cl_mem), &o.b);
    cl.SetKernelArg(o.kernel, 2, sizeof(cl_mem), &o.c);
    cl.SetKernelArg(o.kernel, 3, sizeof(int), &iterations);

    // Render at the window size (capped at ~1080p); GDI stretches to the window.
    RECT rc;
    GetClientRect(ctx.hwnd, &rc);
    int width = (std::max)(1, static_cast<int>(rc.right)), height = (std::max)(1, static_cast<int>(rc.bottom));
    double scale = std::sqrt((1920.0 * 1080.0) / (static_cast<double>(width) * height));
    if (scale < 1.0) {
        width = (std::max)(1, static_cast<int>(width * scale));
        height = (std::max)(1, static_cast<int>(height * scale));
    }
    std::vector<uint32_t> pixels(static_cast<size_t>(width) * height);
    const size_t imageBytes = pixels.size() * sizeof(uint32_t);
    o.image = cl.CreateBuffer(o.context, CL_MEM_WRITE_ONLY, imageBytes, nullptr, &err);
    if (err == CL_SUCCESS)
        o.accum = cl.CreateBuffer(o.context, CL_MEM_READ_WRITE, pixels.size() * 4 * sizeof(float), nullptr, &err);
    if (err != CL_SUCCESS) return Failed(ClError(L"clCreateBuffer (image)", err));
    cl.SetKernelArg(o.pathtrace, 0, sizeof(cl_mem), &o.accum);
    cl.SetKernelArg(o.pathtrace, 1, sizeof(cl_mem), &o.image);
    cl.SetKernelArg(o.pathtrace, 2, sizeof(int), &width);
    cl.SetKernelArg(o.pathtrace, 3, sizeof(int), &height);

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
    bmi.bmiHeader.biWidth = width;
    bmi.bmiHeader.biHeight = -height; // top-down rows
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    HDC dc = GetDC(ctx.hwnd);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
    const int bannerY = ctx.frames ? MulDiv(44, static_cast<int>(GetDpiForWindow(ctx.hwnd)), 96) : 8;

    TestResult result;
    ULONGLONG start = GetTickCount64();
    while (ctx.ShouldContinue()) {
        int frame = static_cast<int>(result.work);
        cl.SetKernelArg(o.pathtrace, 4, sizeof(int), &frame);

        size_t global = kElements;
        size_t imageSize[2] = {static_cast<size_t>(width), static_cast<size_t>(height)};
        err = cl.EnqueueNDRangeKernel(o.queue, o.kernel, 1, nullptr, &global, nullptr, 0, nullptr, nullptr);
        if (err == CL_SUCCESS)
            err = cl.EnqueueNDRangeKernel(o.queue, o.pathtrace, 2, nullptr, imageSize, nullptr, 0, nullptr, nullptr);
        if (err != CL_SUCCESS) {
            ReleaseDC(ctx.hwnd, dc);
            return Failed(ClError(L"clEnqueueNDRangeKernel", err) + L"; " + deviceName);
        }
        err = cl.EnqueueReadBuffer(o.queue, o.c, CL_TRUE, 0, bytes, output.data(), 0, nullptr, nullptr);
        if (err == CL_SUCCESS)
            err = cl.EnqueueReadBuffer(o.queue, o.image, CL_TRUE, 0, imageBytes, pixels.data(), 0, nullptr, nullptr);
        if (err != CL_SUCCESS) {
            ReleaseDC(ctx.hwnd, dc);
            return Failed(ClError(L"clEnqueueReadBuffer", err) + L"; " + deviceName);
        }
        for (size_t i = 0; i < kElements; ++i) {
            if (std::fabs(output[i] - expected[i]) > 1e-3f * (std::max)(1.0f, std::fabs(expected[i]))) {
                ReleaseDC(ctx.hwnd, dc);
                return Failed(Format(L"Result mismatch at element %zu: got %f, expected %f; %s", i, output[i],
                                     expected[i], deviceName.c_str()));
            }
        }
        ++result.work;
        double elapsed = (std::max)(0.001, (GetTickCount64() - start) / 1000.0);
        double msamples = static_cast<double>(pixels.size()) * kSamplesPerPass * result.work / 1e6;

        GetClientRect(ctx.hwnd, &rc);
        SetStretchBltMode(dc, COLORONCOLOR);
        StretchDIBits(dc, 0, 0, rc.right, rc.bottom, 0, 0, width, height, pixels.data(), &bmi, DIB_RGB_COLORS,
                      SRCCOPY);
        std::wstring overlay = Format(L"OpenCL path tracer  |  %s  |  %dx%d  |  %llu spp  |  %.2f MSamples/s  |  "
                                      L"compute verified",
                                      device->name.c_str(), width, height,
                                      static_cast<unsigned long long>(result.work) * kSamplesPerPass,
                                      msamples / elapsed);
        TextOutW(dc, 8, bannerY, overlay.c_str(), static_cast<int>(overlay.size()));
        ctx.FramePresented();
    }
    ReleaseDC(ctx.hwnd, dc);

    double seconds = (std::max)(0.001, (GetTickCount64() - start) / 1000.0);
    double score = static_cast<double>(pixels.size()) * kSamplesPerPass * result.work / 1e6 / seconds;
    result.outcome = Outcome::Pass;
    result.details = Format(L"%s; path tracer %dx%d, %llu spp, score %.2f MSamples/s; %llu compute passes verified",
                            deviceName.c_str(), width, height,
                            static_cast<unsigned long long>(result.work) * kSamplesPerPass, score,
                            static_cast<unsigned long long>(result.work));
    return result;
}
