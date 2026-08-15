#include "d3d12_core.h"

GpuContext g_gpu;

namespace {

D3D12_HEAP_PROPERTIES DefaultHeap() {
    D3D12_HEAP_PROPERTIES hp = {};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    hp.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    hp.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    hp.CreationNodeMask = 1;
    hp.VisibleNodeMask = 1;
    return hp;
}

D3D12_HEAP_PROPERTIES UploadHeap() {
    D3D12_HEAP_PROPERTIES hp = {};
    hp.Type = D3D12_HEAP_TYPE_UPLOAD;
    hp.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    hp.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    hp.CreationNodeMask = 1;
    hp.VisibleNodeMask = 1;
    return hp;
}

D3D12_HEAP_PROPERTIES ReadbackHeap() {
    D3D12_HEAP_PROPERTIES hp = {};
    hp.Type = D3D12_HEAP_TYPE_READBACK;
    hp.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    hp.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    hp.CreationNodeMask = 1;
    hp.VisibleNodeMask = 1;
    return hp;
}

D3D12_RESOURCE_DESC BufferDesc(UINT64 size) {
    D3D12_RESOURCE_DESC d = {};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Alignment = 0;
    d.Width = size;
    d.Height = 1;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.Format = DXGI_FORMAT_UNKNOWN;
    d.SampleDesc.Count = 1;
    d.SampleDesc.Quality = 0;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    d.Flags = D3D12_RESOURCE_FLAG_NONE;
    return d;
}

} // namespace

