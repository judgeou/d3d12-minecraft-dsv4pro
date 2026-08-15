#pragma once
#include "common.h"
#include "math3d.h"

// Matches the HLSL cbuffer Frame (register b0). Two float4x4 + eleven float4
// (304 bytes), padded to 512 by alignas(256) to match the HLSL cbuffer's
// 256-byte alignment.
struct alignas(256) FrameConstants {
    float viewProj[16];     // column-major
    float invViewProj[16];
    float cameraPos[4];
    float sunDir[4];
    float sunColor[4];
    float skyZenith[4];
    float skyHorizon[4];
    float fogColor[4];
    float misc[4];          // x=fogStart y=fogEnd z=time w=sunIntensity
    float ambient[4];
    float playerLight[4];   // xyz = player light color, w = radius
    float clipPlane[4];     // xyz = world-space plane normal pointing to the kept
                            // half-space, w = -dot(normal, point). When the normal
                            // is zero, clipping is disabled (world fragments pass).
    float fogOrigin[4];     // xyz = reference point for distance fog (and chunk
                            // culling). Main scene: camera. Portal view: exit
                            // portal center.
};

// Matches the HLSL cbuffer Draw (register b1). 80 bytes (5 x float4).
struct DrawConstants {
    float tint[4];    // rgb color, a alpha
    float flags[4];   // x = useTexture
    float rotCol0[4]; // 3x3 rotation matrix columns (4th component unused)
    float rotCol1[4];
    float rotCol2[4];
};

inline void SetMatColMajor(float* dst, const mat4& m) {
    for (int c = 0; c < 4; c++)
        for (int r = 0; r < 4; r++)
            dst[c * 4 + r] = m.m[c][r];
}

struct GpuMesh {
    ComPtr<ID3D12Resource> vb;
    ComPtr<ID3D12Resource> ib;
    D3D12_VERTEX_BUFFER_VIEW vbv{};
    D3D12_INDEX_BUFFER_VIEW ibv{};
    uint32_t vertexCount = 0;
    uint32_t indexCount = 0;
};

class GpuContext {
public:
    // Triple buffering for the opaque HWND path; the DirectComposition
    // (transparent) path is limited to 2 buffers.
    static const int kMaxFrameCount = 3;
    int frameCount = 3;         // runtime: 3 = opaque HWND, 2 = DirectComposition
    bool useComposition = false;

    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<IDXGISwapChain3> swapChain;

    // DirectComposition visual used for whole-window opacity.
    ComPtr<IDCompositionDesktopDevice> dcompDesktop;
    ComPtr<IDCompositionTarget> dcompTarget;
    ComPtr<IDCompositionVisual3> dcompVisual;
    ComPtr<ID3D12GraphicsCommandList> cmdList;
    ComPtr<ID3D12CommandAllocator> allocators[kMaxFrameCount];
    ComPtr<ID3D12Resource> rtv[kMaxFrameCount];
    ComPtr<ID3D12Resource> depthBuffer;
    ComPtr<ID3D12DescriptorHeap> rtvHeap;
    ComPtr<ID3D12DescriptorHeap> dsvHeap;
    ComPtr<ID3D12DescriptorHeap> srvHeap;   // texture atlas
    ComPtr<ID3D12Resource> atlasTex;
    ComPtr<ID3D12RootSignature> rootSignature;

    // Offscreen scene target, rendered at "render resolution" (renderScale *
    // window size) and then blitted to the swap-chain back buffer. This lets the
    // render resolution be higher (supersampling) or lower (downsampling) than
    // the window, independent of the window size.
    static constexpr float kMinRenderScale = 0.25f;
    static constexpr float kMaxRenderScale = 2.0f;
    ComPtr<ID3D12Resource> sceneTarget;      // RGBA8 color (resolve target + SRV blit source)
    ComPtr<ID3D12Resource> sceneMsaa;        // RGBA8 MSAA color when msaaCount > 1
    ComPtr<ID3D12Resource> sceneDepth;       // D32 depth (matches the active color sample count)
    ComPtr<ID3D12DescriptorHeap> sceneRtvHeap;  // 2 RTVs: [0] sceneTarget, [1] sceneMsaa
    ComPtr<ID3D12DescriptorHeap> sceneDsvHeap;  // 1 DSV
    ComPtr<ID3D12DescriptorHeap> sceneSrvHeap;  // 1 SRV (shader-visible, blit source)
    UINT sceneWidth = 0, sceneHeight = 0;
    UINT msaaCount = 1;         // 1 = off, 2/4/8 = MSAA
    UINT builtMsaaCount = 0;    // sample count currently baked into the scene targets
    float renderScale = 1.0f;

