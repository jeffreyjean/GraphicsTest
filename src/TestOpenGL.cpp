#include "Common.h"

#include <gl/GL.h>

#include <cmath>

namespace {
constexpr GLenum kGlContextLost = 0x0507;

struct GlContext {
    HWND hwnd = nullptr;
    HDC dc = nullptr;
    HGLRC rc = nullptr;
    ~GlContext() {
        if (rc) {
            wglMakeCurrent(nullptr, nullptr);
            wglDeleteContext(rc);
        }
        if (dc) ReleaseDC(hwnd, dc);
    }
};

bool CreateGl(HWND hwnd, GlContext& gl, bool& accelerated, std::wstring& error) {
    gl.hwnd = hwnd;
    gl.dc = GetDC(hwnd);
    PIXELFORMATDESCRIPTOR pfd{};
    pfd.nSize = sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 24;
    pfd.iLayerType = PFD_MAIN_PLANE;
    int format = ChoosePixelFormat(gl.dc, &pfd);
    if (!format || !SetPixelFormat(gl.dc, format, &pfd)) {
        error = Format(L"Set pixel format failed (error %lu)", GetLastError());
        return false;
    }
    DescribePixelFormat(gl.dc, format, sizeof(pfd), &pfd);
    accelerated = !(pfd.dwFlags & PFD_GENERIC_FORMAT) || (pfd.dwFlags & PFD_GENERIC_ACCELERATED);
    gl.rc = wglCreateContext(gl.dc);
    if (!gl.rc || !wglMakeCurrent(gl.dc, gl.rc)) {
        error = Format(L"wglCreateContext/wglMakeCurrent failed (error %lu)", GetLastError());
        return false;
    }
    return true;
}

std::wstring GlString(GLenum name) {
    const char* s = reinterpret_cast<const char*>(glGetString(name));
    return s ? Widen(s) : L"(null)";
}

bool IsSoftware(bool accelerated, const std::wstring& renderer) {
    return !accelerated || renderer.find(L"GDI Generic") != std::wstring::npos;
}
} // namespace

std::wstring OpenGlSummary() {
    HWND hwnd = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 16, 16, nullptr, nullptr,
                                GetModuleHandleW(nullptr), nullptr);
    std::wstring s;
    {
        GlContext gl;
        bool accelerated = false;
        std::wstring error;
        if (!CreateGl(hwnd, gl, accelerated, error)) {
            s = L"  " + error + L"\n";
        } else {
            std::wstring renderer = GlString(GL_RENDERER);
            s = L"  Vendor   : " + GlString(GL_VENDOR) + L"\n  Renderer : " + renderer + L"\n  Version  : " +
                GlString(GL_VERSION) + L"\n  GPU accel: " +
                (IsSoftware(accelerated, renderer) ? L"NO (software renderer)" : L"Yes") + L"\n";
        }
    }
    DestroyWindow(hwnd);
    return s;
}

TestResult RunOpenGL(TestContext& ctx) {
    GlContext gl;
    bool accelerated = false;
    std::wstring error;
    if (!CreateGl(ctx.hwnd, gl, accelerated, error)) return Failed(error);

    std::wstring renderer = GlString(GL_RENDERER);
    std::wstring info = GlString(GL_VENDOR) + L" / " + renderer + L" / GL " + GlString(GL_VERSION);
    Log(L"OpenGL: %s", info.c_str());
    if (IsSoftware(accelerated, renderer))
        return Failed(L"OpenGL is not running on the GPU (software renderer): " + info);

    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    TestResult result;
    ULONGLONG start = GetTickCount64();
    while (ctx.ShouldContinue()) {
        float t = (GetTickCount64() - start) / 1000.0f;
        RECT rc;
        GetClientRect(ctx.hwnd, &rc);
        glViewport(0, 0, rc.right, rc.bottom);
        glClearColor(0.05f, 0.05f, 0.1f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        glMatrixMode(GL_MODELVIEW);
        // Many overlapping blended triangles: fill-rate / blending load.
        for (int layer = 0; layer < 64; ++layer) {
            float scale = 1.0f - layer / 80.0f;
            float phase = t + layer * 0.1f;
            glLoadIdentity();
            glRotatef(t * 30.0f + layer * 5.625f, 0, 0, 1);
            glScalef(scale, scale, 1);
            glBegin(GL_TRIANGLES);
            glColor4f(0.5f + 0.5f * std::sin(phase), 0.2f, 0.8f, 0.25f);
            glVertex2f(0.0f, 1.4f);
            glColor4f(0.2f, 0.5f + 0.5f * std::sin(phase * 1.3f), 0.3f, 0.25f);
            glVertex2f(-1.3f, -0.8f);
            glColor4f(0.9f, 0.6f, 0.5f + 0.5f * std::cos(phase), 0.25f);
            glVertex2f(1.3f, -0.8f);
            glEnd();
        }
        if (!SwapBuffers(gl.dc)) return Failed(Format(L"SwapBuffers failed (error %lu); %s", GetLastError(), info.c_str()));
        GLenum glError = glGetError();
        if (glError != GL_NO_ERROR)
            return Failed(Format(L"glGetError 0x%04X%s; %s", glError,
                                 glError == kGlContextLost ? L" (GL_CONTEXT_LOST - TDR)" : L"", info.c_str()));
        ++result.work;
        ctx.FramePresented();
    }
    glFinish();

    double seconds = (GetTickCount64() - start) / 1000.0;
    result.outcome = Outcome::Pass;
    result.details = Format(L"%s; %llu frames, %.1f FPS", info.c_str(), static_cast<unsigned long long>(result.work),
                            seconds > 0 ? result.work / seconds : 0.0);
    return result;
}