bool GpuContext::Init(HWND hwnd_, UINT w, UINT h, bool transparent) {
    hwnd = hwnd_;
    width = w;
    height = h;
    useComposition = transparent;
    frameCount = transparent ? 2 : 3;   // composition swap chains are limited to 2 buffers

    ComPtr<IDXGIFactory4> factory;
    CHECK_HR(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)));

    // Prefer a hardware adapter; fall back to WARP.
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT i = 0; ; i++) {
        ComPtr<IDXGIAdapter1> a;
        if (factory->EnumAdapters1(i, &a) == DXGI_ERROR_NOT_FOUND) break;
        DXGI_ADAPTER_DESC1 desc;
        a->GetDesc1(&desc);
        if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
        adapter = a;
        break;
    }
    if (!adapter) {
        CHECK_HR(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)));
    }

    CHECK_HR(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)));

    D3D12_COMMAND_QUEUE_DESC qd = {};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    qd.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    CHECK_HR(device->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue)));

    DXGI_SWAP_CHAIN_DESC1 sc = {};
    sc.Width = w;
    sc.Height = h;
    sc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sc.Stereo = FALSE;
    sc.SampleDesc.Count = 1;
    sc.SampleDesc.Quality = 0;
    sc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sc.BufferCount = frameCount;
    sc.Scaling = DXGI_SCALING_STRETCH;
    sc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    sc.AlphaMode = DXGI_ALPHA_MODE_UNSPECIFIED;
    sc.Flags = 0;

    ComPtr<IDXGISwapChain1> sc1;
    if (useComposition) {
        CHECK_HR(factory->CreateSwapChainForComposition(queue.Get(), &sc, nullptr, &sc1));
    } else {
        CHECK_HR(factory->CreateSwapChainForHwnd(queue.Get(), hwnd, &sc, nullptr, nullptr, &sc1));
    }
    CHECK_HR(sc1.As(&swapChain));

    // Set up DirectComposition for whole-window opacity (modern flip-model
    // path). This is best-effort: if DComp is unavailable the window simply
    // stays opaque, and the app keeps running.
    if (useComposition) {
        HRESULT dhr = DCompositionCreateDevice2(nullptr, IID_PPV_ARGS(&dcompDesktop));
        if (FAILED(dhr)) {
            LogError("DCompositionCreateDevice2 failed (0x%08X); window opacity disabled", (unsigned)dhr);
        } else {
            const char* step = nullptr;
            HRESULT hr = E_FAIL;
            ComPtr<IDCompositionVisual2> visual;
            if (FAILED(hr = dcompDesktop->CreateTargetForHwnd(hwnd, TRUE, &dcompTarget))) step = "CreateTargetForHwnd";
            else if (FAILED(hr = dcompDesktop->CreateVisual(&visual))) step = "CreateVisual";
            else if (FAILED(hr = visual.As(&dcompVisual))) step = "As(IDCompositionVisual3)";
            else if (FAILED(hr = dcompVisual->SetContent(swapChain.Get()))) step = "SetContent";
            else if (FAILED(hr = dcompTarget->SetRoot(dcompVisual.Get()))) step = "SetRoot";
            if (step) {
                LogError("DirectComposition step '%s' failed (0x%08X); window opacity disabled", step, (unsigned)hr);
                dcompVisual.Reset();
                dcompTarget.Reset();
                dcompDesktop.Reset();
            } else {
                dcompVisual->SetOpacity(1.0f);
                dcompDesktop->Commit();
            }
        }
    }

    D3D12_DESCRIPTOR_HEAP_DESC rtvHeapDesc = {};
    rtvHeapDesc.NumDescriptors = frameCount;
    rtvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    rtvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    CHECK_HR(device->CreateDescriptorHeap(&rtvHeapDesc, IID_PPV_ARGS(&rtvHeap)));
    rtvDescSize = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

    D3D12_DESCRIPTOR_HEAP_DESC dsvHeapDesc = {};
    dsvHeapDesc.NumDescriptors = 1;
    dsvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    dsvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    CHECK_HR(device->CreateDescriptorHeap(&dsvHeapDesc, IID_PPV_ARGS(&dsvHeap)));

    D3D12_DESCRIPTOR_HEAP_DESC srvHeapDesc = {};
    srvHeapDesc.NumDescriptors = 1 + GpuContext::kPortalColors * GpuContext::kPortalBuffers
                              + GpuContext::kModelTextureSlots;   // atlas + portal textures + held-gun model textures
    srvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    srvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    CHECK_HR(device->CreateDescriptorHeap(&srvHeapDesc, IID_PPV_ARGS(&srvHeap)));

    cbvSrvUavDescSize = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    dsvDescSize = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);

    // Create render target views.
    D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = rtvHeap->GetCPUDescriptorHandleForHeapStart();
    for (UINT i = 0; i < (UINT)frameCount; i++) {
        CHECK_HR(swapChain->GetBuffer(i, IID_PPV_ARGS(&rtv[i])));
        device->CreateRenderTargetView(rtv[i].Get(), nullptr, rtvHandle);
        rtvHandle.ptr += rtvDescSize;
    }

    CreateDepthBuffer();

    // Descriptor heaps for the offscreen scene target (render resolution).
    {
        D3D12_DESCRIPTOR_HEAP_DESC h = {};
        h.NumDescriptors = 2;   // [0] resolved scene target, [1] MSAA scene target
        h.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        h.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        CHECK_HR(device->CreateDescriptorHeap(&h, IID_PPV_ARGS(&sceneRtvHeap)));
        h.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        CHECK_HR(device->CreateDescriptorHeap(&h, IID_PPV_ARGS(&sceneDsvHeap)));
        h.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        h.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        CHECK_HR(device->CreateDescriptorHeap(&h, IID_PPV_ARGS(&sceneSrvHeap)));
    }

    // Descriptor heaps for the portal render targets (ping-pong per color).
    {
        UINT n = kPortalColors * kPortalBuffers;
        D3D12_DESCRIPTOR_HEAP_DESC h = {};
        h.NumDescriptors = n;
        h.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        h.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        CHECK_HR(device->CreateDescriptorHeap(&h, IID_PPV_ARGS(&portalRtvHeap)));
        h.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        h.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        CHECK_HR(device->CreateDescriptorHeap(&h, IID_PPV_ARGS(&portalDsvHeap)));
    }

    CreateSceneTarget();

    CHECK_HR(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
    fenceEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);

    for (int i = 0; i < frameCount; i++)
        CHECK_HR(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocators[i])));
    CHECK_HR(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocators[0].Get(), nullptr, IID_PPV_ARGS(&cmdList)));
    cmdList->Close();

    // Root signature: frame CBV (b0), draw CBV (b1), atlas SRV (t0), portal
    // texture SRV (t1), static samplers (s0 nearest atlas, s1 linear portal).
    {
        D3D12_DESCRIPTOR_RANGE rangeAtlas = {};
        rangeAtlas.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        rangeAtlas.NumDescriptors = 1;
        rangeAtlas.BaseShaderRegister = 0;
        rangeAtlas.RegisterSpace = 0;
        rangeAtlas.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

        D3D12_DESCRIPTOR_RANGE rangePortal = {};
        rangePortal.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        rangePortal.NumDescriptors = 1;
        rangePortal.BaseShaderRegister = 1;   // t1
        rangePortal.RegisterSpace = 0;
        rangePortal.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

        D3D12_ROOT_PARAMETER params[4] = {};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        params[0].Descriptor.ShaderRegister = 0;
        params[0].Descriptor.RegisterSpace = 0;

        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        params[1].Constants.Num32BitValues = 20;     // tint + flags + 3x3 rotation (5 x float4)
        params[1].Constants.ShaderRegister = 1;      // register(b1)
        params[1].Constants.RegisterSpace = 0;

        params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        params[2].DescriptorTable.NumDescriptorRanges = 1;
        params[2].DescriptorTable.pDescriptorRanges = &rangeAtlas;

        params[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        params[3].DescriptorTable.NumDescriptorRanges = 1;
        params[3].DescriptorTable.pDescriptorRanges = &rangePortal;

        D3D12_STATIC_SAMPLER_DESC samplerAtlas = {};
        samplerAtlas.Filter = D3D12_FILTER_MIN_MAG_POINT_MIP_LINEAR;
        samplerAtlas.AddressU = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        samplerAtlas.AddressV = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        samplerAtlas.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        samplerAtlas.MipLODBias = 0;
        samplerAtlas.MaxAnisotropy = 1;
        samplerAtlas.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        samplerAtlas.BorderColor = D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK;
        samplerAtlas.MinLOD = 0;
        samplerAtlas.MaxLOD = D3D12_FLOAT32_MAX;
        samplerAtlas.ShaderRegister = 0;
        samplerAtlas.RegisterSpace = 0;
        samplerAtlas.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        D3D12_STATIC_SAMPLER_DESC samplerPortal = {};
        samplerPortal.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        samplerPortal.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samplerPortal.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samplerPortal.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samplerPortal.MipLODBias = 0;
        samplerPortal.MaxAnisotropy = 1;
        samplerPortal.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        samplerPortal.BorderColor = D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK;
        samplerPortal.MinLOD = 0;
        samplerPortal.MaxLOD = D3D12_FLOAT32_MAX;
        samplerPortal.ShaderRegister = 1;
        samplerPortal.RegisterSpace = 0;
        samplerPortal.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        D3D12_STATIC_SAMPLER_DESC samplers[2] = { samplerAtlas, samplerPortal };

        D3D12_ROOT_SIGNATURE_DESC rsd = {};
        rsd.NumParameters = 4;
        rsd.pParameters = params;
        rsd.NumStaticSamplers = 2;
        rsd.pStaticSamplers = samplers;
        rsd.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

        ComPtr<ID3DBlob> sig, err;
        HRESULT hr = D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err);
        if (FAILED(hr)) {
            if (err) {
                LogError("SerializeRootSignature failed:\n%.1500s", (const char*)err->GetBufferPointer());
                OutputDebugStringA((const char*)err->GetBufferPointer());
            }
            ThrowIfFailed(hr, "SerializeRootSignature");
        }
        CHECK_HR(device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&rootSignature)));
    }

    // Constant buffer upload heap (per-frame slots of 512 bytes).
    {
        D3D12_RESOURCE_DESC rd = BufferDesc((UINT64)kMaxFrameCount * kCbSlot);
        CHECK_HR(device->CreateCommittedResource(&UploadHeap(), D3D12_HEAP_FLAG_NONE, &rd,
            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&cbUpload)));
        CHECK_HR(cbUpload->Map(0, nullptr, (void**)&cbData));
        cbGpuBase = cbUpload->GetGPUVirtualAddress();
    }

    return true;
}

