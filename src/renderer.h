#pragma once
#include "common.h"
#include "d3d12_core.h"
#include "world.h"
#include "player.h"
#include "portal.h"

struct SceneState {
    float3 camPos;
    float3 fogOrigin;   // world position used for distance fog AND chunk culling.
                        // Main scene: == camPos. Portal view: == destination
                        // portal center, so the far portal's surroundings are not
                        // fogged/culled by the player's distance from the near one.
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
    float clipPlane[4];        // world-space clip plane (xyz normal, w = -dot(n,p));
                               // zero normal disables clipping
};

// Compute sky/sun/fog colors from the time of day (0..1).
void ComputeSky(float time, SceneState& s);

// Camera-space transform of the held (first-person viewmodel) block. The view
// is identity, so the model matrix maps the unit cube straight into view space;
// the renderer multiplies it by the main-camera projection on the CPU.
struct HeldItemTransform {
    mat4 model;
};

// One screen-space-agnostic particle cube (used for the grenade trajectory
// preview and the explosion fire/smoke particles).
struct ParticleRender {
    float3 pos;
    float size;
    float r, g, b, a;
};

// A short-lived, expanding flash rendered at the explosion position (instead of
// a full-screen flash).
struct FlashRender {
    float3 pos;
    float size;
    float r, g, b, a;
};

// Per-frame grenade visual state filled by the App and consumed by Renderer.
struct GrenadeVisualState {
    std::vector<float3> trajectory;        // world-space parabola preview points
    std::vector<ParticleRender> particles; // explosion particles
    std::vector<FlashRender> flashes;      // explosion-position flashes
    std::vector<ParticleRender> lightning; // gravity-gun launch lightning cubes
};

// Global scale for the held GLB gravity-gun model (defined in app.cpp next to
// g_heldItemScale). The model is uniformly scaled by this value before the
// regular held-item transform is applied.
extern float g_gravityGunScale;
extern float g_gravityGunOffsetX;
extern float g_gravityGunOffsetY;
extern float g_gravityGunYaw;
extern float g_gravityGunPitch;
extern float g_gravityGunRoll;
extern float g_portalGunOffsetX;
extern float g_portalGunOffsetY;
extern float g_portalGunYaw;
extern float g_portalGunPitch;
extern float g_portalGunRoll;
extern float g_portalGunScale;
extern float g_heldBlockOffsetX;
extern float g_heldBlockOffsetY;
extern float g_heldBlockYaw;
extern float g_heldBlockPitch;
extern float g_heldBlockRoll;
extern float g_heldBlockScale;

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
    struct UIVertex { float x, y, u, v; float r, g, b, a; };

    // Per-vertex colored held-model mesh (used by the portal-gun GLB, which has
    // materials with baseColorFactor but no textures).
    struct HeldColorVertex { float x, y, z; float u, v; float r, g, b, a; };

    // Per-instance data for instanced dynamic (falling) blocks. Bound to vertex
    // buffer slot 1 (per-instance data) and consumed by VSMain_BlockInst.
    struct DrawInstanceData {
        float flags[4];     // xyz = body position
        float rotCol0[4];   // body 3x3 rotation matrix columns
        float rotCol1[4];
        float rotCol2[4];
    };

    RenderStats stats;

    ComPtr<ID3D12PipelineState> psoOpaque, psoCutout, psoTranslucent, psoSky, psoUI, psoBlit;
    ComPtr<ID3D12PipelineState> psoBlockOpaque, psoBlockTranslucent;
    ComPtr<ID3D12PipelineState> psoBlockOpaqueInst, psoBlockTranslucentInst;
    ComPtr<ID3D12PipelineState> psoHeldOpaque, psoHeldCutout, psoHeldTranslucent;
    ComPtr<ID3D12PipelineState> psoGravityGun;
    ComPtr<ID3D12PipelineState> psoHeldColorOpaque, psoHeldColorBlend;
    ComPtr<ID3D12PipelineState> psoPortal;
    ComPtr<ID3D12PipelineState> psoPortalTex;
    ComPtr<ID3D12PipelineState> psoParticle;

    // MSAA variants for the scene passes, indexed 0/1/2 -> 2x/4x/8x.
    ComPtr<ID3D12PipelineState> psoCutoutMsaa[3], psoTranslucentMsaa[3], psoSkyMsaa[3];
    ComPtr<ID3D12PipelineState> psoBlockOpaqueInstMsaa[3], psoBlockTranslucentInstMsaa[3];
    ComPtr<ID3D12PipelineState> psoPortalMsaa[3], psoPortalTexMsaa[3], psoParticleMsaa[3];
    ComPtr<ID3D12RootSignature> blitRootSignature;

    ComPtr<ID3D12Resource> uiVB[GpuContext::kMaxFrameCount];
    UIVertex* uiData[GpuContext::kMaxFrameCount] = {};
    UINT uiCapacity = 0;

    ComPtr<ID3D12Resource> dynInstVB[GpuContext::kMaxFrameCount];
    DrawInstanceData* dynInstData[GpuContext::kMaxFrameCount] = {};
    UINT dynInstCapacity = 0;

    void Init();
    void Render(World& world, const SceneState& sc, int hotbarSlot, const uint8_t* hotbar, int hotbarCount,
                const HeldItemTransform& held, uint8_t heldBlockId, bool gravityGun, bool portalGun,
                const GrenadeVisualState* grenadeVis, const PortalSystem* portals);