    // Portal render targets (recursive portal views). Each portal color gets a
    // ping-pong pair of RGBA8 color textures (RTV + SRV) with their own depth
    // buffers, all rendered at the scene (render) resolution. Their SRVs live in
    // the shared shader-visible `srvHeap` (after the atlas at slot 0) so a single
    // `SetDescriptorHeaps` can bind both the atlas (t0) and a portal texture (t1).
    static constexpr int kPortalColors = 2;
    static constexpr int kPortalBuffers = 2;   // ping-pong read/write
    // Slots reserved in the shared srvHeap for the gravity-gun model textures
    // (base color + emissive). They live after the atlas and portal SRVs.
    static constexpr int kModelTextureSlots = 2;
    static constexpr int kModelTextureSrvBase = 1 + kPortalColors * kPortalBuffers;
    ComPtr<ID3D12Resource> portalTarget[kPortalColors][kPortalBuffers];
    ComPtr<ID3D12Resource> portalDepth[kPortalColors][kPortalBuffers];
    ComPtr<ID3D12DescriptorHeap> portalRtvHeap;  // kPortalColors * kPortalBuffers RTVs
    ComPtr<ID3D12DescriptorHeap> portalDsvHeap;  // kPortalColors * kPortalBuffers DSVs

    ComPtr<ID3D12Fence> fence;
    uint64_t fenceValues[kMaxFrameCount] = {};
    uint64_t fenceValue = 0;
    HANDLE fenceEvent = nullptr;

    HWND hwnd = nullptr;
    UINT width = 0, height = 0;
    UINT rtvDescSize = 0;
    UINT dsvDescSize = 0;
    UINT cbvSrvUavDescSize = 0;
    int frameIndex = 0;

    // Constant buffer (upload) persistent mapping.
    // Per frame slot (512 bytes each): [0] main-scene frame CB, [512] UI
    // projection, [1024] held-block projection, [1536] blue portal frame CB,
    // [2048] orange portal frame CB. The two portal CBs are SEPARATE from the
    // main frame CB: the recursive portal passes are recorded earlier in the
    // same command list, and if they shared the main slot the main scene's
    // FillFrameConstants would overwrite their viewProj/camPos/clipPlane before
    // the GPU executes them (the GPU reads the final buffer contents, so every
    // pass would render with the main camera -> "portal shows my own view").
    // Per-draw tint/flags are bound as root 32-bit constants (no aliasing).
    ComPtr<ID3D12Resource> cbUpload;
    uint8_t* cbData = nullptr;
    static const size_t kCbSlot = 2560;
    D3D12_GPU_VIRTUAL_ADDRESS cbGpuBase = 0;

    // Pending upload resources kept alive until their frame fence completes.
    std::vector<ComPtr<ID3D12Resource>> pendingUploads[kMaxFrameCount];

    // Mesh upload statistics (reset per frame in BeginFrame).
    uint32_t uploadsThisFrame = 0;
    uint64_t bytesUploadedThisFrame = 0;
    uint64_t totalUploads = 0;
    uint64_t totalBytesUploaded = 0;

    bool Init(HWND hwnd, UINT w, UINT h, bool transparent);
    void SetOpacity(float opacity);   // 0.0 transparent .. 1.0 opaque (DirectComposition)
    void SetRenderScale(float scale); // clamp + (re)create the offscreen scene target
    void SetMsaa(UINT count);         // clamp to a supported sample count + recreate targets
    bool SceneMsaaEnabled() const { return sceneMsaa != nullptr; }
    void Resize(UINT w, UINT h);
    void BeginFrame();
    void EndFrame();
    void WaitForFrameFence();
    void WaitForGpuIdle();

    // Upload atlas texture (all mips) with an immediate command list.
    void UploadTexture(ComPtr<ID3D12Resource>& tex, const std::vector<std::vector<uint8_t>>& mips, UINT w, UINT h, DXGI_FORMAT fmt);
    void CreateAtlasSrv();

    // Record a mesh upload into the current command list (deferred to this frame).
    void UploadMesh(const void* vdata, UINT vstride, UINT vcount,
                    const void* idata, UINT icount, GpuMesh& out);