void GpuContext::CreateDepthBuffer() {
    depthBuffer.Reset();
    D3D12_RESOURCE_DESC d = {};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Alignment = 0;
    d.Width = width;
    d.Height = height;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.Format = DXGI_FORMAT_D32_FLOAT;
    d.SampleDesc.Count = 1;
    d.SampleDesc.Quality = 0;
    d.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    d.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

    D3D12_CLEAR_VALUE cv = {};
    cv.Format = DXGI_FORMAT_D32_FLOAT;
    cv.DepthStencil.Depth = 1.0f;
    cv.DepthStencil.Stencil = 0;
    CHECK_HR(device->CreateCommittedResource(&DefaultHeap(), D3D12_HEAP_FLAG_NONE, &d,
        D3D12_RESOURCE_STATE_DEPTH_WRITE, &cv, IID_PPV_ARGS(&depthBuffer)));
    device->CreateDepthStencilView(depthBuffer.Get(), nullptr, dsvHeap->GetCPUDescriptorHandleForHeapStart());
}

void GpuContext::CreateSceneTarget() {
    UINT nw = (UINT)std::max(1, (int)lroundf((float)width * renderScale));
    UINT nh = (UINT)std::max(1, (int)lroundf((float)height * renderScale));
    if (sceneTarget && sceneWidth == nw && sceneHeight == nh && builtMsaaCount == msaaCount) return;

    // A previous target may still be referenced by in-flight frames. (On the
    // first creation the fence does not exist yet, so only wait when replacing.)
    if (sceneTarget) WaitForGpuIdle();
    sceneTarget.Reset();
    sceneMsaa.Reset();
    sceneDepth.Reset();
    sceneWidth = nw;
    sceneHeight = nh;
    builtMsaaCount = msaaCount;

    // Resolved color target: RGBA8, sample count 1. It is both the blit source
    // (SRV) and, when MSAA is off, the scene render target (RTV slot 0).
    {
        D3D12_RESOURCE_DESC d = {};
        d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        d.Alignment = 0;
        d.Width = sceneWidth;
        d.Height = sceneHeight;
        d.DepthOrArraySize = 1;
        d.MipLevels = 1;
        d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.SampleDesc.Quality = 0;
        d.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        d.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        // Created in SRV state so the first per-frame barrier is valid.
        CHECK_HR(device->CreateCommittedResource(&DefaultHeap(), D3D12_HEAP_FLAG_NONE, &d,
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr, IID_PPV_ARGS(&sceneTarget)));
        device->CreateRenderTargetView(sceneTarget.Get(), nullptr, sceneRtvHeap->GetCPUDescriptorHandleForHeapStart());

        D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
        srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Texture2D.MostDetailedMip = 0;
        srv.Texture2D.MipLevels = 1;
        srv.Texture2D.PlaneSlice = 0;
        srv.Texture2D.ResourceMinLODClamp = 0;
        device->CreateShaderResourceView(sceneTarget.Get(), &srv, sceneSrvHeap->GetCPUDescriptorHandleForHeapStart());
    }

    // MSAA color target (only when enabled). Created in RESOLVE_SOURCE state so
    // the first frame's RESOLVE_SOURCE -> RENDER_TARGET transition is legal.
    if (msaaCount > 1) {
        D3D12_RESOURCE_DESC d = {};
        d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        d.Alignment = 0;
        d.Width = sceneWidth;
        d.Height = sceneHeight;
        d.DepthOrArraySize = 1;
        d.MipLevels = 1;
        d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        d.SampleDesc.Count = msaaCount;
        d.SampleDesc.Quality = 0;
        d.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        d.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        CHECK_HR(device->CreateCommittedResource(&DefaultHeap(), D3D12_HEAP_FLAG_NONE, &d,
            D3D12_RESOURCE_STATE_RESOLVE_SOURCE, nullptr, IID_PPV_ARGS(&sceneMsaa)));

        D3D12_CPU_DESCRIPTOR_HANDLE rtvH = sceneRtvHeap->GetCPUDescriptorHandleForHeapStart();
        rtvH.ptr += rtvDescSize;   // slot 1
        device->CreateRenderTargetView(sceneMsaa.Get(), nullptr, rtvH);
    }

    // Depth target: D32, with the same sample count as the active color target.
    {
        D3D12_RESOURCE_DESC d = {};
        d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        d.Alignment = 0;
        d.Width = sceneWidth;
        d.Height = sceneHeight;
        d.DepthOrArraySize = 1;
        d.MipLevels = 1;
        d.Format = DXGI_FORMAT_D32_FLOAT;
        d.SampleDesc.Count = msaaCount;
        d.SampleDesc.Quality = 0;
        d.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        d.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
        D3D12_CLEAR_VALUE cv = {};
        cv.Format = DXGI_FORMAT_D32_FLOAT;
        cv.DepthStencil.Depth = 1.0f;
        cv.DepthStencil.Stencil = 0;
        CHECK_HR(device->CreateCommittedResource(&DefaultHeap(), D3D12_HEAP_FLAG_NONE, &d,
            D3D12_RESOURCE_STATE_DEPTH_WRITE, &cv, IID_PPV_ARGS(&sceneDepth)));
        device->CreateDepthStencilView(sceneDepth.Get(), nullptr, sceneDsvHeap->GetCPUDescriptorHandleForHeapStart());
    }

    CreatePortalTargets();
}

