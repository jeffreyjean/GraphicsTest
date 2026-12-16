#include "Common.h"
#include "Scenes.h"

#include <d3d11.h>
#include <d3dcompiler.h>

HRESULT CompileShader(const char* entry, const char* target, ID3DBlob** blob, std::wstring& error) {
    ComPtr<ID3DBlob> errors;
    HRESULT hr = D3DCompile(kSceneShaderHlsl, sizeof(kSceneShaderHlsl) - 1, "SceneShader", nullptr, nullptr, entry,
                            target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, blob, &errors);
    if (FAILED(hr))
        error = Format(L"Shader %hs (%hs) compile failed: %s %hs", entry, target, HrToString(hr).c_str(),
                       errors ? static_cast<const char*>(errors->GetBufferPointer()) : "");
    return hr;
}

TestResult RunD3D11(TestContext& ctx) {
    ComPtr<IDXGIFactory2> factory;
    HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    if (FAILED(hr)) return Failed(L"CreateDXGIFactory1 failed: " + HrToString(hr));

    ComPtr<IDXGIAdapter1> adapter;
    if (FAILED(PickHardwareAdapter(factory.Get(), &adapter))) return Failed(L"No hardware GPU adapter found");
    std::wstring adapterName = AdapterSummary(adapter.Get());
    Log(L"Direct3D 11: adapter %s", adapterName.c_str());

    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    D3D_FEATURE_LEVEL level{};
    hr = D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, levels, _countof(levels),
                           D3D11_SDK_VERSION, &device, &level, &context);
    if (FAILED(hr)) return Failed(L"D3D11CreateDevice failed: " + HrToString(hr));

    RECT rc;
    GetClientRect(ctx.hwnd, &rc);
    UINT width = rc.right > 0 ? static_cast<UINT>(rc.right) : 1;
    UINT height = rc.bottom > 0 ? static_cast<UINT>(rc.bottom) : 1;

    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width = width;
    sd.Height = height;
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 2;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    sd.Scaling = DXGI_SCALING_STRETCH;
    ComPtr<IDXGISwapChain1> swap;
    hr = factory->CreateSwapChainForHwnd(device.Get(), ctx.hwnd, &sd, nullptr, nullptr, &swap);
    if (FAILED(hr)) return Failed(L"CreateSwapChainForHwnd failed: " + HrToString(hr));

    ComPtr<ID3D11Texture2D> backBuffer;
    ComPtr<ID3D11RenderTargetView> rtv;
    swap->GetBuffer(0, IID_PPV_ARGS(&backBuffer));
    hr = device->CreateRenderTargetView(backBuffer.Get(), nullptr, &rtv);
    if (FAILED(hr)) return Failed(L"CreateRenderTargetView failed: " + HrToString(hr));

    D3D11_TEXTURE2D_DESC depthDesc{};
    depthDesc.Width = width;
    depthDesc.Height = height;
    depthDesc.MipLevels = depthDesc.ArraySize = 1;
    depthDesc.Format = DXGI_FORMAT_D32_FLOAT;
    depthDesc.SampleDesc.Count = 1;
    depthDesc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    ComPtr<ID3D11Texture2D> depth;
    hr = device->CreateTexture2D(&depthDesc, nullptr, &depth);
    if (FAILED(hr)) return Failed(L"Create depth buffer failed: " + HrToString(hr));
    ComPtr<ID3D11DepthStencilView> dsv;
    hr = device->CreateDepthStencilView(depth.Get(), nullptr, &dsv);
    if (FAILED(hr)) return Failed(L"CreateDepthStencilView failed: " + HrToString(hr));
    D3D11_RASTERIZER_DESC rasterDesc{};
    rasterDesc.FillMode = D3D11_FILL_SOLID;
    rasterDesc.CullMode = D3D11_CULL_NONE;
    rasterDesc.DepthClipEnable = TRUE;
    ComPtr<ID3D11RasterizerState> raster;
    hr = device->CreateRasterizerState(&rasterDesc, &raster);
    if (FAILED(hr)) return Failed(L"CreateRasterizerState failed: " + HrToString(hr));

    std::wstring error;
    ComPtr<ID3DBlob> vsBlob, hsBlob, dsBlob, psBlob;
    if (FAILED(CompileShader("VSMain", "vs_5_0", &vsBlob, error)) ||
        FAILED(CompileShader("HSMain", "hs_5_0", &hsBlob, error)) ||
        FAILED(CompileShader("DSCubes", "ds_5_0", &dsBlob, error)) ||
        FAILED(CompileShader("PSMain", "ps_5_0", &psBlob, error)))
        return Failed(error);
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11HullShader> hs;
    ComPtr<ID3D11DomainShader> ds;
    ComPtr<ID3D11PixelShader> ps;
    hr = device->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr, &vs);
    if (FAILED(hr)) return Failed(L"CreateVertexShader failed: " + HrToString(hr));
    hr = device->CreateHullShader(hsBlob->GetBufferPointer(), hsBlob->GetBufferSize(), nullptr, &hs);
    if (FAILED(hr)) return Failed(L"CreateHullShader failed: " + HrToString(hr));
    hr = device->CreateDomainShader(dsBlob->GetBufferPointer(), dsBlob->GetBufferSize(), nullptr, &ds);
    if (FAILED(hr)) return Failed(L"CreateDomainShader failed: " + HrToString(hr));
    hr = device->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr, &ps);
    if (FAILED(hr)) return Failed(L"CreatePixelShader failed: " + HrToString(hr));

    D3D11_BUFFER_DESC bd{16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    ComPtr<ID3D11Buffer> constants;
    hr = device->CreateBuffer(&bd, nullptr, &constants);
    if (FAILED(hr)) return Failed(L"CreateBuffer failed: " + HrToString(hr));

    D3D11_QUERY_DESC qd{D3D11_QUERY_EVENT, 0};
    ComPtr<ID3D11Query> idleQuery;
    hr = device->CreateQuery(&qd, &idleQuery);
    if (FAILED(hr)) return Failed(L"Create GPU idle query failed: " + HrToString(hr));

    Log(L"Direct3D 11: %u instances, tessellation %.0f, %.0f lights", kCubeInstances,
        kCubeTessellation, kSceneLights);

    std::wstring failure;
    TestResult result;
    ULONGLONG start = GetTickCount64();
    float aspect = static_cast<float>(width) / static_cast<float>(height);
    D3D11_VIEWPORT viewport{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
    while (ctx.ShouldContinue()) {
        // Follow the window size (e.g. -Toggle), so full screen renders at native resolution instead of stretching.
        GetClientRect(ctx.hwnd, &rc);
        if (rc.right > 0 && rc.bottom > 0 &&
            (static_cast<UINT>(rc.right) != width || static_cast<UINT>(rc.bottom) != height)) {
            width = static_cast<UINT>(rc.right);
            height = static_cast<UINT>(rc.bottom);
            context->OMSetRenderTargets(0, nullptr, nullptr);
            rtv.Reset();
            backBuffer.Reset();
            dsv.Reset();
            depth.Reset();
            context->Flush();
            depthDesc.Width = width;
            depthDesc.Height = height;
            hr = swap->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0);
            if (SUCCEEDED(hr)) hr = swap->GetBuffer(0, IID_PPV_ARGS(&backBuffer));
            if (SUCCEEDED(hr)) hr = device->CreateRenderTargetView(backBuffer.Get(), nullptr, &rtv);
            if (SUCCEEDED(hr)) hr = device->CreateTexture2D(&depthDesc, nullptr, &depth);
            if (SUCCEEDED(hr)) hr = device->CreateDepthStencilView(depth.Get(), nullptr, &dsv);
            if (FAILED(hr)) {
                failure = Format(L"Swap chain resize to %ux%u failed: ", width, height) + HrToString(hr);
                break;
            }
            aspect = static_cast<float>(width) / static_cast<float>(height);
            viewport = {0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
            Log(L"Direct3D 11: swap chain resized to %ux%u", width, height);
        }
        float cb[4] = {(GetTickCount64() - start) / 1000.0f, aspect, kCubeTessellation, kSceneLights};
        context->UpdateSubresource(constants.Get(), 0, nullptr, cb, 0, 0);
        const float background[] = {0.045f, 0.018f, 0.008f, 1};
        context->ClearRenderTargetView(rtv.Get(), background);
        context->ClearDepthStencilView(dsv.Get(), D3D11_CLEAR_DEPTH, 1, 0);
        context->OMSetRenderTargets(1, rtv.GetAddressOf(), dsv.Get());
        context->RSSetState(raster.Get());
        context->RSSetViewports(1, &viewport);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_4_CONTROL_POINT_PATCHLIST);
        context->VSSetShader(vs.Get(), nullptr, 0);
        context->HSSetShader(hs.Get(), nullptr, 0);
        context->DSSetShader(ds.Get(), nullptr, 0);
        context->PSSetShader(ps.Get(), nullptr, 0);
        context->VSSetConstantBuffers(0, 1, constants.GetAddressOf());
        context->HSSetConstantBuffers(0, 1, constants.GetAddressOf());
        context->DSSetConstantBuffers(0, 1, constants.GetAddressOf());
        context->PSSetConstantBuffers(0, 1, constants.GetAddressOf());
        context->DrawInstanced(kPatchVertices, kCubeInstances, 0, 0);
        hr = swap->Present(0, 0);
        if (FAILED(hr)) {
            failure = L"Present failed: " + HrToString(hr);
            break;
        }
        ++result.work;
        ctx.FramePresented();
    }

    // Wait for the GPU to drain; a hang here means the GPU stopped making progress.
    context->End(idleQuery.Get());
    context->Flush();
    ULONGLONG waitStart = GetTickCount64();
    HRESULT q;
    while ((q = context->GetData(idleQuery.Get(), nullptr, 0, 0)) == S_FALSE) {
        if (GetTickCount64() - waitStart > 10000) {
            if (failure.empty()) failure = L"GPU did not go idle within 10 s (possible hang)";
            break;
        }
        Sleep(1);
    }

    HRESULT removed = device->GetDeviceRemovedReason();
    if (FAILED(removed)) failure += (failure.empty() ? L"" : L"; ") + (L"Device removed (TDR): " + HrToString(removed));
    if (!failure.empty()) return Failed(failure + L"; adapter " + adapterName);

    double seconds = (GetTickCount64() - start) / 1000.0;
    result.outcome = Outcome::Pass;
    result.details = Format(L"%s; tessellated cube city (%u instances, tess %.0f, %.0f lights); FL %s; "
                            L"%llu frames, %.1f FPS", adapterName.c_str(), kCubeInstances,
                            kCubeTessellation, kSceneLights,
                            level == D3D_FEATURE_LEVEL_11_1 ? L"11_1" : L"11_0",
                            static_cast<unsigned long long>(result.work), seconds > 0 ? result.work / seconds : 0.0);
    return result;
}