    D3D12_GPU_VIRTUAL_ADDRESS FrameCbGpu() const { return cbGpuBase + (size_t)frameIndex * kCbSlot; }
    D3D12_GPU_VIRTUAL_ADDRESS UiProjGpu() const { return cbGpuBase + (size_t)frameIndex * kCbSlot + 512; }
    D3D12_GPU_VIRTUAL_ADDRESS BlockProjGpu() const { return cbGpuBase + (size_t)frameIndex * kCbSlot + 1024; }
    D3D12_GPU_VIRTUAL_ADDRESS PortalCbGpu(int color) const { return cbGpuBase + (size_t)frameIndex * kCbSlot + 1536 + (size_t)color * 512; }
    FrameConstants* FrameCb() { return (FrameConstants*)(cbData + (size_t)frameIndex * kCbSlot); }
    FrameConstants* UiProjCb() { return (FrameConstants*)(cbData + (size_t)frameIndex * kCbSlot + 512); }
    FrameConstants* BlockProjCb() { return (FrameConstants*)(cbData + (size_t)frameIndex * kCbSlot + 1024); }
    FrameConstants* PortalCb(int color) { return (FrameConstants*)(cbData + (size_t)frameIndex * kCbSlot + 1536 + (size_t)color * 512); }

    // Read back the current back buffer into CPU memory (RGBA8).
    bool ReadBackBuffer(std::vector<uint8_t>& rgbaOut);

    // Descriptor handles for the offscreen scene target.
    D3D12_CPU_DESCRIPTOR_HANDLE SceneRtvCpu() const {
        D3D12_CPU_DESCRIPTOR_HANDLE h = sceneRtvHeap->GetCPUDescriptorHandleForHeapStart();
        if (sceneMsaa) h.ptr += rtvDescSize;   // slot 1 is the MSAA color target
        return h;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE SceneDsvCpu() const { return sceneDsvHeap->GetCPUDescriptorHandleForHeapStart(); }
    D3D12_GPU_DESCRIPTOR_HANDLE SceneSrvGpu() const { return sceneSrvHeap->GetGPUDescriptorHandleForHeapStart(); }

    // Descriptor handles for a portal render target (color, buffer index).
    bool PortalTargetsEnabled() const { return portalTarget[0][0] != nullptr; }
    D3D12_CPU_DESCRIPTOR_HANDLE PortalRtvCpu(int color, int buf) const {
        D3D12_CPU_DESCRIPTOR_HANDLE h = portalRtvHeap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += (SIZE_T)(color * kPortalBuffers + buf) * rtvDescSize;
        return h;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE PortalDsvCpu(int color, int buf) const {
        D3D12_CPU_DESCRIPTOR_HANDLE h = portalDsvHeap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += (SIZE_T)(color * kPortalBuffers + buf) * dsvDescSize;
        return h;
    }
    // GPU SRV handle for sampling a portal color texture (linear sampler s1).
    // Portal SRVs occupy srvHeap slots 1..(1 + colors*buffers) right after the
    // atlas at slot 0.
    D3D12_GPU_DESCRIPTOR_HANDLE PortalSrvGpu(int color, int buf) const {
        D3D12_GPU_DESCRIPTOR_HANDLE h = srvHeap->GetGPUDescriptorHandleForHeapStart();
        h.ptr += (SIZE_T)(1 + color * kPortalBuffers + buf) * cbvSrvUavDescSize;
        return h;
    }
    // Generic handles into the shared shader-visible SRV heap (slot 0 = atlas,
    // slots 1..4 = portal ping-pong SRVs, slots 5..6 = held-gun model textures).
    D3D12_CPU_DESCRIPTOR_HANDLE SrvCpu(int slot) const {
        D3D12_CPU_DESCRIPTOR_HANDLE h = srvHeap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += (SIZE_T)slot * cbvSrvUavDescSize;
        return h;
    }
    D3D12_GPU_DESCRIPTOR_HANDLE SrvGpu(int slot) const {
        D3D12_GPU_DESCRIPTOR_HANDLE h = srvHeap->GetGPUDescriptorHandleForHeapStart();
        h.ptr += (SIZE_T)slot * cbvSrvUavDescSize;
        return h;
    }

private:
    void CreateDepthBuffer();
    void CreateSceneTarget();
    void CreatePortalTargets();
    void WaitFence(uint64_t value);
    void RetireResource(ComPtr<ID3D12Resource>& res, uint64_t untilFence);
    void ReleaseRetiredResources();

    // Default-heap buffers retired by a mesh rebuild. They stay alive until the
    // GPU has finished reading them so we never free a buffer that an in-flight
    // frame is still drawing (that was causing DXGI_ERROR_DEVICE_REMOVED).
    struct RetiredResource {
        ComPtr<ID3D12Resource> resource;
        uint64_t fenceValue = 0;
    };
    std::vector<RetiredResource> retired;
};

extern GpuContext g_gpu;