void GpuContext::CreatePortalTargets() {
    UINT nw = sceneWidth, nh = sceneHeight;
    if (nw == 0 || nh == 0) return;

    // If the targets already match the current scene size, nothing to do.
    if (portalTarget[0][0]) {
        D3D12_RESOURCE_DESC d = portalTarget[0][0]->GetDesc();
        if ((UINT)d.Width == nw && d.Height == nh) return;
        WaitForGpuIdle();
        for (int c = 0; c < kPortalColors; c++)
            for (int b = 0; b < kPortalBuffers; b++) {
                portalTarget[c][b].Reset();
                portalDepth[c][b].Reset();
            }
    }

    D3D12_CPU_DESCRIPTOR_HANDLE rtvH = portalRtvHeap->GetCPUDescriptorHandleForHeapStart();
    D3D12_CPU_DESCRIPTOR_HANDLE dsvH = portalDsvHeap->GetCPUDescriptorHandleForHeapStart();
    // Portal SRVs go into the shared shader-visible srvHeap right after the atlas
    // (slot 0), so both t0 and t1 come from a single SetDescriptorHeaps call.
    D3D12_CPU_DESCRIPTOR_HANDLE srvH = srvHeap->GetCPUDescriptorHandleForHeapStart();
    srvH.ptr += cbvSrvUavDescSize;   // skip the atlas (slot 0)

    for (int c = 0; c < kPortalColors; c++) {
        for (int b = 0; b < kPortalBuffers; b++) {
            // Color target: RGBA8 (RTV + SRV), created in SRV state so the first
            // per-frame SRV -> RTV barrier is legal.
            {
                D3D12_RESOURCE_DESC d = {};
                d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
                d.Alignment = 0;
                d.Width = nw;
                d.Height = nh;
                d.DepthOrArraySize = 1;
                d.MipLevels = 1;
                d.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                d.SampleDesc.Count = 1;
                d.SampleDesc.Quality = 0;
                d.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
                d.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
                CHECK_HR(device->CreateCommittedResource(&DefaultHeap(), D3D12_HEAP_FLAG_NONE, &d,
                    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr, IID_PPV_ARGS(&portalTarget[c][b])));
                device->CreateRenderTargetView(portalTarget[c][b].Get(), nullptr, rtvH);

                D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
                srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                srv.Texture2D.MostDetailedMip = 0;
                srv.Texture2D.MipLevels = 1;
                srv.Texture2D.PlaneSlice = 0;
                srv.Texture2D.ResourceMinLODClamp = 0;
                device->CreateShaderResourceView(portalTarget[c][b].Get(), &srv, srvH);
            }

            // Depth target: D32.
            {
                D3D12_RESOURCE_DESC d = {};
                d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
                d.Alignment = 0;
                d.Width = nw;
                d.Height = nh;
                d.DepthOrArraySize = 1;
                d.MipLevels = 1;
                d.Format = DXGI_FORMAT_D32_FLOAT;
                d.SampleDesc.Count = 1;
                d.SampleDesc.Quality = 0;
                d.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
                d.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
                D3D12_CLEAR_VALUE cv = {};
                cv.Format = DXGI_FORMAT_D32_FLOAT;
                cv.DepthStencil.Depth = 1.0f;
                cv.DepthStencil.Stencil = 0;
                CHECK_HR(device->CreateCommittedResource(&DefaultHeap(), D3D12_HEAP_FLAG_NONE, &d,
                    D3D12_RESOURCE_STATE_DEPTH_WRITE, &cv, IID_PPV_ARGS(&portalDepth[c][b])));
                device->CreateDepthStencilView(portalDepth[c][b].Get(), nullptr, dsvH);
            }

            rtvH.ptr += rtvDescSize;
            dsvH.ptr += dsvDescSize;
            srvH.ptr += cbvSrvUavDescSize;
        }
    }
}

