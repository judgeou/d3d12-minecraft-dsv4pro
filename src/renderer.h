#pragma once
#include "common.h"
#include "d3d12_core.h"
#include "world.h"
#include "player.h"
#include "portal.h"

struct SceneState {
    float3 camPos;
    mat4 viewProj;
    mat4 invViewProj;
    float3 sunDir;
    float3 sunColor;
    float sunIntensity;
    float3 skyZenith, skyHorizon, fogColor, ambient;
    float fogStart, fogEnd;
    float time;
    float3 playerLightColor;   // player "glow" light color (warm, night)
    float playerLightRadius;   // how far the player light reaches (blocks)
};

// Compute sky/sun/fog colors from the time of day (0..1).
void ComputeSky(float time, SceneState& s);

// Camera-space transform of the held (bottom-right preview) block. The view is
// identity, so the model matrix maps the unit cube straight into view space;
// the renderer multiplies it by the corner-view projection on the CPU.
struct HeldItemTransform {
    mat4 model;
};

// Draw-call counts collected by Renderer::Render (one frame's worth).
struct RenderStats {
    int skyDrawCalls = 0;
    int worldDrawCalls = 0;
    int highlightDrawCalls = 0;
    int uiDrawCalls = 0;
    int totalDrawCalls = 0;
};

class Renderer {
public:
    struct UIVertex { float x, y, u, v; };

    RenderStats stats;

    ComPtr<ID3D12PipelineState> psoOpaque, psoCutout, psoTranslucent, psoSky, psoUI, psoBlit;
    ComPtr<ID3D12PipelineState> psoBlockOpaque, psoBlockTranslucent;
    ComPtr<ID3D12PipelineState> psoHeldOpaque, psoHeldCutout, psoHeldTranslucent;
    ComPtr<ID3D12PipelineState> psoPortal;
    ComPtr<ID3D12RootSignature> blitRootSignature;

    ComPtr<ID3D12Resource> uiVB[GpuContext::kMaxFrameCount];
    UIVertex* uiData[GpuContext::kMaxFrameCount] = {};
    UINT uiCapacity = 0;

    void Init();
    void Render(World& world, const SceneState& sc, int hotbarSlot, const uint8_t* hotbar, int hotbarCount,
                const HeldItemTransform& held, bool gravityGun, bool portalGun, const PortalSystem* portals);

private:
    ComPtr<ID3DBlob> Compile(const char* entry, const char* target);
    void CreateUiBuffers();
    void RenderScene(World& world, const SceneState& sc, const PortalSystem* portals);
    void BlitScene();
    void DrawHeldItem(const SceneState& sc, const HeldItemTransform& held, uint8_t blockId, bool gravityGun, bool portalGun);
    void DrawUI(int hotbarSlot, const uint8_t* hotbar, int hotbarCount);

    // Unit-cube mesh per block type, used to draw falling/dynamic blocks.
    GpuMesh& GetBlockMesh(uint8_t blockId);
    std::unordered_map<uint8_t, GpuMesh> blockMeshes;

    // Held-item meshes: per-face shaded cubes and camera-facing crosses.
    GpuMesh& GetHeldCubeMesh(uint8_t blockId);
    GpuMesh& GetHeldCrossMesh(uint8_t blockId);
    std::unordered_map<uint8_t, GpuMesh> heldCubeMeshes;
    std::unordered_map<uint8_t, GpuMesh> heldCrossMeshes;

    // Procedural gravity-gun mesh (built once, reused every frame while the
    // gravity gun is active).
    GpuMesh& GetGravityGunMesh();
    GpuMesh gravityGunMesh;

    // Procedural portal-gun mesh (built once, reused while the portal gun is
    // active), and a unit portal-opening quad (normal +Z, in the XY plane).
    GpuMesh& GetPortalGunMesh();
    GpuMesh portalGunMesh;
    GpuMesh& GetPortalQuadMesh();
    GpuMesh portalQuadMesh;
};
