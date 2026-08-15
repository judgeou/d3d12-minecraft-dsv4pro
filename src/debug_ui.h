#pragma once
#include "common.h"

struct ImGui_ImplDX12_InitInfo;   // forward declaration (defined in imgui_impl_dx12.h)

// Snapshot of per-frame performance/streaming/upload statistics for the overlay.
struct DebugStats {
    // Timing (this frame).
    float frameTimeMs = 0.0f;
    float fps = 0.0f;

    // Draw calls.
    int skyDrawCalls = 0;
    int worldDrawCalls = 0;
    int highlightDrawCalls = 0;
    int uiDrawCalls = 0;
    int gameDrawCalls = 0;        // sky + world + highlight + UI (this frame)
    int imguiDrawCalls = 0;       // last frame's ImGui draw count
    int totalDrawCalls = 0;       // game + ImGui

    // World / streaming.
    int chunksLoaded = 0;         // chunks in memory
    int chunksGenerated = 0;      // terrain generated
    int chunksMeshed = 0;         // has a GPU mesh
    int chunksDirty = 0;          // awaiting mesh rebuild
    int meshBuildQueue = 0;       // dirty chunks whose neighbors are ready
    int chunksGeneratedThisFrame = 0;
    int meshesBuiltThisFrame = 0;
    int renderDistance = 0;

    // Uploads.
    uint32_t uploadsThisFrame = 0;
    uint64_t bytesUploadedThisFrame = 0;
    uint64_t totalUploads = 0;
    uint64_t totalBytesUploaded = 0;

    // Geometry totals.
    uint64_t totalVertices = 0;
    uint64_t totalIndices = 0;

    // Player / scene.
    float playerX = 0.0f, playerY = 0.0f, playerZ = 0.0f;
    int playerChunkX = 0, playerChunkZ = 0;
    float dayTime = 0.0f;
};

// Dear ImGui wrapper: Win32 + DX12 backends and the performance panel.
class DebugUI {
public:
    bool Init(HWND hwnd);
    void Shutdown();

    // Forward a window message to ImGui. Returns true if ImGui handled it.
    bool WndProcHandler(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    // True if ImGui wants the mouse (the cursor is over an ImGui window/widget).
    // Uses the value computed by the most recent NewFrame().
    bool WantCaptureMouse() const;

    // Begin an ImGui frame and record one frame-time sample for the plot.
    void NewFrame(float frameTimeMs);
    // Build the performance panel (call between NewFrame() and Render()).
    void Draw(const DebugStats& stats);
    // Full-screen loading screen with a real progress bar (call between
    // NewFrame() and Render()).
    void DrawLoading(float progress, int generated, int totalGen,
                     int meshed, int totalMeshable);
    // Build the game settings window (call between NewFrame() and Render()).
    // renderScale is edited in place (0.25 .. 2.0 of the window resolution).
    // gravityGunOffsetX/Y edit the full-screen gravity-gun viewmodel position;
    // gravityGunYaw/Pitch/Roll edit its orientation (degrees).
    // gravityGunHoldOffsetX/Y edit the held-block position while grabbed.
    // portalGun* edit the portal-gun model position/orientation/scale.
    // heldBlock* edit the normal held block/plant viewmodel.
    void DrawSettings(float& renderScale, int& msaa, float& gravityGunOffsetX, float& gravityGunOffsetY,
                      float& gravityGunYaw, float& gravityGunPitch, float& gravityGunRoll,
                      float& gravityGunHoldOffsetX, float& gravityGunHoldOffsetY,
                      float& portalGunOffsetX, float& portalGunOffsetY,
                      float& portalGunYaw, float& portalGunPitch, float& portalGunRoll,
                      float& portalGunScale,
                      float& heldBlockOffsetX, float& heldBlockOffsetY,
                      float& heldBlockYaw, float& heldBlockPitch, float& heldBlockRoll,
                      float& heldBlockScale);
    // End the ImGui frame and render it on top of the scene.
    void Render();

    int LastImguiDrawCalls() const { return lastImguiDrawCalls; }

private:
    static const int kSrvHeapSize = 32;
    static const int kHistorySize = 240;

    ComPtr<ID3D12DescriptorHeap> srvHeap;
    UINT srvDescSize = 0;
    int srvNextIndex = 0;
    std::vector<int> srvFreeList;
    D3D12_CPU_DESCRIPTOR_HANDLE srvCpuStart{};
    D3D12_GPU_DESCRIPTOR_HANDLE srvGpuStart{};

    std::vector<float> history;   // rolling frame-time samples (ms)
    int lastImguiDrawCalls = 0;
    bool initialized = false;

    static void SrvAlloc(ImGui_ImplDX12_InitInfo* info,
                         D3D12_CPU_DESCRIPTOR_HANDLE* outCpu,
                         D3D12_GPU_DESCRIPTOR_HANDLE* outGpu);
    static void SrvFree(ImGui_ImplDX12_InitInfo* info,
                        D3D12_CPU_DESCRIPTOR_HANDLE cpu,
                        D3D12_GPU_DESCRIPTOR_HANDLE gpu);
};