void GpuContext::SetRenderScale(float scale) {
    renderScale = Clamp(scale, kMinRenderScale, kMaxRenderScale);
    CreateSceneTarget();
}

void GpuContext::SetMsaa(UINT count) {
    if (!device) return;

    // Clamp to the highest supported sample count that is <= the requested one.
    // D3D12 guarantees 1x support; 2x/4x/8x are queried at runtime.
    UINT chosen = 1;
    if (count > 1) {
        UINT candidates[] = { count, 4, 2 };
        for (UINT c : candidates) {
            D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS q = {};
            q.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            q.SampleCount = c;
            q.Flags = D3D12_MULTISAMPLE_QUALITY_LEVELS_FLAG_NONE;
            if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS,
                                                      &q, sizeof(q))) && q.NumQualityLevels > 0) {
                chosen = c;
                break;
            }
        }
    }

    if (chosen == msaaCount && sceneTarget) return;
    msaaCount = chosen;
    CreateSceneTarget();
}

void GpuContext::SetOpacity(float opacity) {
    if (dcompVisual) {
        dcompVisual->SetOpacity(opacity);
        if (dcompDesktop) dcompDesktop->Commit();
    }
}

void GpuContext::Resize(UINT w, UINT h) {
    if (w == 0 || h == 0) return;
    WaitForGpuIdle();
    for (int i = 0; i < frameCount; i++) rtv[i].Reset();
    width = w;
    height = h;
    CHECK_HR(swapChain->ResizeBuffers(frameCount, w, h, DXGI_FORMAT_R8G8B8A8_UNORM, 0));
    D3D12_CPU_DESCRIPTOR_HANDLE rtvHandle = rtvHeap->GetCPUDescriptorHandleForHeapStart();
    for (UINT i = 0; i < (UINT)frameCount; i++) {
        CHECK_HR(swapChain->GetBuffer(i, IID_PPV_ARGS(&rtv[i])));
        device->CreateRenderTargetView(rtv[i].Get(), nullptr, rtvHandle);
        rtvHandle.ptr += rtvDescSize;
    }
    CreateDepthBuffer();
    CreateSceneTarget();
}