private:
    ComPtr<ID3DBlob> Compile(const char* entry, const char* target);
    void CreateUiBuffers();
    void CreateInstanceBuffers();
    void RenderScene(World& world, const SceneState& sc, const PortalSystem* portals, bool mainToBackBuffer,
                     const GrenadeVisualState* grenadeVis);
    void BlitScene();
    void DrawHeldItem(const SceneState& sc, const HeldItemTransform& held, uint8_t blockId, bool gravityGun, bool portalGun);
    void DrawGrenadeSceneElements(const SceneState& sc, const GrenadeVisualState* gv, bool msaa);
    void DrawParticleCube(const float3& pos, float size, float r, float g, float b, float a, bool msaa);
    void DrawUI(int hotbarSlot, const uint8_t* hotbar, int hotbarCount);

    // ---------- Portal recursive rendering ----------
    // Depth of the recursive portal view (2 = a portal inside a portal).
    static constexpr int kPortalDepth = 2;
    // Render the world using `sc`'s camera into `color`'s portal target buffer
    // `writeBuf`. World fragments are clipped against `sc`'s clipPlane (the exit
    // portal's plane). The source portal (color) opening samples its own
    // recursive view (`sampleSourceBuf`, or a flat fallback tint when < 0).
    void RenderPortalView(World& world, const SceneState& sc, int color,
                          int writeBuf, int sampleSourceBuf, const PortalSystem* portals);

    // Build, from the main camera, a virtual camera that looks "through" the
    // source portal `src` out of the destination portal `dst` (parallax: the
    // player's eye is transported through the portal). Returns its view matrix
    // and camera position, and sets the world-space keep-plane (the exit portal's
    // plane) into `out.clipPlane`, which the shader uses to hide the exit wall.
    void BuildPortalScene(const SceneState& mainSc, const Portal& src, const Portal& dst, SceneState& out) const;

    // Draw the sky, chunk world (3 passes), and dynamic blocks for the current
    // scene, honoring the frame constants already bound. Portal openings are
    // NOT drawn here (handled separately so they can sample recursive textures).
    void DrawWorldContents(World& world, const SceneState& sc, bool msaa);

    // Draw a single portal's elliptical opening. When `sampleTex` is true the
    // opening samples the portal's recursive view `sampleBuf` (t1/s1); otherwise
    // it falls back to the flat blue/orange tint.
    void DrawPortalOpening(const Portal& P, int color, bool sampleTex, int sampleBuf, bool msaa);

    // Unit-cube mesh per block type, used to draw falling/dynamic blocks.
    GpuMesh& GetBlockMesh(uint8_t blockId);
    std::unordered_map<uint8_t, GpuMesh> blockMeshes;

    // Held-item meshes: per-face shaded cubes and camera-facing crosses.
    GpuMesh& GetHeldCubeMesh(uint8_t blockId);
    GpuMesh& GetHeldCrossMesh(uint8_t blockId);
    std::unordered_map<uint8_t, GpuMesh> heldCubeMeshes;
    std::unordered_map<uint8_t, GpuMesh> heldCrossMeshes;

    // Gravity-gun mesh and PBR textures loaded from a glTF/GLB model. The GLB
    // is parsed once in Init(); the GPU mesh is uploaded lazily on first use
    // (when the current frame command list is open).
    void LoadGravityGunAssets();
    GpuMesh& GetGravityGunMesh();
    GpuMesh gravityGunMesh;
    std::vector<WorldVertex> gravityGunCpuVerts;
    std::vector<uint32_t> gravityGunCpuIdx;
    ComPtr<ID3D12Resource> gravityGunBaseTex;
    ComPtr<ID3D12Resource> gravityGunEmissiveTex;
    bool gravityGunAssetsLoaded = false;

    // GLB portal-gun model (no textures; per-vertex material colors). Opaque
    // and alpha-blended (glass) triangles are split into two meshes.
    void LoadPortalGunAssets();
    GpuMesh& GetPortalGunMesh();
    GpuMesh& GetPortalGunBlendMesh();
    GpuMesh portalGunMesh;
    GpuMesh portalGunBlendMesh;
    std::vector<HeldColorVertex> portalGunCpuVerts;
    std::vector<uint32_t> portalGunCpuIdx;
    std::vector<HeldColorVertex> portalGunBlendCpuVerts;
    std::vector<uint32_t> portalGunBlendCpuIdx;
    bool portalGunAssetsLoaded = false;
    bool portalGunGltfValid = false;

    // Unit portal-opening quad (normal +Z, in the XY plane).
    GpuMesh& GetPortalQuadMesh();
    GpuMesh portalQuadMesh;
};
