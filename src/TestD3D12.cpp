#include "Common.h"
#include "Scenes.h"

#include <d3d12.h>

namespace {
constexpr UINT kFrames = 2;
constexpr DWORD kGpuTimeoutMs = 10000;

struct EventHandle {
    HANDLE h = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    ~EventHandle() {
        if (h) CloseHandle(h);
    }
};
} // namespace

TestResult RunD3D12(TestContext& ctx) {
    ComPtr<IDXGIFactory4> factory;
    HRESULT hr = CreateDXGIFactory2(0, IID_PPV_ARGS(&factory));
    if (FAILED(hr)) return Failed(L"CreateDXGIFactory2 failed: " + HrToString(hr));

    ComPtr<IDXGIAdapter1> adapter;
    if (FAILED(PickHardwareAdapter(factory.Get(), &adapter))) return Failed(L"No hardware GPU adapter found");
    std::wstring adapterName = AdapterSummary(adapter.Get());
    Log(L"Direct3D 12: adapter %s", adapterName.c_str());

    ComPtr<ID3D12Device> device;
    hr = D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device));
    if (FAILED(hr)) return Failed(L"D3D12CreateDevice failed: " + HrToString(hr) + L"; adapter " + adapterName);

    D3D12_COMMAND_QUEUE_DESC qd{};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ComPtr<ID3D12CommandQueue> queue;
    hr = device->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue));
    if (FAILED(hr)) return Failed(L"CreateCommandQueue failed: " + HrToString(hr));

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
    sd.BufferCount = kFrames;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    sd.Scaling = DXGI_SCALING_STRETCH;
    ComPtr<IDXGISwapChain1> swap1;
    hr = factory->CreateSwapChainForHwnd(queue.Get(), ctx.hwnd, &sd, nullptr, nullptr, &swap1);
    if (FAILED(hr)) return Failed(L"CreateSwapChainForHwnd failed: " + HrToString(hr));
    ComPtr<IDXGISwapChain3> swap;
    swap1.As(&swap);

    D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, kFrames, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    ComPtr<ID3D12DescriptorHeap> rtvHeap;
    hr = device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtvHeap));
    if (FAILED(hr)) return Failed(L"CreateDescriptorHeap failed: " + HrToString(hr));
    UINT rtvSize = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    ComPtr<ID3D12Resource> backBuffers[kFrames];
    ComPtr<ID3D12CommandAllocator> allocators[kFrames];
    for (UINT i = 0; i < kFrames; ++i) {
        swap->GetBuffer(i, IID_PPV_ARGS(&backBuffers[i]));
        D3D12_CPU_DESCRIPTOR_HANDLE handle = rtvHeap->GetCPUDescriptorHandleForHeapStart();
        handle.ptr += static_cast<SIZE_T>(i) * rtvSize;
        device->CreateRenderTargetView(backBuffers[i].Get(), nullptr, handle);
        hr = device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocators[i]));
        if (FAILED(hr)) return Failed(L"CreateCommandAllocator failed: " + HrToString(hr));
    }

    D3D12_DESCRIPTOR_HEAP_DESC depthHeapDesc{D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1,
                                            D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    ComPtr<ID3D12DescriptorHeap> depthHeap;
    hr = device->CreateDescriptorHeap(&depthHeapDesc, IID_PPV_ARGS(&depthHeap));
    if (FAILED(hr)) return Failed(L"Create depth descriptor heap failed: " + HrToString(hr));
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC depthDesc{};
    depthDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    depthDesc.Width = width;
    depthDesc.Height = height;
    depthDesc.DepthOrArraySize = depthDesc.MipLevels = 1;
    depthDesc.Format = DXGI_FORMAT_D32_FLOAT;
    depthDesc.SampleDesc.Count = 1;
    depthDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    D3D12_CLEAR_VALUE depthClear{};
    depthClear.Format = depthDesc.Format;
    depthClear.DepthStencil.Depth = 1;
    ComPtr<ID3D12Resource> depth;
    hr = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &depthDesc,
                                         D3D12_RESOURCE_STATE_DEPTH_WRITE, &depthClear, IID_PPV_ARGS(&depth));
    if (FAILED(hr)) return Failed(L"Create depth buffer failed: " + HrToString(hr));
    D3D12_CPU_DESCRIPTOR_HANDLE dsv = depthHeap->GetCPUDescriptorHandleForHeapStart();
    device->CreateDepthStencilView(depth.Get(), nullptr, dsv);

    D3D12_ROOT_PARAMETER param{};
    param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    param.Constants.Num32BitValues = 4;
    param.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    D3D12_ROOT_SIGNATURE_DESC rsd{1, &param, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    ComPtr<ID3DBlob> rsBlob, rsError;
    hr = D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &rsBlob, &rsError);
    if (FAILED(hr)) return Failed(L"D3D12SerializeRootSignature failed: " + HrToString(hr));
    ComPtr<ID3D12RootSignature> rootSig;
    hr = device->CreateRootSignature(0, rsBlob->GetBufferPointer(), rsBlob->GetBufferSize(), IID_PPV_ARGS(&rootSig));
    if (FAILED(hr)) return Failed(L"CreateRootSignature failed: " + HrToString(hr));

    std::wstring error;
    ComPtr<ID3DBlob> vsBlob, hsBlob, dsBlob, psBlob, skyVsBlob, skyPsBlob;
    if (FAILED(CompileShader("VSMain", "vs_5_0", &vsBlob, error)) ||
        FAILED(CompileShader("HSMain", "hs_5_0", &hsBlob, error)) ||
        FAILED(CompileShader("DSCity", "ds_5_0", &dsBlob, error)) ||
        FAILED(CompileShader("PSCity", "ps_5_0", &psBlob, error)) ||
        FAILED(CompileShader("VSBackground", "vs_5_0", &skyVsBlob, error)) ||
        FAILED(CompileShader("PSBackground", "ps_5_0", &skyPsBlob, error)))
        return Failed(error);

    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
    pd.pRootSignature = rootSig.Get();
    pd.VS = {vsBlob->GetBufferPointer(), vsBlob->GetBufferSize()};
    pd.HS = {hsBlob->GetBufferPointer(), hsBlob->GetBufferSize()};
    pd.DS = {dsBlob->GetBufferPointer(), dsBlob->GetBufferSize()};
    pd.PS = {psBlob->GetBufferPointer(), psBlob->GetBufferSize()};
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pd.SampleMask = UINT_MAX;
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.DepthClipEnable = TRUE;
    pd.DepthStencilState.DepthEnable = TRUE;
    pd.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    pd.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
    pd.DSVFormat = DXGI_FORMAT_D32_FLOAT;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_PATCH;
    pd.NumRenderTargets = 1;
    pd.RTVFormats[0] = DXGI_FORMAT_B8G8R8A8_UNORM;
    pd.SampleDesc.Count = 1;
    ComPtr<ID3D12PipelineState> pso;
    hr = device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso));
    if (FAILED(hr)) return Failed(L"CreateGraphicsPipelineState failed: " + HrToString(hr));

    D3D12_GRAPHICS_PIPELINE_STATE_DESC skyDesc = pd;
    skyDesc.VS = {skyVsBlob->GetBufferPointer(), skyVsBlob->GetBufferSize()};
    skyDesc.PS = {skyPsBlob->GetBufferPointer(), skyPsBlob->GetBufferSize()};
    skyDesc.HS = {};
    skyDesc.DS = {};
    skyDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    skyDesc.DepthStencilState.DepthEnable = FALSE;
    skyDesc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
    ComPtr<ID3D12PipelineState> skyPso;
    hr = device->CreateGraphicsPipelineState(&skyDesc, IID_PPV_ARGS(&skyPso));
    if (FAILED(hr)) return Failed(L"Create background pipeline failed: " + HrToString(hr));

    ComPtr<ID3D12GraphicsCommandList> list;
    hr = device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocators[0].Get(), pso.Get(),
                                   IID_PPV_ARGS(&list));
    if (FAILED(hr)) return Failed(L"CreateCommandList failed: " + HrToString(hr));
    list->Close();

    ComPtr<ID3D12Fence> fence;
    hr = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
    if (FAILED(hr)) return Failed(L"CreateFence failed: " + HrToString(hr));
    EventHandle fenceEvent;
    UINT64 frameFence[kFrames] = {};
    UINT64 lastFence = 0;
    auto waitFor = [&](UINT64 value) {
        if (fence->GetCompletedValue() >= value) return true;
        if (FAILED(fence->SetEventOnCompletion(value, fenceEvent.h))) return false;
        return WaitForSingleObject(fenceEvent.h, kGpuTimeoutMs) == WAIT_OBJECT_0;
    };

    Log(L"Direct3D 12: %u instances, tessellation %.0f, %.0f lights", kCityInstances,
        kCityTessellation, kCityLights);
    std::wstring failure;
    TestResult result;
    ULONGLONG start = GetTickCount64();
    float aspect = static_cast<float>(width) / static_cast<float>(height);
    D3D12_VIEWPORT viewport{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
    D3D12_RECT scissor{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
    while (ctx.ShouldContinue()) {
        // Follow the window size (e.g. -Toggle), so full screen renders at native resolution instead of stretching.
        GetClientRect(ctx.hwnd, &rc);
        if (rc.right > 0 && rc.bottom > 0 &&
            (static_cast<UINT>(rc.right) != width || static_cast<UINT>(rc.bottom) != height)) {
            if (!waitFor(lastFence)) {
                failure = L"GPU did not go idle within 10 s before a swap chain resize (possible hang)";
                break;
            }
            width = static_cast<UINT>(rc.right);
            height = static_cast<UINT>(rc.bottom);
            for (auto& buffer : backBuffers) buffer.Reset();
            depth.Reset();
            hr = swap->ResizeBuffers(kFrames, width, height, DXGI_FORMAT_UNKNOWN, 0);
            for (UINT i = 0; SUCCEEDED(hr) && i < kFrames; ++i) {
                hr = swap->GetBuffer(i, IID_PPV_ARGS(&backBuffers[i]));
                if (FAILED(hr)) break;
                D3D12_CPU_DESCRIPTOR_HANDLE handle = rtvHeap->GetCPUDescriptorHandleForHeapStart();
                handle.ptr += static_cast<SIZE_T>(i) * rtvSize;
                device->CreateRenderTargetView(backBuffers[i].Get(), nullptr, handle);
            }
            depthDesc.Width = width;
            depthDesc.Height = height;
            if (SUCCEEDED(hr))
                hr = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &depthDesc,
                                                     D3D12_RESOURCE_STATE_DEPTH_WRITE, &depthClear,
                                                     IID_PPV_ARGS(&depth));
            if (FAILED(hr)) {
                failure = Format(L"Swap chain resize to %ux%u failed: ", width, height) + HrToString(hr);
                break;
            }
            device->CreateDepthStencilView(depth.Get(), nullptr, dsv);
            aspect = static_cast<float>(width) / static_cast<float>(height);
            viewport = {0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
            scissor = {0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
            Log(L"Direct3D 12: swap chain resized to %ux%u", width, height);
        }
        UINT index = swap->GetCurrentBackBufferIndex();
        if (!waitFor(frameFence[index])) {
            failure = L"GPU frame did not complete within 10 s (possible hang)";
            break;
        }
        allocators[index]->Reset();
        list->Reset(allocators[index].Get(), pso.Get());

        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = backBuffers[index].Get();
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        list->ResourceBarrier(1, &barrier);

        D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvHeap->GetCPUDescriptorHandleForHeapStart();
        rtv.ptr += static_cast<SIZE_T>(index) * rtvSize;
        float constants[4] = {(GetTickCount64() - start) / 1000.0f, aspect, kCityTessellation, kCityLights};
        const float background[] = {0.005f, 0.012f, 0.045f, 1};
        list->ClearRenderTargetView(rtv, background, 0, nullptr);
        list->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1, 0, 0, nullptr);
        list->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
        list->SetGraphicsRootSignature(rootSig.Get());
        list->SetGraphicsRoot32BitConstants(0, 4, constants, 0);
        list->RSSetViewports(1, &viewport);
        list->RSSetScissorRects(1, &scissor);
        list->SetPipelineState(skyPso.Get());
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list->DrawInstanced(3, 1, 0, 0);
        list->SetPipelineState(pso.Get());
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_4_CONTROL_POINT_PATCHLIST);
        list->DrawInstanced(kPatchVertices, kCityInstances, 0, 0);

        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
        list->ResourceBarrier(1, &barrier);
        hr = list->Close();
        if (FAILED(hr)) {
            failure = L"Command list Close failed: " + HrToString(hr);
            break;
        }
        ID3D12CommandList* lists[] = {list.Get()};
        queue->ExecuteCommandLists(1, lists);

        hr = swap->Present(0, 0);
        if (FAILED(hr)) {
            failure = L"Present failed: " + HrToString(hr);
            break;
        }
        hr = queue->Signal(fence.Get(), lastFence + 1);
        if (FAILED(hr)) {
            failure = L"GPU fence Signal failed: " + HrToString(hr);
            break;
        }
        ++lastFence;
        frameFence[index] = lastFence;
        ++result.work;
        ctx.FramePresented();
    }

    // Always drain the GPU before releasing resources it may still use.
    if (!waitFor(lastFence) && failure.empty()) failure = L"GPU did not go idle within 10 s (possible hang)";

    HRESULT removed = device->GetDeviceRemovedReason();
    if (FAILED(removed)) failure += (failure.empty() ? L"" : L"; ") + (L"Device removed (TDR): " + HrToString(removed));
    if (!failure.empty()) return Failed(failure + L"; adapter " + adapterName);

    double seconds = (GetTickCount64() - start) / 1000.0;
    result.outcome = Outcome::Pass;
    result.details = Format(L"%s; futuristic neon city (%u instances, tess %.0f, %.0f lights); "
                            L"%llu frames, %.1f FPS", adapterName.c_str(), kCityInstances,
                            kCityTessellation, kCityLights,
                            static_cast<unsigned long long>(result.work), seconds > 0 ? result.work / seconds : 0.0);
    return result;
}