void GpuContext::WaitFence(uint64_t value) {
    if (fence->GetCompletedValue() < value) {
        CHECK_HR(fence->SetEventOnCompletion(value, fenceEvent));
        WaitForSingleObject(fenceEvent, INFINITE);
    }
}

void GpuContext::WaitForGpuIdle() {
    fenceValue++;
    CHECK_HR(queue->Signal(fence.Get(), fenceValue));
    WaitFence(fenceValue);
    ReleaseRetiredResources();
}

void GpuContext::RetireResource(ComPtr<ID3D12Resource>& res, uint64_t untilFence) {
    if (!res) return;
    RetiredResource rr;
    rr.resource = std::move(res);   // res becomes null
    rr.fenceValue = untilFence;
    retired.push_back(std::move(rr));
}

void GpuContext::ReleaseRetiredResources() {
    if (retired.empty()) return;
    uint64_t done = fence->GetCompletedValue();
    auto it = retired.begin();
    while (it != retired.end()) {
        if (it->fenceValue <= done) {
            it = retired.erase(it);   // destroys the ComPtr -> releases the buffer
        } else {
            ++it;
        }
    }
}

void GpuContext::WaitForFrameFence() {
    WaitFence(fenceValues[frameIndex]);
}

void GpuContext::BeginFrame() {
    frameIndex = swapChain->GetCurrentBackBufferIndex();
    WaitForFrameFence();
    ReleaseRetiredResources();
    CHECK_HR(allocators[frameIndex]->Reset());
    CHECK_HR(cmdList->Reset(allocators[frameIndex].Get(), nullptr));
    pendingUploads[frameIndex].clear();
    uploadsThisFrame = 0;
    bytesUploadedThisFrame = 0;
}

void GpuContext::EndFrame() {
    D3D12_RESOURCE_BARRIER b = {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = rtv[frameIndex].Get();
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
    cmdList->ResourceBarrier(1, &b);

    CHECK_HR(cmdList->Close());
    ID3D12CommandList* lists[] = { cmdList.Get() };
    queue->ExecuteCommandLists(1, lists);

    swapChain->Present(1, 0);

    fenceValue++;
    fenceValues[frameIndex] = fenceValue;
    CHECK_HR(queue->Signal(fence.Get(), fenceValue));
}

void GpuContext::UploadTexture(ComPtr<ID3D12Resource>& tex,
                               const std::vector<std::vector<uint8_t>>& mips,
                               UINT w, UINT h, DXGI_FORMAT fmt) {
    UINT mipCount = (UINT)mips.size();
    D3D12_RESOURCE_DESC desc = {};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = w;
    desc.Height = h;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = (UINT16)mipCount;
    desc.Format = fmt;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    desc.Flags = D3D12_RESOURCE_FLAG_NONE;
    CHECK_HR(device->CreateCommittedResource(&DefaultHeap(), D3D12_HEAP_FLAG_NONE, &desc,
        D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&tex)));

    std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> layouts(mipCount);
    std::vector<UINT> numRows(mipCount);
    std::vector<UINT64> rowSizes(mipCount);
    UINT64 totalBytes = 0;
    device->GetCopyableFootprints(&desc, 0, mipCount, 0, layouts.data(), numRows.data(), rowSizes.data(), &totalBytes);

    D3D12_RESOURCE_DESC upDesc = BufferDesc(totalBytes);
    ComPtr<ID3D12Resource> upload;
    CHECK_HR(device->CreateCommittedResource(&UploadHeap(), D3D12_HEAP_FLAG_NONE, &upDesc,
        D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&upload)));

    uint8_t* mapped = nullptr;
    CHECK_HR(upload->Map(0, nullptr, (void**)&mapped));
    for (UINT m = 0; m < mipCount; m++) {
        UINT mw = std::max(1u, w >> m);
        UINT mh = std::max(1u, h >> m);
        const uint8_t* src = mips[m].data();
        for (UINT row = 0; row < mh; row++) {
            memcpy(mapped + layouts[m].Offset + row * layouts[m].Footprint.RowPitch,
                   src + row * (size_t)mw * 4, (size_t)mw * 4);
        }
    }
    upload->Unmap(0, nullptr);

    ComPtr<ID3D12CommandAllocator> tmpAlloc;
    CHECK_HR(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&tmpAlloc)));
    ComPtr<ID3D12GraphicsCommandList> tmpList;
    CHECK_HR(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, tmpAlloc.Get(), nullptr, IID_PPV_ARGS(&tmpList)));

    for (UINT m = 0; m < mipCount; m++) {
        D3D12_TEXTURE_COPY_LOCATION dst = {};
        dst.pResource = tex.Get();
        dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dst.SubresourceIndex = m;
        D3D12_TEXTURE_COPY_LOCATION src = {};
        src.pResource = upload.Get();
        src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.PlacedFootprint = layouts[m];
        tmpList->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    }

    D3D12_RESOURCE_BARRIER b = {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = tex.Get();
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    tmpList->ResourceBarrier(1, &b);

    tmpList->Close();
    ID3D12CommandList* lists[] = { tmpList.Get() };
    queue->ExecuteCommandLists(1, lists);
    WaitForGpuIdle();
}

void GpuContext::CreateAtlasSrv() {
    D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
    srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2D.MostDetailedMip = 0;
    srv.Texture2D.MipLevels = (UINT)-1;
    srv.Texture2D.PlaneSlice = 0;
    srv.Texture2D.ResourceMinLODClamp = 0;
    device->CreateShaderResourceView(atlasTex.Get(), &srv, srvHeap->GetCPUDescriptorHandleForHeapStart());
}

void GpuContext::UploadMesh(const void* vdata, UINT vstride, UINT vcount,
                            const void* idata, UINT icount, GpuMesh& out) {
    // This chunk mesh is being replaced. The old buffers may still be read by
    // frames submitted earlier this cycle (up to frameCount-1 frames still in
    // flight), so retire them until the fence signaled at the end of this frame
    // passes instead of freeing them now (freeing in-use buffers was causing
    // DXGI_ERROR_DEVICE_REMOVED when placing/breaking blocks).
    if (out.vb) RetireResource(out.vb, fenceValue + 1);
    if (out.ib) RetireResource(out.ib, fenceValue + 1);
    out.vb.Reset();
    out.ib.Reset();

    UINT64 vbSize = (UINT64)vstride * vcount;
    UINT64 ibSize = (UINT64)sizeof(uint32_t) * icount;

    D3D12_RESOURCE_DESC vbDesc = BufferDesc(vbSize);
    D3D12_RESOURCE_DESC ibDesc = BufferDesc(ibSize);
    CHECK_HR(device->CreateCommittedResource(&DefaultHeap(), D3D12_HEAP_FLAG_NONE, &vbDesc,
        D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&out.vb)));
    CHECK_HR(device->CreateCommittedResource(&DefaultHeap(), D3D12_HEAP_FLAG_NONE, &ibDesc,
        D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&out.ib)));

    ComPtr<ID3D12Resource> vup, iup;
    {
        CHECK_HR(device->CreateCommittedResource(&UploadHeap(), D3D12_HEAP_FLAG_NONE, &vbDesc,
            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&vup)));
        uint8_t* m = nullptr;
        CHECK_HR(vup->Map(0, nullptr, (void**)&m));
        memcpy(m, vdata, (size_t)vbSize);
        vup->Unmap(0, nullptr);
    }
    {
        CHECK_HR(device->CreateCommittedResource(&UploadHeap(), D3D12_HEAP_FLAG_NONE, &ibDesc,
            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&iup)));
        uint8_t* m = nullptr;
        CHECK_HR(iup->Map(0, nullptr, (void**)&m));
        memcpy(m, idata, (size_t)ibSize);
        iup->Unmap(0, nullptr);
    }

    cmdList->CopyBufferRegion(out.vb.Get(), 0, vup.Get(), 0, vbSize);
    cmdList->CopyBufferRegion(out.ib.Get(), 0, iup.Get(), 0, ibSize);

    D3D12_RESOURCE_BARRIER barriers[2] = {};
    barriers[0].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barriers[0].Transition.pResource = out.vb.Get();
    barriers[0].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    barriers[0].Transition.StateAfter = D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
    barriers[1].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barriers[1].Transition.pResource = out.ib.Get();
    barriers[1].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    barriers[1].Transition.StateAfter = D3D12_RESOURCE_STATE_INDEX_BUFFER;
    cmdList->ResourceBarrier(2, barriers);

    pendingUploads[frameIndex].push_back(vup);
    pendingUploads[frameIndex].push_back(iup);

    uploadsThisFrame++;
    bytesUploadedThisFrame += vbSize + ibSize;
    totalUploads++;
    totalBytesUploaded += vbSize + ibSize;

    out.vbv.BufferLocation = out.vb->GetGPUVirtualAddress();
    out.vbv.StrideInBytes = vstride;
    out.vbv.SizeInBytes = (UINT)vbSize;
    out.ibv.BufferLocation = out.ib->GetGPUVirtualAddress();
    out.ibv.SizeInBytes = (UINT)ibSize;
    out.ibv.Format = DXGI_FORMAT_R32_UINT;
    out.vertexCount = vcount;
    out.indexCount = icount;
}

bool GpuContext::ReadBackBuffer(std::vector<uint8_t>& rgbaOut) {
    ID3D12Resource* src = rtv[frameIndex].Get();

    D3D12_RESOURCE_BARRIER b = {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = src;
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    cmdList->ResourceBarrier(1, &b);

    D3D12_RESOURCE_DESC desc = src->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout = {};
    UINT numRows = 0;
    UINT64 rowSize = 0, totalBytes = 0;
    device->GetCopyableFootprints(&desc, 0, 1, 0, &layout, &numRows, &rowSize, &totalBytes);

    D3D12_RESOURCE_DESC rd = BufferDesc(totalBytes);
    ComPtr<ID3D12Resource> readback;
    CHECK_HR(device->CreateCommittedResource(&ReadbackHeap(), D3D12_HEAP_FLAG_NONE, &rd,
        D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback)));

    D3D12_TEXTURE_COPY_LOCATION dst = {};
    dst.pResource = readback.Get();
    dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint = layout;
    D3D12_TEXTURE_COPY_LOCATION s = {};
    s.pResource = src;
    s.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    s.SubresourceIndex = 0;
    cmdList->CopyTextureRegion(&dst, 0, 0, 0, &s, nullptr);

    b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    cmdList->ResourceBarrier(1, &b);

    CHECK_HR(cmdList->Close());
    ID3D12CommandList* lists[] = { cmdList.Get() };
    queue->ExecuteCommandLists(1, lists);
    WaitForGpuIdle();

    rgbaOut.resize((size_t)width * height * 4);
    uint8_t* mapped = nullptr;
    CHECK_HR(readback->Map(0, nullptr, (void**)&mapped));
    for (UINT y = 0; y < height; y++) {
        memcpy(&rgbaOut[(size_t)y * width * 4],
               mapped + (size_t)y * layout.Footprint.RowPitch,
               (size_t)width * 4);
    }
    readback->Unmap(0, nullptr);
    return true;
}
