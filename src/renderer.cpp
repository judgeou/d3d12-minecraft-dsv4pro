#include "renderer.h"
#include "shaders.h"
#include "texture_atlas.h"
#include "physics.h"

#define TINYGLTF_IMPLEMENTATION
#define TINYGLTF_NO_STB_IMAGE_WRITE
#define STB_IMAGE_IMPLEMENTATION
#include "tiny_gltf.h"

void ComputeSky(float time, SceneState& s) {
    s.time = time;
    float angle = time * 2.0f * (float)M_PI;
    float3 sun = Normalize({ cosf(angle), sinf(angle), 0.35f });
    s.sunDir = sun;
    float day = Clamp(sun.y * 1.6f, 0.0f, 1.0f);
    s.sunIntensity = day;

    float3 dayZenith = { 0.35f, 0.60f, 1.00f };
    float3 dayHorizon = { 0.78f, 0.87f, 1.00f };
    float3 nightZenith = { 0.015f, 0.02f, 0.07f };
    float3 nightHorizon = { 0.06f, 0.07f, 0.14f };
    s.skyZenith = Lerp(nightZenith, dayZenith, day);
    s.skyHorizon = Lerp(nightHorizon, dayHorizon, day);

    float3 warm = { 1.0f, 0.55f, 0.25f };
    float3 white = { 1.0f, 0.97f, 0.92f };
    s.sunColor = Lerp(warm, white, Clamp(sun.y * 2.5f, 0.0f, 1.0f));

    s.fogColor = s.skyHorizon;
    float3 dayAmb = { 0.42f, 0.47f, 0.58f };
    float3 nightAmb = { 0.07f, 0.08f, 0.13f };
    s.ambient = Lerp(nightAmb, dayAmb, day);

    // At night the player themselves become a light source (warm glow).
    s.playerLightColor = { 1.0f, 0.72f, 0.45f };
    s.playerLightRadius = 12.0f;
}

namespace {

ComPtr<ID3DBlob> CompileShader(const char* entry, const char* target) {
    ComPtr<ID3DBlob> code, err;
    HRESULT hr = D3DCompile(kShaderSource, strlen(kShaderSource), "embedded", nullptr, nullptr,
                            entry, target, 0, 0, &code, &err);
    if (FAILED(hr)) {
        if (err) {
            LogError("Shader %s compile failed:\n%.1500s", entry, (const char*)err->GetBufferPointer());
            char buf[2048];
            snprintf(buf, sizeof(buf), "Shader %s failed:\n%.1500s", entry, (const char*)err->GetBufferPointer());
            MessageBoxA(nullptr, buf, "Shader compile error", MB_ICONERROR);
        }
        ThrowIfFailed(hr, entry);
    }
    return code;
}

ComPtr<ID3D12PipelineState> MakePso(
    ID3D12RootSignature* rs, ID3DBlob* vs, ID3DBlob* ps,
    const D3D12_INPUT_ELEMENT_DESC* layout, UINT nLayout,
    D3D12_PRIMITIVE_TOPOLOGY_TYPE topo,
    const D3D12_BLEND_DESC& blend, bool depthWrite, D3D12_COMPARISON_FUNC depthFunc,
    bool depthEnable = true, UINT sampleCount = 1)
{
    D3D12_GRAPHICS_PIPELINE_STATE_DESC d = {};
    d.pRootSignature = rs;
    d.VS = { vs->GetBufferPointer(), vs->GetBufferSize() };
    d.PS = { ps->GetBufferPointer(), ps->GetBufferSize() };
    d.BlendState = blend;
    d.SampleMask = UINT_MAX;
    d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    d.RasterizerState.FrontCounterClockwise = FALSE;
    d.RasterizerState.DepthClipEnable = TRUE;
    d.DepthStencilState.DepthEnable = depthEnable;
    d.DepthStencilState.DepthWriteMask = depthWrite ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
    d.DepthStencilState.DepthFunc = depthFunc;
    d.DepthStencilState.StencilEnable = FALSE;
    d.DSVFormat = DXGI_FORMAT_D32_FLOAT;
    d.InputLayout = { layout, nLayout };
    d.PrimitiveTopologyType = topo;
    d.NumRenderTargets = 1;
    d.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.SampleDesc.Count = sampleCount;
    d.SampleDesc.Quality = 0;

    ComPtr<ID3D12PipelineState> pso;
    CHECK_HR(g_gpu.device->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&pso)));
    return pso;
}

// Pick the PSO whose sample count matches the currently bound scene target.
// `base` is the 1x PSO; `msaa` is the array of 2x/4x/8x variants.
static ID3D12PipelineState* SelectScenePso(ID3D12PipelineState* base,
                                           ComPtr<ID3D12PipelineState>* msaa) {
    switch (g_gpu.msaaCount) {
        case 2: return msaa[0].Get();
        case 4: return msaa[1].Get();
        case 8: return msaa[2].Get();
        default: return base;
    }
}

D3D12_BLEND_DESC OpaqueBlend() {
    D3D12_BLEND_DESC b = {};
    b.AlphaToCoverageEnable = FALSE;
    b.IndependentBlendEnable = FALSE;
    b.RenderTarget[0].BlendEnable = FALSE;
    b.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    return b;
}

D3D12_BLEND_DESC AlphaBlend() {
    D3D12_BLEND_DESC b = {};
    b.AlphaToCoverageEnable = FALSE;
    b.IndependentBlendEnable = FALSE;
    b.RenderTarget[0].BlendEnable = TRUE;
    b.RenderTarget[0].SrcBlend = D3D12_BLEND_SRC_ALPHA;
    b.RenderTarget[0].DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
    b.RenderTarget[0].BlendOp = D3D12_BLEND_OP_ADD;
    b.RenderTarget[0].SrcBlendAlpha = D3D12_BLEND_ONE;
    b.RenderTarget[0].DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
    b.RenderTarget[0].BlendOpAlpha = D3D12_BLEND_OP_ADD;
    b.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    return b;
}

} // namespace

namespace {

// ---- tinygltf / GLB helpers ---------------------------------------------

static bool ReadVec3Attrib(const tinygltf::Model& model, int accessorIndex,
                           std::vector<float3>& out) {
    out.clear();
    if (accessorIndex < 0 || accessorIndex >= (int)model.accessors.size()) return false;
    const tinygltf::Accessor& a = model.accessors[accessorIndex];
    if (a.type != TINYGLTF_TYPE_VEC3 || a.componentType != TINYGLTF_COMPONENT_TYPE_FLOAT) return false;
    if (a.bufferView < 0 || a.bufferView >= (int)model.bufferViews.size()) return false;
    const tinygltf::BufferView& bv = model.bufferViews[a.bufferView];
    if (bv.buffer < 0 || bv.buffer >= (int)model.buffers.size()) return false;
    const std::vector<unsigned char>& buf = model.buffers[bv.buffer].data;
    size_t stride = bv.byteStride ? bv.byteStride : sizeof(float) * 3;
    size_t base = bv.byteOffset + a.byteOffset;
    if (a.count == 0) return true;
    if (base + (a.count - 1) * stride + sizeof(float) * 3 > buf.size()) return false;
    out.resize(a.count);
    for (size_t i = 0; i < a.count; i++) {
        const unsigned char* p = buf.data() + base + i * stride;
        float x, y, z;
        memcpy(&x, p, 4); memcpy(&y, p + 4, 4); memcpy(&z, p + 8, 4);
        out[i] = { x, y, z };
    }
    return true;
}

static bool ReadVec2Attrib(const tinygltf::Model& model, int accessorIndex,
                           std::vector<float2>& out) {
    out.clear();
    if (accessorIndex < 0 || accessorIndex >= (int)model.accessors.size()) return false;
    const tinygltf::Accessor& a = model.accessors[accessorIndex];
    if (a.type != TINYGLTF_TYPE_VEC2 || a.componentType != TINYGLTF_COMPONENT_TYPE_FLOAT) return false;
    if (a.bufferView < 0 || a.bufferView >= (int)model.bufferViews.size()) return false;
    const tinygltf::BufferView& bv = model.bufferViews[a.bufferView];
    if (bv.buffer < 0 || bv.buffer >= (int)model.buffers.size()) return false;
    const std::vector<unsigned char>& buf = model.buffers[bv.buffer].data;
    size_t stride = bv.byteStride ? bv.byteStride : sizeof(float) * 2;
    size_t base = bv.byteOffset + a.byteOffset;
    if (a.count == 0) return true;
    if (base + (a.count - 1) * stride + sizeof(float) * 2 > buf.size()) return false;
    out.resize(a.count);
    for (size_t i = 0; i < a.count; i++) {
        const unsigned char* p = buf.data() + base + i * stride;
        float u, v;
        memcpy(&u, p, 4); memcpy(&v, p + 4, 4);
        out[i] = { u, v };
    }
    return true;
}

static bool ReadScalarIndices(const tinygltf::Model& model, int accessorIndex,
                              std::vector<uint32_t>& out) {
    out.clear();
    if (accessorIndex < 0 || accessorIndex >= (int)model.accessors.size()) return false;
    const tinygltf::Accessor& a = model.accessors[accessorIndex];
    if (a.type != TINYGLTF_TYPE_SCALAR) return false;
    if (a.bufferView < 0 || a.bufferView >= (int)model.bufferViews.size()) return false;
    const tinygltf::BufferView& bv = model.bufferViews[a.bufferView];
    if (bv.buffer < 0 || bv.buffer >= (int)model.buffers.size()) return false;
    const std::vector<unsigned char>& buf = model.buffers[bv.buffer].data;
    size_t compSize = 0;
    if (a.componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT) compSize = 4;
    else if (a.componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT) compSize = 2;
    else if (a.componentType == TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE) compSize = 1;
    else return false;
    size_t stride = bv.byteStride ? bv.byteStride : compSize;
    size_t base = bv.byteOffset + a.byteOffset;
    if (a.count == 0) return true;
    if (base + (a.count - 1) * stride + compSize > buf.size()) return false;
    out.resize(a.count);
    for (size_t i = 0; i < a.count; i++) {
        const unsigned char* p = buf.data() + base + i * stride;
        if (compSize == 4) memcpy(&out[i], p, 4);
        else if (compSize == 2) { uint16_t v; memcpy(&v, p, 2); out[i] = v; }
        else out[i] = *p;
    }
    return true;
}

static std::vector<std::vector<uint8_t>> BuildMipChainRGBA8(const std::vector<unsigned char>& rgba,
                                                            int w, int h) {
    std::vector<std::vector<uint8_t>> mips;
    if (w <= 0 || h <= 0 || rgba.size() < (size_t)w * h * 4) return mips;
    mips.push_back(std::vector<uint8_t>(rgba.begin(), rgba.begin() + (size_t)w * h * 4));
    int cw = w, ch = h;
    while (cw > 1 || ch > 1) {
        int nw = std::max(1, cw / 2);
        int nh = std::max(1, ch / 2);
        std::vector<uint8_t> dst((size_t)nw * nh * 4);
        for (int y = 0; y < nh; y++) {
            int y0 = y * 2;
            int y1 = std::min(ch - 1, y0 + 1);
            for (int x = 0; x < nw; x++) {
                int x0 = x * 2;
                int x1 = std::min(cw - 1, x0 + 1);
                for (int c = 0; c < 4; c++) {
                    int sum = mips.back()[(size_t)(y0 * cw + x0) * 4 + c]
                            + mips.back()[(size_t)(y0 * cw + x1) * 4 + c]
                            + mips.back()[(size_t)(y1 * cw + x0) * 4 + c]
                            + mips.back()[(size_t)(y1 * cw + x1) * 4 + c];
                    dst[(size_t)(y * nw + x) * 4 + c] = (uint8_t)((sum + 2) / 4);
                }
            }
        }
        mips.push_back(std::move(dst));
        cw = nw; ch = nh;
    }
    return mips;
}

static std::vector<std::vector<uint8_t>> MakeWhiteMipChain() {
    std::vector<std::vector<uint8_t>> mips;
    mips.push_back({ 255, 255, 255, 255 });
    return mips;
}

static void CreateModelTextureSrv(ComPtr<ID3D12Resource>& tex, UINT mipCount, int slot) {
    D3D12_SHADER_RESOURCE_VIEW_DESC srv = {};
    srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Texture2D.MostDetailedMip = 0;
    srv.Texture2D.MipLevels = mipCount ? mipCount : 1;
    srv.Texture2D.PlaneSlice = 0;
    srv.Texture2D.ResourceMinLODClamp = 0;
    g_gpu.device->CreateShaderResourceView(tex.Get(), &srv, g_gpu.SrvCpu(slot));
}

} // namespace

// Fill the per-frame constant buffer (b0) from a scene state. Shared by the
// main scene pass and every recursive portal-view pass (which differ only in
// viewProj / camPos / clipPlane).
static void FillFrameConstants(const SceneState& sc, FrameConstants* fc) {
    memset(fc, 0, sizeof(FrameConstants));
    SetMatColMajor(fc->viewProj, sc.viewProj);
    SetMatColMajor(fc->invViewProj, sc.invViewProj);
    fc->cameraPos[0] = sc.camPos.x; fc->cameraPos[1] = sc.camPos.y; fc->cameraPos[2] = sc.camPos.z; fc->cameraPos[3] = 1.0f;
    fc->sunDir[0] = sc.sunDir.x; fc->sunDir[1] = sc.sunDir.y; fc->sunDir[2] = sc.sunDir.z; fc->sunDir[3] = 1.0f;
    fc->sunColor[0] = sc.sunColor.x; fc->sunColor[1] = sc.sunColor.y; fc->sunColor[2] = sc.sunColor.z; fc->sunColor[3] = 1.0f;
    fc->skyZenith[0] = sc.skyZenith.x; fc->skyZenith[1] = sc.skyZenith.y; fc->skyZenith[2] = sc.skyZenith.z; fc->skyZenith[3] = 1.0f;
    fc->skyHorizon[0] = sc.skyHorizon.x; fc->skyHorizon[1] = sc.skyHorizon.y; fc->skyHorizon[2] = sc.skyHorizon.z; fc->skyHorizon[3] = 1.0f;
    fc->fogColor[0] = sc.fogColor.x; fc->fogColor[1] = sc.fogColor.y; fc->fogColor[2] = sc.fogColor.z; fc->fogColor[3] = 1.0f;
    fc->misc[0] = sc.fogStart; fc->misc[1] = sc.fogEnd; fc->misc[2] = sc.time; fc->misc[3] = sc.sunIntensity;
    fc->ambient[0] = sc.ambient.x; fc->ambient[1] = sc.ambient.y; fc->ambient[2] = sc.ambient.z; fc->ambient[3] = 1.0f;
    fc->playerLight[0] = sc.playerLightColor.x; fc->playerLight[1] = sc.playerLightColor.y;
    fc->playerLight[2] = sc.playerLightColor.z; fc->playerLight[3] = sc.playerLightRadius;
    fc->clipPlane[0] = sc.clipPlane[0]; fc->clipPlane[1] = sc.clipPlane[1];
    fc->clipPlane[2] = sc.clipPlane[2]; fc->clipPlane[3] = sc.clipPlane[3];
    fc->fogOrigin[0] = sc.fogOrigin.x; fc->fogOrigin[1] = sc.fogOrigin.y;
    fc->fogOrigin[2] = sc.fogOrigin.z; fc->fogOrigin[3] = 1.0f;
}

void Renderer::Init() {
    // Generate the procedural atlas and upload it.
    g_atlas.Generate();
    g_gpu.UploadTexture(g_gpu.atlasTex, g_atlas.mips, TextureAtlas::WIDTH, TextureAtlas::HEIGHT, DXGI_FORMAT_R8G8B8A8_UNORM);
    g_gpu.CreateAtlasSrv();

    ComPtr<ID3DBlob> vsWorld = CompileShader("VSMain_World", "vs_5_0");
    ComPtr<ID3DBlob> vsBlock = CompileShader("VSMain_Block", "vs_5_0");
    ComPtr<ID3DBlob> vsBlockInst = CompileShader("VSMain_BlockInst", "vs_5_0");
    ComPtr<ID3DBlob> psWorld = CompileShader("PSMain_World", "ps_5_0");
    ComPtr<ID3DBlob> psCutout = CompileShader("PSMain_Cutout", "ps_5_0");
    ComPtr<ID3DBlob> psWater = CompileShader("PSMain_Water", "ps_5_0");
    ComPtr<ID3DBlob> vsSky = CompileShader("VSMain_Sky", "vs_5_0");
    ComPtr<ID3DBlob> psSky = CompileShader("PSMain_Sky", "ps_5_0");
    ComPtr<ID3DBlob> vsUI = CompileShader("VSMain_UI", "vs_5_0");
    ComPtr<ID3DBlob> psUI = CompileShader("PSMain_UI", "ps_5_0");
    ComPtr<ID3DBlob> vsHeld = CompileShader("VSMain_Held", "vs_5_0");
    ComPtr<ID3DBlob> psHeld = CompileShader("PSMain_Held", "ps_5_0");
    ComPtr<ID3DBlob> psHeldCutout = CompileShader("PSMain_HeldCutout", "ps_5_0");
    ComPtr<ID3DBlob> psHeldTrans = CompileShader("PSMain_HeldTranslucent", "ps_5_0");
    ComPtr<ID3DBlob> psGravityGun = CompileShader("PSMain_GravityGun", "ps_5_0");
    ComPtr<ID3DBlob> vsHeldColor = CompileShader("VSMain_HeldColor", "vs_5_0");
    ComPtr<ID3DBlob> psHeldColor = CompileShader("PSMain_HeldColor", "ps_5_0");
    ComPtr<ID3DBlob> psPortal = CompileShader("PSMain_Portal", "ps_5_0");
    ComPtr<ID3DBlob> psPortalTex = CompileShader("PSMain_PortalTex", "ps_5_0");
    ComPtr<ID3DBlob> psParticle = CompileShader("PSMain_Particle", "ps_5_0");

    ID3D12RootSignature* rs = g_gpu.rootSignature.Get();

    D3D12_INPUT_ELEMENT_DESC worldLayout[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "COLOR", 0, DXGI_FORMAT_R32_FLOAT, 0, 20, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "COLOR", 1, DXGI_FORMAT_R32_FLOAT, 0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
    };
    D3D12_INPUT_ELEMENT_DESC heldColorLayout[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 20, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
    };
    D3D12_INPUT_ELEMENT_DESC uiLayout[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
    };
    // Slot 1 carries one DrawInstanceData per dynamic block instance.
    D3D12_INPUT_ELEMENT_DESC blockInstLayout[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "COLOR", 0, DXGI_FORMAT_R32_FLOAT, 0, 20, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "COLOR", 1, DXGI_FORMAT_R32_FLOAT, 0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 0, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1 },
        { "TEXCOORD", 2, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 16, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1 },
        { "TEXCOORD", 3, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 32, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1 },
        { "TEXCOORD", 4, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 48, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1 },
    };

    psoOpaque = MakePso(rs, vsWorld.Get(), psWorld.Get(), worldLayout, 4,
        D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, OpaqueBlend(), true, D3D12_COMPARISON_FUNC_LESS);
    psoCutout = MakePso(rs, vsWorld.Get(), psCutout.Get(), worldLayout, 4,
        D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, OpaqueBlend(), true, D3D12_COMPARISON_FUNC_LESS);
    psoTranslucent = MakePso(rs, vsWorld.Get(), psWater.Get(), worldLayout, 4,
        D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, AlphaBlend(), false, D3D12_COMPARISON_FUNC_LESS);
    // Dynamic (falling) blocks: same pixel shaders, but the vertex shader
    // translates a centered unit cube by flags.xyz (the body position).
    psoBlockOpaque = MakePso(rs, vsBlock.Get(), psWorld.Get(), worldLayout, 4,
        D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, OpaqueBlend(), true, D3D12_COMPARISON_FUNC_LESS);
    psoBlockTranslucent = MakePso(rs, vsBlock.Get(), psWater.Get(), worldLayout, 4,
        D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, AlphaBlend(), false, D3D12_COMPARISON_FUNC_LESS);
    // Instanced dynamic-block PSOs: one draw call per block type per pass.
    psoBlockOpaqueInst = MakePso(rs, vsBlockInst.Get(), psWorld.Get(), blockInstLayout, 8,
        D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, OpaqueBlend(), true, D3D12_COMPARISON_FUNC_LESS);
    psoBlockTranslucentInst = MakePso(rs, vsBlockInst.Get(), psWater.Get(), blockInstLayout, 8,
        D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, AlphaBlend(), false, D3D12_COMPARISON_FUNC_LESS);
    // Held-item viewmodel: same layout, but the vertex shader bakes the model
    // matrix into viewProj (view = identity) for the first-person viewmodel pass.
    psoHeldOpaque = MakePso(rs, vsHeld.Get(), psHeld.Get(), worldLayout, 4,
        D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, OpaqueBlend(), true, D3D12_COMPARISON_FUNC_LESS);
    psoHeldCutout = MakePso(rs, vsHeld.Get(), psHeldCutout.Get(), worldLayout, 4,
        D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, OpaqueBlend(), true, D3D12_COMPARISON_FUNC_LESS);
    psoHeldTranslucent = MakePso(rs, vsHeld.Get(), psHeldTrans.Get(), worldLayout, 4,
        D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, AlphaBlend(), false, D3D12_COMPARISON_FUNC_LESS);
    // Gravity gun: the held-item vertex shader (identity view, camera-space model)
    // but a dedicated pixel shader that samples the glTF base-color + emissive
    // textures through the linear clamp sampler.
    psoGravityGun = MakePso(rs, vsHeld.Get(), psGravityGun.Get(), worldLayout, 4,
        D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, OpaqueBlend(), true, D3D12_COMPARISON_FUNC_LESS);
    // Portal gun GLB: per-vertex colored mesh, split into opaque and
    // alpha-blended (glass) draws.
    psoHeldColorOpaque = MakePso(rs, vsHeldColor.Get(), psHeldColor.Get(), heldColorLayout, 3,
        D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, OpaqueBlend(), true, D3D12_COMPARISON_FUNC_LESS);
    psoHeldColorBlend = MakePso(rs, vsHeldColor.Get(), psHeldColor.Get(), heldColorLayout, 3,
        D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, AlphaBlend(), false, D3D12_COMPARISON_FUNC_LESS);
    // Portal openings: world-space quads drawn translucent (no depth write), the
    // vertex shader places them via flags.xyz + rotation (same path as blocks).
    psoPortal = MakePso(rs, vsBlock.Get(), psPortal.Get(), worldLayout, 4,
        D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, AlphaBlend(), false, D3D12_COMPARISON_FUNC_LESS);
    // Portal opening that displays the paired portal's view (recursive texture).
    psoPortalTex = MakePso(rs, vsBlock.Get(), psPortalTex.Get(), worldLayout, 4,
        D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, AlphaBlend(), false, D3D12_COMPARISON_FUNC_LESS);
    // Solid-color small cubes for the grenade trajectory and explosion particles.
    psoParticle = MakePso(rs, vsBlock.Get(), psParticle.Get(), worldLayout, 4,
        D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, AlphaBlend(), false, D3D12_COMPARISON_FUNC_LESS);
    psoSky = MakePso(rs, vsSky.Get(), psSky.Get(), nullptr, 0,
        D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, OpaqueBlend(), false, D3D12_COMPARISON_FUNC_ALWAYS);

    // MSAA variants for every PSO that draws into the main scene target.
    // They are indexed 0/1/2 -> 2x/4x/8x and selected at draw time so the
    // same draw code works for both MSAA and non-MSAA paths.
    {
        UINT msaaCounts[3] = { 2, 4, 8 };
        for (int i = 0; i < 3; i++) {
            UINT sc = msaaCounts[i];
            psoCutoutMsaa[i] = MakePso(rs, vsWorld.Get(), psCutout.Get(), worldLayout, 4,
                D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, OpaqueBlend(), true, D3D12_COMPARISON_FUNC_LESS, true, sc);
            psoTranslucentMsaa[i] = MakePso(rs, vsWorld.Get(), psWater.Get(), worldLayout, 4,
                D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, AlphaBlend(), false, D3D12_COMPARISON_FUNC_LESS, true, sc);
            psoBlockOpaqueInstMsaa[i] = MakePso(rs, vsBlockInst.Get(), psWorld.Get(), blockInstLayout, 8,
                D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, OpaqueBlend(), true, D3D12_COMPARISON_FUNC_LESS, true, sc);
            psoBlockTranslucentInstMsaa[i] = MakePso(rs, vsBlockInst.Get(), psWater.Get(), blockInstLayout, 8,
                D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, AlphaBlend(), false, D3D12_COMPARISON_FUNC_LESS, true, sc);
            psoPortalMsaa[i] = MakePso(rs, vsBlock.Get(), psPortal.Get(), worldLayout, 4,
                D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, AlphaBlend(), false, D3D12_COMPARISON_FUNC_LESS, true, sc);
            psoPortalTexMsaa[i] = MakePso(rs, vsBlock.Get(), psPortalTex.Get(), worldLayout, 4,
                D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, AlphaBlend(), false, D3D12_COMPARISON_FUNC_LESS, true, sc);
            psoParticleMsaa[i] = MakePso(rs, vsBlock.Get(), psParticle.Get(), worldLayout, 4,
                D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, AlphaBlend(), false, D3D12_COMPARISON_FUNC_LESS, true, sc);
            psoSkyMsaa[i] = MakePso(rs, vsSky.Get(), psSky.Get(), nullptr, 0,
                D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, OpaqueBlend(), false, D3D12_COMPARISON_FUNC_ALWAYS, true, sc);
        }
    }

    psoUI = MakePso(rs, vsUI.Get(), psUI.Get(), uiLayout, 3,
        D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, AlphaBlend(), false, D3D12_COMPARISON_FUNC_LESS, false);

    // Fullscreen blit: samples the offscreen scene target (t0) with a linear
    // clamp sampler (s0) and writes the back buffer. Uses its own root
    // signature so the scene target can be sampled smoothly (the game root
    // signature's sampler is nearest-point, which would look wrong when
    // up/down-scaling).
    {
        D3D12_DESCRIPTOR_RANGE range = {};
        range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        range.NumDescriptors = 1;
        range.BaseShaderRegister = 0;
        range.RegisterSpace = 0;
        range.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

        D3D12_ROOT_PARAMETER params[1] = {};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        params[0].DescriptorTable.NumDescriptorRanges = 1;
        params[0].DescriptorTable.pDescriptorRanges = &range;

        D3D12_STATIC_SAMPLER_DESC sampler = {};
        sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        sampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sampler.MipLODBias = 0;
        sampler.MaxAnisotropy = 1;
        sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        sampler.BorderColor = D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK;
        sampler.MinLOD = 0;
        sampler.MaxLOD = D3D12_FLOAT32_MAX;
        sampler.ShaderRegister = 0;
        sampler.RegisterSpace = 0;
        sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

        D3D12_ROOT_SIGNATURE_DESC rsd = {};
        rsd.NumParameters = 1;
        rsd.pParameters = params;
        rsd.NumStaticSamplers = 1;
        rsd.pStaticSamplers = &sampler;
        rsd.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;   // fullscreen triangle, no input layout

        ComPtr<ID3DBlob> sig, err;
        HRESULT hr = D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err);
        if (FAILED(hr)) {
            if (err) LogError("Blit root signature failed:\n%.1500s", (const char*)err->GetBufferPointer());
            ThrowIfFailed(hr, "Blit root signature");
        }
        CHECK_HR(g_gpu.device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(),
            IID_PPV_ARGS(&blitRootSignature)));

        ComPtr<ID3DBlob> vsBlit = CompileShader("VSMain_Blit", "vs_5_0");
        ComPtr<ID3DBlob> psBlit = CompileShader("PSMain_Blit", "ps_5_0");
        psoBlit = MakePso(blitRootSignature.Get(), vsBlit.Get(), psBlit.Get(), nullptr, 0,
            D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE, OpaqueBlend(), false, D3D12_COMPARISON_FUNC_ALWAYS, false);
    }

    CreateUiBuffers();
    CreateInstanceBuffers();
    LoadGravityGunAssets();
    LoadPortalGunAssets();
}

void Renderer::CreateUiBuffers() {
    uiCapacity = 16384;
    UINT64 size = (UINT64)uiCapacity * sizeof(UIVertex);
    D3D12_HEAP_PROPERTIES hp = {};
    hp.Type = D3D12_HEAP_TYPE_UPLOAD;
    hp.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    hp.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    hp.CreationNodeMask = 1; hp.VisibleNodeMask = 1;
    D3D12_RESOURCE_DESC rd = {};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = size; rd.Height = 1; rd.DepthOrArraySize = 1;
    rd.MipLevels = 1; rd.SampleDesc.Count = 1; rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    for (int i = 0; i < g_gpu.frameCount; i++) {
        CHECK_HR(g_gpu.device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&uiVB[i])));
        CHECK_HR(uiVB[i]->Map(0, nullptr, (void**)&uiData[i]));
    }
}

void Renderer::CreateInstanceBuffers() {
    dynInstCapacity = 4096;
    UINT64 size = (UINT64)dynInstCapacity * sizeof(DrawInstanceData);
    D3D12_HEAP_PROPERTIES hp = {};
    hp.Type = D3D12_HEAP_TYPE_UPLOAD;
    hp.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    hp.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    hp.CreationNodeMask = 1; hp.VisibleNodeMask = 1;
    D3D12_RESOURCE_DESC rd = {};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = size; rd.Height = 1; rd.DepthOrArraySize = 1;
    rd.MipLevels = 1; rd.SampleDesc.Count = 1; rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    for (int i = 0; i < g_gpu.frameCount; i++) {
        CHECK_HR(g_gpu.device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&dynInstVB[i])));
        CHECK_HR(dynInstVB[i]->Map(0, nullptr, (void**)&dynInstData[i]));
    }
}

namespace {
// Six faces of a unit cube centered on the origin. Each face's four corners are
// ordered (bottom-left, bottom-right, top-right, top-left) in the face's local
// view. Culling is disabled, so winding order is not important.
const float3 kCubeCorners[6][4] = {
    // +Y top
    { {-0.5f, 0.5f,-0.5f}, { 0.5f, 0.5f,-0.5f}, { 0.5f, 0.5f, 0.5f}, {-0.5f, 0.5f, 0.5f} },
    // -Y bottom
    { {-0.5f,-0.5f, 0.5f}, { 0.5f,-0.5f, 0.5f}, { 0.5f,-0.5f,-0.5f}, {-0.5f,-0.5f,-0.5f} },
    // +X
    { { 0.5f,-0.5f, 0.5f}, { 0.5f, 0.5f, 0.5f}, { 0.5f, 0.5f,-0.5f}, { 0.5f,-0.5f,-0.5f} },
    // -X
    { {-0.5f,-0.5f,-0.5f}, {-0.5f, 0.5f,-0.5f}, {-0.5f, 0.5f, 0.5f}, {-0.5f,-0.5f, 0.5f} },
    // +Z
    { { 0.5f,-0.5f, 0.5f}, { 0.5f, 0.5f, 0.5f}, {-0.5f, 0.5f, 0.5f}, {-0.5f,-0.5f, 0.5f} },
    // -Z
    { {-0.5f,-0.5f,-0.5f}, {-0.5f, 0.5f,-0.5f}, { 0.5f, 0.5f,-0.5f}, { 0.5f,-0.5f,-0.5f} },
};

// Per-face directional shading, matching the world mesher (top 1.0, bottom 0.5,
// east/west 0.8, north/south 0.6).
const float kFaceShade[6] = { 1.0f, 0.5f, 0.8f, 0.8f, 0.6f, 0.6f };
} // namespace

namespace {

struct FrustumPlane {
    float x, y, z, w;
};

// Extract the six view-frustum planes from a left-handed D3D12 clip-space
// matrix (m is column-major, and HLSL `mul(matrix, vector)` applies M*v).
// The planes point inward; a point p is inside when dot(n, p) + w >= 0.
void ExtractFrustumPlanes(const mat4& m, FrustumPlane p[6]) {
    float rows[4][4];
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++)
            rows[r][c] = m.m[c][r];
    auto set = [&](int i, float x, float y, float z, float w) {
        float len = sqrtf(x * x + y * y + z * z);
        if (len > 1e-8f) { x /= len; y /= len; z /= len; w /= len; }
        p[i] = { x, y, z, w };
    };
    // D3D clip space: -w <= x <= w, -w <= y <= w, 0 <= z <= w.
    set(0, rows[0][0] + rows[3][0], rows[0][1] + rows[3][1], rows[0][2] + rows[3][2], rows[0][3] + rows[3][3]); // left
    set(1, rows[3][0] - rows[0][0], rows[3][1] - rows[0][1], rows[3][2] - rows[0][2], rows[3][3] - rows[0][3]); // right
    set(2, rows[1][0] + rows[3][0], rows[1][1] + rows[3][1], rows[1][2] + rows[3][2], rows[1][3] + rows[3][3]); // bottom
    set(3, rows[3][0] - rows[1][0], rows[3][1] - rows[1][1], rows[3][2] - rows[1][2], rows[3][3] - rows[1][3]); // top
    set(4, rows[2][0], rows[2][1], rows[2][2], rows[2][3]);                                                     // near
    set(5, rows[3][0] - rows[2][0], rows[3][1] - rows[2][1], rows[3][2] - rows[2][2], rows[3][3] - rows[2][3]); // far
}

bool FrustumCullsBox(const FrustumPlane p[6], const float3& mn, const float3& mx) {
    for (int i = 0; i < 6; i++) {
        // The box corner farthest along the plane normal; if even that corner
        // is behind the plane, the whole box is outside.
        float3 q = {
            p[i].x > 0.0f ? mx.x : mn.x,
            p[i].y > 0.0f ? mx.y : mn.y,
            p[i].z > 0.0f ? mx.z : mn.z,
        };
        if (p[i].x * q.x + p[i].y * q.y + p[i].z * q.z + p[i].w < 0.0f)
            return true;
    }
    return false;
}

bool FrustumCullsSphere(const FrustumPlane p[6], const float3& center, float radius) {
    for (int i = 0; i < 6; i++) {
        float d = p[i].x * center.x + p[i].y * center.y + p[i].z * center.z + p[i].w;
        if (d < -radius)
            return true;
    }
    return false;
}

} // namespace

GpuMesh& Renderer::GetBlockMesh(uint8_t blockId) {
    auto it = blockMeshes.find(blockId);
    if (it != blockMeshes.end()) return it->second;

    const BlockDef& def = BlockDefOf(blockId);
    int tiles[6] = { def.texTop, def.texBottom, def.texSide, def.texSide, def.texSide, def.texSide };

    std::vector<WorldVertex> verts;
    std::vector<uint32_t> idx;
    verts.reserve(24);
    idx.reserve(36);

    for (int f = 0; f < 6; f++) {
        float u0, v0, u1, v1;
        g_atlas.TileUV(tiles[f], u0, v0, u1, v1);
        float uv[4][2] = { { u0, v0 }, { u1, v0 }, { u1, v1 }, { u0, v1 } };
        uint32_t base = (uint32_t)verts.size();
        for (int k = 0; k < 4; k++) {
            WorldVertex wv;
            wv.x = kCubeCorners[f][k].x;
            wv.y = kCubeCorners[f][k].y;
            wv.z = kCubeCorners[f][k].z;
            wv.u = uv[k][0];
            wv.v = uv[k][1];
            wv.bright = 1.0f;
            wv.emissive = (blockId == B_LogOak || blockId == B_LeavesOak) ? 1.0f : 0.0f;
            verts.push_back(wv);
        }
        idx.push_back(base + 0);
        idx.push_back(base + 1);
        idx.push_back(base + 2);
        idx.push_back(base + 0);
        idx.push_back(base + 2);
        idx.push_back(base + 3);
    }

    GpuMesh m;
    g_gpu.UploadMesh(verts.data(), (UINT)sizeof(WorldVertex), (UINT)verts.size(),
                     idx.data(), (UINT)idx.size(), m);
    blockMeshes[blockId] = m;
    return blockMeshes[blockId];
}

GpuMesh& Renderer::GetHeldCubeMesh(uint8_t blockId) {
    auto it = heldCubeMeshes.find(blockId);
    if (it != heldCubeMeshes.end()) return it->second;

    const BlockDef& def = BlockDefOf(blockId);
    int tiles[6] = { def.texTop, def.texBottom, def.texSide, def.texSide, def.texSide, def.texSide };

    std::vector<WorldVertex> verts;
    std::vector<uint32_t> idx;
    verts.reserve(24);
    idx.reserve(36);

    for (int f = 0; f < 6; f++) {
        float u0, v0, u1, v1;
        g_atlas.TileUV(tiles[f], u0, v0, u1, v1);
        float uv[4][2] = { { u0, v0 }, { u1, v0 }, { u1, v1 }, { u0, v1 } };
        uint32_t base = (uint32_t)verts.size();
        for (int k = 0; k < 4; k++) {
            WorldVertex wv;
            wv.x = kCubeCorners[f][k].x;
            wv.y = kCubeCorners[f][k].y;
            wv.z = kCubeCorners[f][k].z;
            wv.u = uv[k][0];
            wv.v = uv[k][1];
            wv.bright = kFaceShade[f];
            wv.emissive = 0.0f;
            verts.push_back(wv);
        }
        idx.push_back(base + 0);
        idx.push_back(base + 1);
        idx.push_back(base + 2);
        idx.push_back(base + 0);
        idx.push_back(base + 2);
        idx.push_back(base + 3);
    }

    GpuMesh m;
    g_gpu.UploadMesh(verts.data(), (UINT)sizeof(WorldVertex), (UINT)verts.size(),
                     idx.data(), (UINT)idx.size(), m);
    heldCubeMeshes[blockId] = m;
    return heldCubeMeshes[blockId];
}

GpuMesh& Renderer::GetHeldCrossMesh(uint8_t blockId) {
    auto it = heldCrossMeshes.find(blockId);
    if (it != heldCrossMeshes.end()) return it->second;

    const BlockDef& def = BlockDefOf(blockId);
    float u0, v0, u1, v1;
    g_atlas.TileUV(def.texTop, u0, v0, u1, v1);

    // Two vertical quads crossing at 90 degrees (an X seen from above),
    // centered on the origin and billboard-facing the camera (+Z).
    WorldVertex q[8];
    // Quad 1 (diagonal \ when seen from above).
    q[0] = { -0.5f, -0.5f, -0.5f, u0, v1, 1.0f, 0.0f };
    q[1] = {  0.5f, -0.5f,  0.5f, u1, v1, 1.0f, 0.0f };
    q[2] = {  0.5f,  0.5f,  0.5f, u1, v0, 1.0f, 0.0f };
    q[3] = { -0.5f,  0.5f, -0.5f, u0, v0, 1.0f, 0.0f };
    // Quad 2 (diagonal /).
    q[4] = { -0.5f, -0.5f,  0.5f, u1, v1, 0.9f, 0.0f };
    q[5] = {  0.5f, -0.5f, -0.5f, u0, v1, 0.9f, 0.0f };
    q[6] = {  0.5f,  0.5f, -0.5f, u0, v0, 0.9f, 0.0f };
    q[7] = { -0.5f,  0.5f,  0.5f, u1, v0, 0.9f, 0.0f };

    std::vector<WorldVertex> verts(q, q + 8);
    uint32_t idx[12] = {
        0, 1, 2, 0, 2, 3,
        4, 5, 6, 4, 6, 7,
    };

    GpuMesh m;
    g_gpu.UploadMesh(verts.data(), (UINT)sizeof(WorldVertex), (UINT)verts.size(),
                     idx, 12, m);
    heldCrossMeshes[blockId] = m;
    return heldCrossMeshes[blockId];
}

void Renderer::LoadGravityGunAssets() {
    if (gravityGunAssetsLoaded) return;
    gravityGunAssetsLoaded = true;

    // The model is a glTF binary (.glb) with a single mesh, one PBR material,
    // and four embedded PNG textures. We use the base-color and emissive maps;
    // the mesh itself is re-centered and re-oriented so the longest axis (the
    // barrel, stored as +Z in the source asset) maps to +X and +Y stays up,
    // matching the held-item orientation used by the procedural guns.
    tinygltf::Model model;
    tinygltf::TinyGLTF loader;
    std::string err, warn;
    const char* paths[] = {
        "assets/models/half_life_2_gravity_gun.glb",
        "../assets/models/half_life_2_gravity_gun.glb",
    };
    bool loaded = false;
    for (const char* path : paths) {
        err.clear(); warn.clear();
        if (loader.LoadBinaryFromFile(&model, &err, &warn, path)) {
            loaded = true;
            break;
        }
        LogError("LoadBinaryFromFile('%s') failed: %s", path, err.c_str());
    }
    if (!loaded) {
        LogError("Gravity-gun GLB could not be loaded; held model will fall back to a placeholder cube");
    }

    // Find the first triangle primitive from the first mesh that has both
    // POSITION and indices. The Half-Life 2 GLB has exactly one such primitive.
    const tinygltf::Primitive* prim = nullptr;
    if (loaded) {
        for (const auto& mesh : model.meshes) {
            for (const auto& p : mesh.primitives) {
                if (p.mode != TINYGLTF_MODE_TRIANGLES && p.mode != -1) continue;
                if (p.attributes.find("POSITION") == p.attributes.end()) continue;
                if (p.indices < 0) continue;
                prim = &p;
                break;
            }
            if (prim) break;
        }
    }
    if (!prim) loaded = false;

    if (loaded) {
        std::vector<float3> positions;
        std::vector<float3> normals;
        std::vector<float2> uvs;
        std::vector<uint32_t> indices;
        auto posIt = prim->attributes.find("POSITION");
        auto nrmIt = prim->attributes.find("NORMAL");
        auto uvIt = prim->attributes.find("TEXCOORD_0");
        loaded = ReadVec3Attrib(model, posIt->second, positions);
        if (nrmIt != prim->attributes.end()) ReadVec3Attrib(model, nrmIt->second, normals);
        if (uvIt != prim->attributes.end()) ReadVec2Attrib(model, uvIt->second, uvs);
        loaded = loaded && ReadScalarIndices(model, prim->indices, indices);
        if (!loaded || positions.empty() || indices.empty()) {
            LogError("Gravity-gun GLB has invalid mesh accessors");
            loaded = false;
        } else {
            if (uvs.size() != positions.size()) uvs.assign(positions.size(), float2{0.0f, 0.0f});
            if (normals.size() != positions.size()) normals.assign(positions.size(), float3{0.0f, 1.0f, 0.0f});

            // Re-orient: old +Z (barrel) -> new +X, old +Y stays +Y. This is a
            // 90-degree rotation around Y, preserving the model's up direction.
            mat4 rotate = RotateYMat(-(float)M_PI / 2.0f);
            std::vector<float3> rpos(positions.size());
            std::vector<float3> rnrm(positions.size());
            float3 mn = { FLT_MAX, FLT_MAX, FLT_MAX };
            float3 mx = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
            for (size_t i = 0; i < positions.size(); i++) {
                rpos[i] = TransformPoint(rotate, positions[i]);
                rnrm[i] = Normalize(TransformPoint(rotate, normals[i]));
                mn.x = std::min(mn.x, rpos[i].x); mn.y = std::min(mn.y, rpos[i].y); mn.z = std::min(mn.z, rpos[i].z);
                mx.x = std::max(mx.x, rpos[i].x); mx.y = std::max(mx.y, rpos[i].y); mx.z = std::max(mx.z, rpos[i].z);
            }
            float3 center = { (mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f, (mn.z + mx.z) * 0.5f };
            float spanX = mx.x - mn.x, spanY = mx.y - mn.y, spanZ = mx.z - mn.z;
            float maxSpan = std::max(spanX, std::max(spanY, spanZ));
            float invMaxSpan = maxSpan > 1e-6f ? 1.0f / maxSpan : 1.0f;

            // The mesh is stored with its longest axis normalized to 1.0. The
            // user-controlled `g_gravityGunScale` is applied at draw time so it
            // can be clamped against the corner viewport's left/top edges
            // (the viewmodel is free to extend toward the screen edges).
            float3 heroLight = Normalize({ 0.35f, 0.70f, 0.80f });

            gravityGunCpuVerts.resize(positions.size());
            for (size_t i = 0; i < positions.size(); i++) {
                float3 p = { (rpos[i].x - center.x) * invMaxSpan,
                             (rpos[i].y - center.y) * invMaxSpan,
                             (rpos[i].z - center.z) * invMaxSpan };
                float ndl = std::max(0.0f, Dot(rnrm[i], heroLight));
                gravityGunCpuVerts[i] = { p.x, p.y, p.z, uvs[i].x, uvs[i].y, 0.35f + 0.65f * ndl, 0.0f };
            }
            gravityGunCpuIdx = std::move(indices);
            LogError("Gravity-gun GLB loaded: %zu vertices, %zu indices, span %.2f",
                     gravityGunCpuVerts.size(), gravityGunCpuIdx.size(), maxSpan);
        }
    }

    // Create the two model textures (base color + emissive) in the shared
    // shader-visible SRV heap, at slots reserved after the atlas and portal
    // SRVs. If the model did not provide usable images we still create 1x1
    // white placeholders so the gravity-gun PSO always has valid bindings.
    auto loadImage = [&](int texIndex, ComPtr<ID3D12Resource>& tex, int slot) {
        int imgIndex = -1;
        if (loaded && texIndex >= 0 && texIndex < (int)model.textures.size()) {
            imgIndex = model.textures[texIndex].source;
        }
        if (imgIndex < 0 || imgIndex >= (int)model.images.size()) {
            auto mips = MakeWhiteMipChain();
            g_gpu.UploadTexture(tex, mips, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM);
            CreateModelTextureSrv(tex, (UINT)mips.size(), slot);
            return;
        }
        const tinygltf::Image& img = model.images[imgIndex];
        if (img.width <= 0 || img.height <= 0 || img.component != 4 || img.bits != 8 ||
            img.image.size() < (size_t)img.width * img.height * 4) {
            auto mips = MakeWhiteMipChain();
            g_gpu.UploadTexture(tex, mips, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM);
            CreateModelTextureSrv(tex, (UINT)mips.size(), slot);
            return;
        }
        auto mips = BuildMipChainRGBA8(img.image, img.width, img.height);
        g_gpu.UploadTexture(tex, mips, img.width, img.height, DXGI_FORMAT_R8G8B8A8_UNORM);
        CreateModelTextureSrv(tex, (UINT)mips.size(), slot);
    };

    int baseTexIndex = -1;
    int emissiveTexIndex = -1;
    if (loaded && !model.materials.empty()) {
        const tinygltf::Material& mat = model.materials[0];
        baseTexIndex = mat.pbrMetallicRoughness.baseColorTexture.index;
        emissiveTexIndex = mat.emissiveTexture.index;
    }
    loadImage(baseTexIndex, gravityGunBaseTex, GpuContext::kModelTextureSrvBase);
    loadImage(emissiveTexIndex, gravityGunEmissiveTex, GpuContext::kModelTextureSrvBase + 1);
}

GpuMesh& Renderer::GetGravityGunMesh() {
    if (gravityGunMesh.indexCount != 0) return gravityGunMesh;

    if (!gravityGunAssetsLoaded) LoadGravityGunAssets();

    if (!gravityGunCpuVerts.empty()) {
        GpuMesh m;
        g_gpu.UploadMesh(gravityGunCpuVerts.data(), (UINT)sizeof(WorldVertex),
                         (UINT)gravityGunCpuVerts.size(),
                         gravityGunCpuIdx.data(), (UINT)gravityGunCpuIdx.size(), m);
        gravityGunMesh = m;
        return gravityGunMesh;
    }

    // Last-resort placeholder if the GLB is missing/invalid: a simple stone
    // cube, drawn through the normal held-block path (see DrawHeldItem).
    gravityGunMesh = GetHeldCubeMesh(B_Stone);
    return gravityGunMesh;
}

void Renderer::LoadPortalGunAssets() {
    if (portalGunAssetsLoaded) return;
    portalGunAssetsLoaded = true;

    tinygltf::Model model;
    tinygltf::TinyGLTF loader;
    std::string err, warn;
    const char* paths[] = {
        "assets/models/portal_gun_not_mine.glb",
        "../assets/models/portal_gun_not_mine.glb",
    };
    bool loaded = false;
    for (const char* path : paths) {
        err.clear(); warn.clear();
        if (loader.LoadBinaryFromFile(&model, &err, &warn, path)) {
            loaded = true;
            break;
        }
        LogError("LoadBinaryFromFile('%s') failed: %s", path, err.c_str());
    }
    if (!loaded) {
        LogError("Portal-gun GLB could not be loaded; using fallback cube");
    }

    struct RawPortalVertex {
        float3 p;
        float3 n;
        float2 uv;
        int mat;
    };
    std::vector<RawPortalVertex> rawVerts;
    std::vector<uint32_t> rawIdx;

    if (loaded) {
        for (const auto& mesh : model.meshes) {
            for (const auto& prim : mesh.primitives) {
                if (prim.mode != TINYGLTF_MODE_TRIANGLES && prim.mode != -1) continue;
                auto posIt = prim.attributes.find("POSITION");
                auto nrmIt = prim.attributes.find("NORMAL");
                auto uvIt = prim.attributes.find("TEXCOORD_0");
                if (posIt == prim.attributes.end() || prim.indices < 0) continue;

                std::vector<float3> positions;
                std::vector<float3> normals;
                std::vector<float2> uvs;
                std::vector<uint32_t> indices;
                if (!ReadVec3Attrib(model, posIt->second, positions)) continue;
                if (nrmIt != prim.attributes.end()) ReadVec3Attrib(model, nrmIt->second, normals);
                if (uvIt != prim.attributes.end()) ReadVec2Attrib(model, uvIt->second, uvs);
                if (!ReadScalarIndices(model, prim.indices, indices)) continue;
                if (positions.empty() || indices.empty()) continue;
                if (normals.size() != positions.size()) normals.assign(positions.size(), float3{0.0f, 1.0f, 0.0f});
                if (uvs.size() != positions.size()) uvs.assign(positions.size(), float2{0.0f, 0.0f});

                int matIdx = (prim.material >= 0 && prim.material < (int)model.materials.size()) ? prim.material : 0;
                uint32_t base = (uint32_t)rawVerts.size();
                for (size_t i = 0; i < positions.size(); i++)
                    rawVerts.push_back({ positions[i], normals[i], uvs[i], matIdx });
                for (uint32_t idx : indices)
                    rawIdx.push_back(base + idx);
            }
        }
    }

    if (!rawVerts.empty() && !rawIdx.empty()) {
        portalGunGltfValid = true;
        // Re-orient the source asset to the held-item convention (+X barrel,
        // +Y up). The portal-gun model is stored with the barrel along +Y, so
        // newX = oldY, newY = oldZ, newZ = oldX.
        float3 mn = { FLT_MAX, FLT_MAX, FLT_MAX };
        float3 mx = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
        for (const auto& v : rawVerts) {
            float3 rp = { v.p.y, v.p.z, v.p.x };
            mn.x = std::min(mn.x, rp.x); mn.y = std::min(mn.y, rp.y); mn.z = std::min(mn.z, rp.z);
            mx.x = std::max(mx.x, rp.x); mx.y = std::max(mx.y, rp.y); mx.z = std::max(mx.z, rp.z);
        }
        float3 center = { (mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f, (mn.z + mx.z) * 0.5f };
        float spanX = mx.x - mn.x, spanY = mx.y - mn.y, spanZ = mx.z - mn.z;
        float maxSpan = std::max(spanX, std::max(spanY, spanZ));
        float invMaxSpan = maxSpan > 1e-6f ? 1.4f / maxSpan : 1.0f;
        float3 heroLight = Normalize({ 0.35f, 0.70f, 0.80f });

        std::vector<uint32_t> remap(rawVerts.size(), UINT32_MAX);
        std::vector<uint8_t> isBlend(rawVerts.size(), 0);
        portalGunCpuVerts.clear();
        portalGunCpuIdx.clear();
        portalGunBlendCpuVerts.clear();
        portalGunBlendCpuIdx.clear();

        for (size_t i = 0; i < rawVerts.size(); i++) {
            const auto& v = rawVerts[i];
            float3 rp = { v.p.y, v.p.z, v.p.x };
            float3 rn = Normalize({ v.n.y, v.n.z, v.n.x });
            float3 p = { (rp.x - center.x) * invMaxSpan,
                         (rp.y - center.y) * invMaxSpan,
                         (rp.z - center.z) * invMaxSpan };
            float ndl = std::max(0.0f, Dot(rn, heroLight));
            float bright = 0.45f + 0.55f * ndl;

            const tinygltf::Material& mat = model.materials[rawVerts[i].mat];
            const std::vector<double>& cf = mat.pbrMetallicRoughness.baseColorFactor;
            float r = cf.size() > 0 ? (float)cf[0] : 1.0f;
            float g = cf.size() > 1 ? (float)cf[1] : 1.0f;
            float b = cf.size() > 2 ? (float)cf[2] : 1.0f;
            float a = cf.size() > 3 ? (float)cf[3] : 1.0f;
            bool blend = (mat.alphaMode == "BLEND") || a < 0.999f;

            HeldColorVertex cv;
            cv.x = p.x; cv.y = p.y; cv.z = p.z;
            cv.u = v.uv.x; cv.v = v.uv.y;
            cv.r = r * bright; cv.g = g * bright; cv.b = b * bright; cv.a = a;
            if (blend) {
                remap[i] = (uint32_t)portalGunBlendCpuVerts.size();
                isBlend[i] = 1;
                portalGunBlendCpuVerts.push_back(cv);
            } else {
                remap[i] = (uint32_t)portalGunCpuVerts.size();
                isBlend[i] = 0;
                portalGunCpuVerts.push_back(cv);
            }
        }

        for (uint32_t idx : rawIdx) {
            if (idx >= remap.size()) continue;
            uint32_t dst = remap[idx];
            if (dst == UINT32_MAX) continue;
            if (isBlend[idx]) portalGunBlendCpuIdx.push_back(dst);
            else portalGunCpuIdx.push_back(dst);
        }
    }

    // If the GLB did not yield usable geometry, create a simple white cube so
    // the portal-gun path still has a mesh to draw.
    if (portalGunCpuVerts.empty() && portalGunBlendCpuVerts.empty()) {
        portalGunCpuVerts.clear();
        portalGunCpuIdx.clear();
        for (int f = 0; f < 6; f++) {
            uint32_t base = (uint32_t)portalGunCpuVerts.size();
            for (int k = 0; k < 4; k++) {
                HeldColorVertex cv;
                cv.x = kCubeCorners[f][k].x;
                cv.y = kCubeCorners[f][k].y;
                cv.z = kCubeCorners[f][k].z;
                cv.u = (k == 0 || k == 3) ? 0.0f : 1.0f;
                cv.v = (k == 0 || k == 1) ? 0.0f : 1.0f;
                cv.r = 0.9f; cv.g = 0.9f; cv.b = 0.9f; cv.a = 1.0f;
                portalGunCpuVerts.push_back(cv);
            }
            portalGunCpuIdx.push_back(base + 0);
            portalGunCpuIdx.push_back(base + 1);
            portalGunCpuIdx.push_back(base + 2);
            portalGunCpuIdx.push_back(base + 0);
            portalGunCpuIdx.push_back(base + 2);
            portalGunCpuIdx.push_back(base + 3);
        }
    }

    LogError("Portal-gun GLB loaded: %zu opaque verts, %zu opaque idx, %zu blend verts, %zu blend idx",
             portalGunCpuVerts.size(), portalGunCpuIdx.size(),
             portalGunBlendCpuVerts.size(), portalGunBlendCpuIdx.size());
}

GpuMesh& Renderer::GetPortalGunMesh() {
    if (portalGunMesh.indexCount != 0) return portalGunMesh;
    if (!portalGunAssetsLoaded) LoadPortalGunAssets();

    if (!portalGunCpuVerts.empty()) {
        GpuMesh m;
        g_gpu.UploadMesh(portalGunCpuVerts.data(), (UINT)sizeof(HeldColorVertex),
                         (UINT)portalGunCpuVerts.size(),
                         portalGunCpuIdx.data(), (UINT)portalGunCpuIdx.size(), m);
        portalGunMesh = m;
        return portalGunMesh;
    }

    GpuMesh m;
    HeldColorVertex v = { 0,0,0,0,0,0.9f,0.9f,0.9f,1.0f };
    uint32_t idx = 0;
    g_gpu.UploadMesh(&v, (UINT)sizeof(HeldColorVertex), 1, &idx, 1, m);
    portalGunMesh = m;
    return portalGunMesh;
}

GpuMesh& Renderer::GetPortalGunBlendMesh() {
    if (portalGunBlendMesh.indexCount != 0) return portalGunBlendMesh;
    if (!portalGunAssetsLoaded) LoadPortalGunAssets();

    if (!portalGunBlendCpuVerts.empty()) {
        GpuMesh m;
        g_gpu.UploadMesh(portalGunBlendCpuVerts.data(), (UINT)sizeof(HeldColorVertex),
                         (UINT)portalGunBlendCpuVerts.size(),
                         portalGunBlendCpuIdx.data(), (UINT)portalGunBlendCpuIdx.size(), m);
        portalGunBlendMesh = m;
        return portalGunBlendMesh;
    }

    // No blend geometry: return the opaque mesh so the draw call can be skipped
    // by the caller (indexCount will be zero).
    portalGunBlendMesh = GetPortalGunMesh();
    return portalGunBlendMesh;
}

GpuMesh& Renderer::GetPortalQuadMesh() {
    if (portalQuadMesh.indexCount != 0) return portalQuadMesh;

    // Unit disc (radius 1) in the XY plane, centered on the origin with +Z as its
    // normal. The draw call scales it to each portal's elliptical half-axes
    // (rotCol0 = u*rU, rotCol1 = v*rV) and orients it with rotCol2 = n.
    const int N = 40;   // rim segments

    std::vector<WorldVertex> verts;
    std::vector<uint32_t> idx;
    verts.reserve(N + 1);
    idx.reserve(N * 3);

    verts.push_back({ 0.0f, 0.0f, 0.0f, 0.5f, 0.5f, 1.0f, 0.0f });
    for (int i = 0; i <= N; i++) {
        float a = (float)i / (float)N * 2.0f * (float)M_PI;
        float ca = cosf(a), sa = sinf(a);
        verts.push_back({ ca, sa, 0.0f, ca * 0.5f + 0.5f, 0.5f - sa * 0.5f, 1.0f, 0.0f });
    }
    for (int i = 0; i < N; i++) {
        idx.push_back(0);
        idx.push_back(1 + i);
        idx.push_back(1 + i + 1);
    }

    GpuMesh m;
    g_gpu.UploadMesh(verts.data(), (UINT)sizeof(WorldVertex), (UINT)verts.size(),
                     idx.data(), (UINT)idx.size(), m);
    portalQuadMesh = m;
    return portalQuadMesh;
}

// ---------------------------------------------------------------------------
// Portal recursive rendering helpers
// ---------------------------------------------------------------------------

namespace {

// Mirror a world POSITION through src -> dst for the portal CAMERA (n component
// FLIPPED). This places the virtual eye on the FAR side of the destination
// portal, like a mirror image, so geometry in front of `dst` lands at the
// correct apparent depth and near blocks are never left behind the camera.
// (Deliberately different from PortalSystem::TransformPos, which PRESERVES the
// n sign to actually TELEPORT the player/blocks to the approachable side.)
float3 PortalTransportPos(const Portal& src, const Portal& dst, const float3& p) {
    float3 d = p - src.center;
    float du = Dot(d, src.u), dv = Dot(d, src.v), dn = Dot(d, src.n);
    return dst.center + dst.u * du + dst.v * dv - dst.n * dn;
}

// Mirror a world DIRECTION through src -> dst (n component FLIPPED), matching
// PortalTransportPos so the two form one consistent reflection. This is the
// handedness-reversing transform that makes the virtual camera look "out of"
// the destination portal the way the eye looked "into" the source portal.
float3 PortalTransportDir(const Portal& src, const Portal& dst, const float3& v) {
    float du = Dot(v, src.u), dv = Dot(v, src.v), dn = Dot(v, src.n);
    return dst.u * du + dst.v * dv - dst.n * dn;
}

} // namespace

void Renderer::BuildPortalScene(const SceneState& mainSc, const Portal& src, const Portal& dst,
                                SceneState& out) const {
    // Recover the main camera basis (up/forward) by stripping the projection
    // from viewProj. LookAtLH stores the camera axes as ROWS of the view matrix
    // (column-major m[col][row], so row0=xaxis, row1=yaxis, row2=zaxis).
    float aspect = (float)g_gpu.sceneWidth / (float)g_gpu.sceneHeight;
    mat4 proj = PerspectiveFovLH(70.0f * (float)M_PI / 180.0f, aspect, 0.1f, 2000.0f);
    mat4 mainView = MatMul(MatInverse(proj), mainSc.viewProj);
    float3 up  = { mainView.m[0][1], mainView.m[1][1], mainView.m[2][1] };   // row 1 = yaxis
    float3 fwd = { mainView.m[0][2], mainView.m[1][2], mainView.m[2][2] };   // row 2 = zaxis

    // Parallax virtual camera: transport the player's eye and orientation
    // through src -> dst so the scene "seen through" the source portal is the
    // genuine view out of the destination portal.
    float3 vEye = PortalTransportPos(src, dst, mainSc.camPos);
    float3 vFwd = Normalize(PortalTransportDir(src, dst, fwd));
    float3 vUp  = Normalize(PortalTransportDir(src, dst, up));

    out = mainSc;                      // inherit sky / fog / sun / light
    out.camPos = vEye;
    // Fog and chunk culling are anchored to the DESTINATION portal, not the
    // virtual eye (which sits `d` behind the exit portal). Otherwise, when the
    // player stands far from the source portal the exit portal's surroundings
    // get pushed past the fog/radius limits and vanish into the fog color.
    out.fogOrigin = dst.center;
    mat4 vView = LookAtLH(vEye, vEye + vFwd, vUp);

    // Portal-aligned off-center frustum. Instead of a fixed 70-degree FOV (which
    // shrinks the far portal's world to a distant speck), shape the frustum so
    // its near rectangle spans the destination portal's elliptical bounding box
    // as seen from the virtual eye. This makes the far side fill the opening at
    // the correct apparent scale, with correct parallax as the player moves.
    float nearPlane = 0.05f;
    float left = FLT_MAX, right = -FLT_MAX, bottom = FLT_MAX, top = -FLT_MAX;
    for (int su = -1; su <= 1; su += 2)
        for (int sv = -1; sv <= 1; sv += 2) {
            float3 corner = dst.center + dst.u * (su * dst.rU) + dst.v * (sv * dst.rV);
            float3 vp = TransformPoint(vView, corner);
            if (vp.z <= 1e-4f) continue;           // corner at/behind the eye: ignore
            float s = nearPlane / vp.z;            // project the corner ray to the near plane
            float sx = vp.x * s, sy = vp.y * s;
            left = std::min(left, sx);  right = std::max(right, sx);
            bottom = std::min(bottom, sy); top = std::max(top, sy);
        }
    // Fallback if no corner projected in front (degenerate view): plain frustum.
    if (left >= right || bottom >= top)
        left = -nearPlane, right = nearPlane, bottom = -nearPlane, top = nearPlane;
    mat4 vProj = PerspectiveOffCenterLH(left, right, bottom, top, nearPlane, 2000.0f);
    out.viewProj = MatMul(vProj, vView);
    out.invViewProj = MatInverse(out.viewProj);

    // Keep-plane: the exit portal (dst) plane in world space. Fragments behind
    // the exit wall (on the -dst.n side) are clipped away.
    //   plane: dot(dst.n, p) + d >= 0  (kept side), where d = -dot(dst.n, dst.center)
    out.clipPlane[0] = 0.0f;
    out.clipPlane[1] = 0.0f;
    out.clipPlane[2] = 0.0f;
    out.clipPlane[3] = 0.0f;
    if (dst.active) {
        float d = -(dst.n.x * dst.center.x + dst.n.y * dst.center.y + dst.n.z * dst.center.z);
        out.clipPlane[0] = dst.n.x;
        out.clipPlane[1] = dst.n.y;
        out.clipPlane[2] = dst.n.z;
        out.clipPlane[3] = d;
    }
}

void Renderer::Render(World& world, const SceneState& sc,
                      int hotbarSlot, const uint8_t* hotbar, int hotbarCount,
                      const HeldItemTransform& held, uint8_t heldBlockId,
                      bool gravityGun, bool portalGun,
                      const GrenadeVisualState* grenadeVis, const PortalSystem* portals) {
    stats = RenderStats{};
    // At 100% render scale the scene target has the same size as the window, so
    // render the main scene straight into the back buffer and skip the fullscreen
    // blit draw call entirely.
    // With MSAA enabled the scene always renders offscreen so it can be resolved
    // into the non-multisampled sceneTarget and then blitted to the back buffer.
    bool native = (g_gpu.sceneWidth == g_gpu.width && g_gpu.sceneHeight == g_gpu.height) && !g_gpu.SceneMsaaEnabled();
    RenderScene(world, sc, portals, native, grenadeVis);
    if (!native) BlitScene();   // offscreen target -> resolve (if MSAA) + blit to back buffer
    DrawHeldItem(sc, held, heldBlockId, gravityGun, portalGun);   // held item / guns -> back buffer
    DrawUI(hotbarSlot, hotbar, hotbarCount);   // HUD -> back buffer (native resolution)
}

void Renderer::RenderScene(World& world, const SceneState& sc, const PortalSystem* portals, bool mainToBackBuffer,
                             const GrenadeVisualState* grenadeVis) {
    // 递归渲染传送门纹理：对于每一扇门，用"穿过它看到另一扇门外"的视差虚拟相机渲染
    // 一份世界画面，写入该门的 ping-pong 纹理缓冲。多层迭代实现门中门。
    bool haveTargets = portals && g_gpu.PortalTargetsEnabled();
    int finalReadBuf = (kPortalDepth - 1) % GpuContext::kPortalBuffers;

    // Per-portal main-camera visibility. Each portal's recursive texture is only
    // sampled by the MAIN scene (the recursive pass samples its OWN previous
    // layer, never the other portal's texture), so portals whose opening is not
    // visible in the main camera can skip their recursive renders entirely. The
    // opening is drawn with a flat tint when no paired portal/render target is
    // available, and skipped completely when outside the main frustum.
    bool portalVisible[PC_Count] = { false, false };
    if (portals) {
        FrustumPlane mainFrustum[6];
        ExtractFrustumPlanes(sc.viewProj, mainFrustum);
        for (int c = 0; c < PC_Count; c++) {
            if (!portals->Active(c)) continue;
            const Portal& P = portals->Get(c);
            float radius = std::max(P.rU, P.rV);
            portalVisible[c] = !FrustumCullsSphere(mainFrustum, P.center, radius);
        }
    }

    if (haveTargets) {
        for (int depth = 0; depth < kPortalDepth; depth++) {
            int writeBuf = depth % GpuContext::kPortalBuffers;
            int readBuf = (depth - 1);          // -1 for depth 0 -> flat fallback tint
            for (int c = 0; c < PC_Count; c++) {
                if (!portals->Active(c) || !portalVisible[c]) continue;
                int dst = (c == PC_Blue) ? PC_Orange : PC_Blue;
                if (!portals->Active(dst)) continue;   // needs a paired portal to look through
                SceneState portalSc;
                BuildPortalScene(sc, portals->Get(c), portals->Get(dst), portalSc);
                // depth 0 renders the flat-tint fallback; deeper layers sample the
                // previous layer's texture (readBuf still indexes the ping-pong
                // buffer of the SAME color, so pass readBuf = depth-1).
                // (For depth 0 readBuf = -1, meaning "flat tint".)
                RenderPortalView(world, portalSc, c, writeBuf, readBuf, portals);
            }
        }
    }

    // ---- 主场景：世界 + 门面（采样最终层纹理）----
    auto* cmd = g_gpu.cmdList.Get();
    UINT w = mainToBackBuffer ? g_gpu.width : g_gpu.sceneWidth;
    UINT h = mainToBackBuffer ? g_gpu.height : g_gpu.sceneHeight;
    bool sceneMsaa = !mainToBackBuffer && g_gpu.SceneMsaaEnabled();

    D3D12_CPU_DESCRIPTOR_HANDLE rtvH, dsvH;
    D3D12_RESOURCE_BARRIER b = {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    if (mainToBackBuffer) {
        int fi = g_gpu.frameIndex;
        b.Transition.pResource = g_gpu.rtv[fi].Get();
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        cmd->ResourceBarrier(1, &b);
        rtvH = g_gpu.rtvHeap->GetCPUDescriptorHandleForHeapStart();
        rtvH.ptr += (SIZE_T)fi * g_gpu.rtvDescSize;
        dsvH = g_gpu.dsvHeap->GetCPUDescriptorHandleForHeapStart();
    } else if (sceneMsaa) {
        b.Transition.pResource = g_gpu.sceneMsaa.Get();
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_RESOLVE_SOURCE;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        cmd->ResourceBarrier(1, &b);
        rtvH = g_gpu.SceneRtvCpu();
        dsvH = g_gpu.SceneDsvCpu();
    } else {
        b.Transition.pResource = g_gpu.sceneTarget.Get();
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        cmd->ResourceBarrier(1, &b);
        rtvH = g_gpu.SceneRtvCpu();
        dsvH = g_gpu.SceneDsvCpu();
    }

    FillFrameConstants(sc, g_gpu.FrameCb());

    cmd->SetGraphicsRootSignature(g_gpu.rootSignature.Get());
    ID3D12DescriptorHeap* heaps[] = { g_gpu.srvHeap.Get() };
    cmd->SetDescriptorHeaps(1, heaps);
    cmd->SetGraphicsRootConstantBufferView(0, g_gpu.FrameCbGpu());
    cmd->SetGraphicsRootDescriptorTable(2, g_gpu.srvHeap->GetGPUDescriptorHandleForHeapStart());

    D3D12_VIEWPORT vp = { 0, 0, (float)w, (float)h, 0.0f, 1.0f };
    D3D12_RECT sr = { 0, 0, (LONG)w, (LONG)h };
    cmd->RSSetViewports(1, &vp);
    cmd->RSSetScissorRects(1, &sr);

    cmd->OMSetRenderTargets(1, &rtvH, FALSE, &dsvH);

    float clear[4] = { sc.fogColor.x, sc.fogColor.y, sc.fogColor.z, 1.0f };
    cmd->ClearRenderTargetView(rtvH, clear, 0, nullptr);
    cmd->ClearDepthStencilView(dsvH, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);

    DrawWorldContents(world, sc, sceneMsaa);

    // 主场景门面：采样对应门的最终层递归纹理（若可用），否则退回纯色。
    if (portals) {
        for (int c = 0; c < PC_Count; c++) {
            if (!portals->Active(c) || !portalVisible[c]) continue;
            int dst = (c == PC_Blue) ? PC_Orange : PC_Blue;
            bool sampleTex = haveTargets && portals->Active(dst);
            DrawPortalOpening(portals->Get(c), c, sampleTex, finalReadBuf, sceneMsaa);
        }
    }

    // Grenade trajectory preview + explosion particles (main scene only; portal
    // views keep rendering just the world).
    if (grenadeVis)
        DrawGrenadeSceneElements(sc, grenadeVis, sceneMsaa);
}

void Renderer::RenderPortalView(World& world, const SceneState& sc, int color,
                                int writeBuf, int sampleSourceBuf, const PortalSystem* portals) {
    auto* cmd = g_gpu.cmdList.Get();
    UINT w = g_gpu.sceneWidth, h = g_gpu.sceneHeight;

    // Portal texture SRV -> RTV (ping-pong: last frame left it as SRV for the
    // previous layer to sample).
    D3D12_RESOURCE_BARRIER b = {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = g_gpu.portalTarget[color][writeBuf].Get();
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    cmd->ResourceBarrier(1, &b);

    FillFrameConstants(sc, g_gpu.PortalCb(color));

    cmd->SetGraphicsRootSignature(g_gpu.rootSignature.Get());
    ID3D12DescriptorHeap* heaps[] = { g_gpu.srvHeap.Get() };
    cmd->SetDescriptorHeaps(1, heaps);
    cmd->SetGraphicsRootConstantBufferView(0, g_gpu.PortalCbGpu(color));
    cmd->SetGraphicsRootDescriptorTable(2, g_gpu.srvHeap->GetGPUDescriptorHandleForHeapStart());
    // t1: this portal's previous-layer texture (for the recursive opening drawn
    // inside). Bound even at depth 0 (unused by the flat-tint pso).
    if (sampleSourceBuf >= 0)
        cmd->SetGraphicsRootDescriptorTable(3, g_gpu.PortalSrvGpu(color, sampleSourceBuf));

    D3D12_VIEWPORT vp = { 0, 0, (float)w, (float)h, 0.0f, 1.0f };
    D3D12_RECT sr = { 0, 0, (LONG)w, (LONG)h };
    cmd->RSSetViewports(1, &vp);
    cmd->RSSetScissorRects(1, &sr);

    D3D12_CPU_DESCRIPTOR_HANDLE rtvH = g_gpu.PortalRtvCpu(color, writeBuf);
    D3D12_CPU_DESCRIPTOR_HANDLE dsvH = g_gpu.PortalDsvCpu(color, writeBuf);
    cmd->OMSetRenderTargets(1, &rtvH, FALSE, &dsvH);

    float clear[4] = { sc.fogColor.x, sc.fogColor.y, sc.fogColor.z, 1.0f };
    cmd->ClearRenderTargetView(rtvH, clear, 0, nullptr);
    cmd->ClearDepthStencilView(dsvH, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);

    DrawWorldContents(world, sc, false);

    // Draw THIS portal's opening inside the view (the paired exit portal was
    // clipped away as the observation window). It samples the previous layer's
    // texture (recursion) or a flat tint at depth 0. Cull it against this
    // portal-view frustum too: if the opening is not visible from the virtual
    // camera, the recursive pass saves one draw call.
    if (portals && portals->Active(color)) {
        FrustumPlane pf[6];
        ExtractFrustumPlanes(sc.viewProj, pf);
        const Portal& P = portals->Get(color);
        float radius = std::max(P.rU, P.rV);
        if (!FrustumCullsSphere(pf, P.center, radius))
            DrawPortalOpening(portals->Get(color), color, sampleSourceBuf >= 0, sampleSourceBuf, false);
    }

    // Portal texture RTV -> SRV for sampling by the next layer / main scene.
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    cmd->ResourceBarrier(1, &b);
}

void Renderer::DrawWorldContents(World& world, const SceneState& sc, bool msaa) {
    auto* cmd = g_gpu.cmdList.Get();

    // Sky.
    cmd->SetPipelineState(msaa ? SelectScenePso(psoSky.Get(), psoSkyMsaa) : psoSky.Get());
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->DrawInstanced(3, 1, 0, 0);
    stats.skyDrawCalls++;
    stats.totalDrawCalls++;

    // World.
    int R = world.renderDistance;
    // Cull chunks around the fog/interest origin (== camera for the main scene,
    // == destination portal for portal views), so the far portal's world is not
    // dropped when the player stands far from the near portal.
    int pcx = (int)floorf(sc.fogOrigin.x / CHUNK_X);
    int pcz = (int)floorf(sc.fogOrigin.z / CHUNK_Z);

    // Frustum cull chunks: a chunk AABB outside the view frustum contributes no
    // draw calls at all, which can nearly halve the per-pass chunk draw count
    // when the camera looks along the horizon, and helps portal views even more
    // (their off-center frusta span only the opening).
    FrustumPlane frustum[6];
    ExtractFrustumPlanes(sc.viewProj, frustum);

    auto drawPass = [&](int pass, ID3D12PipelineState* pso, bool sortFarFirst) {
        cmd->SetPipelineState(pso);
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        std::vector<std::pair<float, ChunkRegion*>> list;
        for (auto& kv : world.regions) {
            ChunkRegion& r = *kv.second;
            if (!r.hasMesh) continue;
            UINT count = (pass == PASS_OPAQUE)
                ? r.indexCount[PASS_OPAQUE] + r.indexCount[PASS_CUTOUT]
                : r.indexCount[pass];
            if (count == 0) continue;
            int minCx = r.gx * world.kChunkGroupSize;
            int maxCx = minCx + world.kChunkGroupSize - 1;
            int minCz = r.gz * world.kChunkGroupSize;
            int maxCz = minCz + world.kChunkGroupSize - 1;
            if (maxCx < pcx - R || minCx > pcx + R || maxCz < pcz - R || minCz > pcz + R) continue;
            float3 mn = { r.minX, r.minY, r.minZ };
            float3 mx = { r.maxX, r.maxY, r.maxZ };
            if (FrustumCullsBox(frustum, mn, mx)) continue;
            // Portal views also keep a world-space clip plane (the exit portal
            // plane). Regions entirely on the clipped side can never produce
            // visible fragments, so skip them here instead of relying on the
            // pixel shader to discard them.
            if (sc.clipPlane[0] != 0.0f || sc.clipPlane[1] != 0.0f || sc.clipPlane[2] != 0.0f) {
                float nx = sc.clipPlane[0], ny = sc.clipPlane[1], nz = sc.clipPlane[2];
                float qx = nx > 0.0f ? mx.x : mn.x;
                float qy = ny > 0.0f ? mx.y : mn.y;
                float qz = nz > 0.0f ? mx.z : mn.z;
                if (nx * qx + ny * qy + nz * qz + sc.clipPlane[3] < 0.0f)
                    continue;
            }
            float dx = (r.minX + r.maxX) * 0.5f - sc.camPos.x;
            float dz = (r.minZ + r.maxZ) * 0.5f - sc.camPos.z;
            list.push_back({ dx * dx + dz * dz, &r });
        }
        if (sortFarFirst) std::sort(list.begin(), list.end(), [](auto& a, auto& b) { return a.first > b.first; });
        for (auto& item : list) {
            ChunkRegion& r = *item.second;
            UINT start = (pass == PASS_OPAQUE) ? r.indexOffset[PASS_OPAQUE] : r.indexOffset[pass];
            UINT count = (pass == PASS_OPAQUE)
                ? r.indexCount[PASS_OPAQUE] + r.indexCount[PASS_CUTOUT]
                : r.indexCount[pass];
            cmd->IASetVertexBuffers(0, 1, &r.mesh.vbv);
            cmd->IASetIndexBuffer(&r.mesh.ibv);
            cmd->DrawIndexedInstanced(count, 1, start, 0, 0);
            stats.worldDrawCalls++;
            stats.totalDrawCalls++;
        }
    };

    // Opaque and cutout geometry share the same blend/depth state and the
    // cutout pixel shader is a superset of the opaque one (it only discards
    // texels with alpha < 0.5; opaque tiles are alpha=1). Their index ranges
    // are contiguous in each chunk mesh, so submit them as ONE draw call.
    drawPass(PASS_OPAQUE, msaa ? SelectScenePso(psoCutout.Get(), psoCutoutMsaa) : psoCutout.Get(), false);
    drawPass(PASS_TRANSLUCENT, msaa ? SelectScenePso(psoTranslucent.Get(), psoTranslucentMsaa) : psoTranslucent.Get(), true);

    // Dynamic (falling) blocks: draw opaque ones first, then translucent ones.
    // Blocks sharing the same block type use the same mesh, so they are batched
    // into one instanced draw call per type/pass (the per-instance body
    // transforms come from vertex buffer slot 1).
    if (world.physics) {
        std::vector<DynamicBlockRender> dyn;
        world.physics->GatherDynamicBlocks(dyn);
        if (!dyn.empty()) {
            int fi = g_gpu.frameIndex;
            cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            D3D12_VERTEX_BUFFER_VIEW instView = {
                dynInstVB[fi]->GetGPUVirtualAddress(),
                dynInstCapacity * sizeof(DrawInstanceData),
                sizeof(DrawInstanceData),
            };

            auto fillInstance = [](DrawInstanceData& o, const DynamicBlockRender& d) {
                o.flags[0] = d.x; o.flags[1] = d.y; o.flags[2] = d.z; o.flags[3] = 0.0f;
                // Quaternion (qx,qy,qz,qw) -> 3x3 rotation columns, matching
                // b3MakeMatrixFromQuat so the mesh tumbles with the body.
                float qx = d.qx, qy = d.qy, qz = d.qz, qw = d.qw;
                float xx = qx * qx, yy = qy * qy, zz = qz * qz;
                float xy = qx * qy, xz = qx * qz, xw = qx * qw;
                float yz = qy * qz, yw = qy * qw, zw = qz * qw;
                o.rotCol0[0] = 1.0f - 2.0f * (yy + zz);
                o.rotCol0[1] = 2.0f * (xy + zw);
                o.rotCol0[2] = 2.0f * (xz - yw);
                o.rotCol0[3] = 0.0f;
                o.rotCol1[0] = 2.0f * (xy - zw);
                o.rotCol1[1] = 1.0f - 2.0f * (xx + zz);
                o.rotCol1[2] = 2.0f * (yz + xw);
                o.rotCol1[3] = 0.0f;
                o.rotCol2[0] = 2.0f * (xz + yw);
                o.rotCol2[1] = 2.0f * (yz - xw);
                o.rotCol2[2] = 1.0f - 2.0f * (xx + yy);
                o.rotCol2[3] = 0.0f;
            };

            for (int pass = 0; pass < 2; pass++) {
                bool wantTranslucent = (pass == 1);
                std::vector<const DynamicBlockRender*> items;
                for (const auto& d : dyn) {
                    if (BlockDefOf(d.blockId).transparent == wantTranslucent)
                        items.push_back(&d);
                }
                if (items.empty()) continue;

                // Sort by block id so equal mesh types are contiguous for one
                // instanced draw call per type.
                std::sort(items.begin(), items.end(), [](const DynamicBlockRender* a, const DynamicBlockRender* b) {
                    return a->blockId < b->blockId;
                });

                UINT count = (UINT)items.size();
                if (count > dynInstCapacity) count = dynInstCapacity; // should never happen
                for (UINT i = 0; i < count; i++)
                    fillInstance(dynInstData[fi][i], *items[i]);

                for (UINT start = 0; start < count; ) {
                    UINT end = start + 1;
                    while (end < count && items[end]->blockId == items[start]->blockId) end++;
                    uint8_t blockId = items[start]->blockId;
                    ID3D12PipelineState* pso = msaa
                        ? (wantTranslucent ? SelectScenePso(psoBlockTranslucentInst.Get(), psoBlockTranslucentInstMsaa)
                                           : SelectScenePso(psoBlockOpaqueInst.Get(), psoBlockOpaqueInstMsaa))
                        : (wantTranslucent ? psoBlockTranslucentInst.Get() : psoBlockOpaqueInst.Get());
                    cmd->SetPipelineState(pso);
                    GpuMesh& m = GetBlockMesh(blockId);
                    D3D12_VERTEX_BUFFER_VIEW vbs[2] = { m.vbv, instView };
                    cmd->IASetVertexBuffers(0, 2, vbs);
                    cmd->IASetIndexBuffer(&m.ibv);
                    cmd->DrawIndexedInstanced((UINT)m.indexCount, end - start, 0, 0, start);
                    stats.worldDrawCalls++;
                    stats.totalDrawCalls++;
                    start = end;
                }
            }
        }
    }
}

void Renderer::DrawPortalOpening(const Portal& P, int color, bool sampleTex, int sampleBuf, bool msaa) {
    auto* cmd = g_gpu.cmdList.Get();
    static const float kPortalTint[PC_Count][4] = {
        { 0.20f, 0.50f, 1.00f, 0.85f },   // blue
        { 1.00f, 0.55f, 0.10f, 0.85f },   // orange
    };

    GpuMesh& qm = GetPortalQuadMesh();
    DrawConstants dc = {};
    dc.tint[0] = kPortalTint[color][0];
    dc.tint[1] = kPortalTint[color][1];
    dc.tint[2] = kPortalTint[color][2];
    dc.tint[3] = kPortalTint[color][3];
    dc.flags[0] = P.center.x;
    dc.flags[1] = P.center.y;
    dc.flags[2] = P.center.z;
    dc.flags[3] = 0.0f;
    // Scale + orient the unit disc to the portal's ellipse. The unit quad's local
    // X axis (its uv.u direction, i.e. the "across the screen" axis) must map to
    // the portal's SHORT in-plane axis `v` (horizontal), and its local Y axis (the
    // uv.v direction, the "up the screen" axis) to the LONG axis `u` (vertical),
    // so the sampled view is upright: texture-u = horizontal, texture-v = vertical.
    dc.rotCol0[0] = P.v.x * P.rV; dc.rotCol0[1] = P.v.y * P.rV; dc.rotCol0[2] = P.v.z * P.rV; dc.rotCol0[3] = 0.0f;
    dc.rotCol1[0] = P.u.x * P.rU; dc.rotCol1[1] = P.u.y * P.rU; dc.rotCol1[2] = P.u.z * P.rU; dc.rotCol1[3] = 0.0f;
    dc.rotCol2[0] = P.n.x; dc.rotCol2[1] = P.n.y; dc.rotCol2[2] = P.n.z; dc.rotCol2[3] = 0.0f;
    cmd->SetGraphicsRoot32BitConstants(1, 20, &dc, 0);

    if (sampleTex) {
        cmd->SetPipelineState(msaa ? SelectScenePso(psoPortalTex.Get(), psoPortalTexMsaa) : psoPortalTex.Get());
        cmd->SetGraphicsRootDescriptorTable(3, g_gpu.PortalSrvGpu(color, sampleBuf));
    } else {
        cmd->SetPipelineState(msaa ? SelectScenePso(psoPortal.Get(), psoPortalMsaa) : psoPortal.Get());
    }

    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->IASetVertexBuffers(0, 1, &qm.vbv);
    cmd->IASetIndexBuffer(&qm.ibv);
    cmd->DrawIndexedInstanced((UINT)qm.indexCount, 1, 0, 0, 0);
    stats.worldDrawCalls++;
    stats.totalDrawCalls++;
}

void Renderer::BlitScene() {
    auto* cmd = g_gpu.cmdList.Get();
    int fi = g_gpu.frameIndex;

    if (g_gpu.SceneMsaaEnabled()) {
        // Resolve the MSAA scene target into the non-MSAA sceneTarget, then
        // sample sceneTarget as usual in the fullscreen blit below.
        {
            D3D12_RESOURCE_BARRIER b = {};
            b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            b.Transition.pResource = g_gpu.sceneMsaa.Get();
            b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
            b.Transition.StateAfter = D3D12_RESOURCE_STATE_RESOLVE_SOURCE;
            cmd->ResourceBarrier(1, &b);
        }
        {
            D3D12_RESOURCE_BARRIER b = {};
            b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            b.Transition.pResource = g_gpu.sceneTarget.Get();
            b.Transition.StateBefore = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            b.Transition.StateAfter = D3D12_RESOURCE_STATE_RESOLVE_DEST;
            cmd->ResourceBarrier(1, &b);
        }

        cmd->ResolveSubresource(g_gpu.sceneTarget.Get(), 0, g_gpu.sceneMsaa.Get(), 0,
                                DXGI_FORMAT_R8G8B8A8_UNORM);

        {
            D3D12_RESOURCE_BARRIER b = {};
            b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            b.Transition.pResource = g_gpu.sceneTarget.Get();
            b.Transition.StateBefore = D3D12_RESOURCE_STATE_RESOLVE_DEST;
            b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            cmd->ResourceBarrier(1, &b);
        }
    } else {
        // Scene target: RTV -> SRV (blit source).
        D3D12_RESOURCE_BARRIER b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = g_gpu.sceneTarget.Get();
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        cmd->ResourceBarrier(1, &b);
    }

    // Back buffer: PRESENT -> RTV (blit destination; also used by HUD + ImGui).
    {
        D3D12_RESOURCE_BARRIER b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = g_gpu.rtv[fi].Get();
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        cmd->ResourceBarrier(1, &b);
    }

    D3D12_CPU_DESCRIPTOR_HANDLE rtvH = g_gpu.rtvHeap->GetCPUDescriptorHandleForHeapStart();
    rtvH.ptr += (SIZE_T)fi * g_gpu.rtvDescSize;
    D3D12_CPU_DESCRIPTOR_HANDLE dsvH = g_gpu.dsvHeap->GetCPUDescriptorHandleForHeapStart();
    cmd->OMSetRenderTargets(1, &rtvH, FALSE, &dsvH);

    UINT W = g_gpu.width, H = g_gpu.height;
    D3D12_VIEWPORT vp = { 0, 0, (float)W, (float)H, 0.0f, 1.0f };
    D3D12_RECT sr = { 0, 0, (LONG)W, (LONG)H };
    cmd->RSSetViewports(1, &vp);
    cmd->RSSetScissorRects(1, &sr);

    cmd->SetPipelineState(psoBlit.Get());
    cmd->SetGraphicsRootSignature(blitRootSignature.Get());
    ID3D12DescriptorHeap* heaps[] = { g_gpu.sceneSrvHeap.Get() };
    cmd->SetDescriptorHeaps(1, heaps);
    cmd->SetGraphicsRootDescriptorTable(0, g_gpu.SceneSrvGpu());
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    cmd->DrawInstanced(3, 1, 0, 0);
    stats.totalDrawCalls++;
}

void Renderer::DrawHeldItem(const SceneState& sc, const HeldItemTransform& held, uint8_t blockId, bool gravityGun, bool portalGun) {
    // In gun modes the held preview is the active gun; otherwise it is the
    // selected hotbar block (air shows nothing).
    if (!gravityGun && !portalGun && blockId == B_Air) return;
    const BlockDef& def = BlockDefOf(blockId);

    auto* cmd = g_gpu.cmdList.Get();
    float W = (float)g_gpu.width, H = (float)g_gpu.height;

    // The gravity gun normally uses the glTF model and its own PSO (base color
    // through t0, emissive through t1, both sampled with the linear clamp
    // sampler). If the GLB failed to load, fall back to a placeholder cube drawn
    // through the standard held-block path (atlas t0 / nearest sampler).
    bool gltfGun = gravityGun && !gravityGunCpuVerts.empty();
    bool gltfPortalGun = portalGun && portalGunGltfValid && !portalGunCpuVerts.empty();
    bool native = (g_gpu.sceneWidth == g_gpu.width && g_gpu.sceneHeight == g_gpu.height) && !g_gpu.SceneMsaaEnabled();

    // All held items (blocks, plants, guns) are first-person viewmodels now:
    // full-screen viewport, no scissor box, no bottom-right HUD square.
    D3D12_VIEWPORT vp = { 0.0f, 0.0f, (float)g_gpu.width, (float)g_gpu.height, 0.0f, 1.0f };
    D3D12_RECT sr = { 0, 0, (LONG)g_gpu.width, (LONG)g_gpu.height };
    cmd->RSSetViewports(1, &vp);
    cmd->RSSetScissorRects(1, &sr);

    // Keep the native scene depth when rendering directly to the back buffer so
    // the world naturally occludes the viewmodel. If the scene was rendered
    // offscreen and blitted, clear the back-buffer depth so the viewmodel only
    // depth-tests against itself.
    if (!native) {
        cmd->ClearDepthStencilView(g_gpu.dsvHeap->GetCPUDescriptorHandleForHeapStart(),
                                   D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
    }

    // First-person viewmodel projection matches the main camera.
    mat4 proj = PerspectiveFovLH(70.0f * (float)M_PI / 180.0f,
                                 (float)g_gpu.width / (float)g_gpu.height, 0.1f, 2000.0f);
    mat4 model = held.model;
    if (gltfGun) {
        const float deg = (float)M_PI / 180.0f;
        mat4 userRot = MatMul(RotateXMat(g_gravityGunPitch * deg),
                              MatMul(RotateYMat(g_gravityGunYaw * deg),
                                     RotateZMat(g_gravityGunRoll * deg)));
        model = MatMul(held.model, MatMul(ScaleMat(g_gravityGunScale), userRot));
        model = MatMul(TranslateMat({ g_gravityGunOffsetX, g_gravityGunOffsetY, 0.0f }), model);
    } else if (gltfPortalGun) {
        const float deg = (float)M_PI / 180.0f;
        mat4 userRot = MatMul(RotateXMat(g_portalGunPitch * deg),
                              MatMul(RotateYMat(g_portalGunYaw * deg),
                                     RotateZMat(g_portalGunRoll * deg)));
        model = MatMul(held.model, MatMul(ScaleMat(g_portalGunScale), userRot));
        model = MatMul(TranslateMat({ g_portalGunOffsetX, g_portalGunOffsetY, 0.0f }), model);
    } else if (!gravityGun && !portalGun) {
        const float deg = (float)M_PI / 180.0f;
        mat4 userRot = MatMul(RotateXMat(g_heldBlockPitch * deg),
                              MatMul(RotateYMat(g_heldBlockYaw * deg),
                                     RotateZMat(g_heldBlockRoll * deg)));
        model = MatMul(held.model, MatMul(ScaleMat(g_heldBlockScale), userRot));
        model = MatMul(TranslateMat({ g_heldBlockOffsetX, g_heldBlockOffsetY, 0.0f }), model);
    }
    mat4 viewProj = MatMul(proj, model);

    FrameConstants* bcb = g_gpu.BlockProjCb();
    memset(bcb, 0, sizeof(FrameConstants));
    SetMatColMajor(bcb->viewProj, viewProj);
    bcb->cameraPos[0] = 0.0f; bcb->cameraPos[1] = 0.0f; bcb->cameraPos[2] = 0.0f; bcb->cameraPos[3] = 1.0f;
    bcb->sunColor[0] = sc.sunColor.x; bcb->sunColor[1] = sc.sunColor.y; bcb->sunColor[2] = sc.sunColor.z; bcb->sunColor[3] = 1.0f;
    bcb->ambient[0] = sc.ambient.x; bcb->ambient[1] = sc.ambient.y; bcb->ambient[2] = sc.ambient.z; bcb->ambient[3] = 1.0f;
    bcb->misc[2] = sc.time; bcb->misc[3] = sc.sunIntensity;
    bcb->playerLight[0] = sc.playerLightColor.x; bcb->playerLight[1] = sc.playerLightColor.y;
    bcb->playerLight[2] = sc.playerLightColor.z; bcb->playerLight[3] = sc.playerLightRadius;

    // Re-establish the game render state (root signature + atlas), since the
    // blit step switched to its own root signature + descriptor heap.
    cmd->SetGraphicsRootSignature(g_gpu.rootSignature.Get());
    ID3D12DescriptorHeap* heaps[] = { g_gpu.srvHeap.Get() };
    cmd->SetDescriptorHeaps(1, heaps);
    cmd->SetGraphicsRootConstantBufferView(0, g_gpu.BlockProjGpu());
    cmd->SetGraphicsRootDescriptorTable(2, g_gpu.srvHeap->GetGPUDescriptorHandleForHeapStart());
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    if (gltfGun) {
        cmd->SetGraphicsRootDescriptorTable(2, g_gpu.SrvGpu(GpuContext::kModelTextureSrvBase));
        cmd->SetGraphicsRootDescriptorTable(3, g_gpu.SrvGpu(GpuContext::kModelTextureSrvBase + 1));
    }

    if (portalGun) {
        // Portal-gun GLB: opaque materials first, then the alpha-blended glass
        // parts on top. Both use the per-vertex color shader.
        GpuMesh& mo = GetPortalGunMesh();
        if (mo.indexCount != 0) {
            cmd->SetPipelineState(psoHeldColorOpaque.Get());
            cmd->IASetVertexBuffers(0, 1, &mo.vbv);
            cmd->IASetIndexBuffer(&mo.ibv);
            cmd->DrawIndexedInstanced((UINT)mo.indexCount, 1, 0, 0, 0);
            stats.totalDrawCalls++;
        }
        if (!portalGunBlendCpuVerts.empty()) {
            GpuMesh& mb = GetPortalGunBlendMesh();
            if (mb.indexCount != 0) {
                cmd->SetPipelineState(psoHeldColorBlend.Get());
                cmd->IASetVertexBuffers(0, 1, &mb.vbv);
                cmd->IASetIndexBuffer(&mb.ibv);
                cmd->DrawIndexedInstanced((UINT)mb.indexCount, 1, 0, 0, 0);
                stats.totalDrawCalls++;
            }
        }
    } else {
        GpuMesh& m = gravityGun ? GetGravityGunMesh()
                     : def.cross ? GetHeldCrossMesh(blockId)
                     : GetHeldCubeMesh(blockId);
        ID3D12PipelineState* pso = gltfGun ? psoGravityGun.Get()
                                   : gravityGun ? psoHeldOpaque.Get()
                                   : def.cross ? psoHeldCutout.Get()
                                   : def.transparent ? psoHeldTranslucent.Get()
                                   : psoHeldOpaque.Get();
        cmd->SetPipelineState(pso);
        cmd->IASetVertexBuffers(0, 1, &m.vbv);
        cmd->IASetIndexBuffer(&m.ibv);
        cmd->DrawIndexedInstanced((UINT)m.indexCount, 1, 0, 0, 0);
        stats.totalDrawCalls++;
    }
}

void Renderer::DrawGrenadeSceneElements(const SceneState& sc, const GrenadeVisualState* gv, bool msaa) {
    if (!gv) return;

    // Trajectory preview: small translucent white cubes along the predicted
    // flight path.
    for (const float3& p : gv->trajectory)
        DrawParticleCube(p, 0.07f, 1.0f, 1.0f, 1.0f, 0.35f, msaa);

    // Gravity-gun launch lightning: glowing cubes along the jagged bolt path
    // that connects the gun to the launched block for a few frames.
    for (const ParticleRender& pr : gv->lightning)
        DrawParticleCube(pr.pos, pr.size, pr.r, pr.g, pr.b, pr.a, msaa);

    // Explosion-position flashes: a hot core plus an expanding glow, so the
    // blast lights up at the detonation point instead of the whole screen.
    for (const FlashRender& fr : gv->flashes) {
        DrawParticleCube(fr.pos, fr.size, fr.r, fr.g, fr.b, fr.a, msaa);
    }

    // Explosion fire/smoke particles.
    for (const ParticleRender& pr : gv->particles)
        DrawParticleCube(pr.pos, pr.size, pr.r, pr.g, pr.b, pr.a, msaa);
}

void Renderer::DrawParticleCube(const float3& pos, float size, float r, float g, float b, float a, bool msaa) {
    auto* cmd = g_gpu.cmdList.Get();

    DrawConstants dc = {};
    dc.tint[0] = r;
    dc.tint[1] = g;
    dc.tint[2] = b;
    dc.tint[3] = a;
    dc.flags[0] = pos.x;
    dc.flags[1] = pos.y;
    dc.flags[2] = pos.z;
    dc.flags[3] = 1.0f;
    dc.rotCol0[0] = size; dc.rotCol0[1] = 0.0f; dc.rotCol0[2] = 0.0f; dc.rotCol0[3] = 0.0f;
    dc.rotCol1[0] = 0.0f; dc.rotCol1[1] = size; dc.rotCol1[2] = 0.0f; dc.rotCol1[3] = 0.0f;
    dc.rotCol2[0] = 0.0f; dc.rotCol2[1] = 0.0f; dc.rotCol2[2] = size; dc.rotCol2[3] = 0.0f;
    cmd->SetGraphicsRoot32BitConstants(1, 20, &dc, 0);

    cmd->SetPipelineState(msaa ? SelectScenePso(psoParticle.Get(), psoParticleMsaa) : psoParticle.Get());
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    // Any unit cube works: PSMain_Particle ignores the atlas texture.
    GpuMesh& m = GetBlockMesh(B_Stone);
    cmd->IASetVertexBuffers(0, 1, &m.vbv);
    cmd->IASetIndexBuffer(&m.ibv);
    cmd->DrawIndexedInstanced((UINT)m.indexCount, 1, 0, 0, 0);
    stats.worldDrawCalls++;
    stats.totalDrawCalls++;
}

void Renderer::DrawUI(int hotbarSlot, const uint8_t* hotbar, int hotbarCount) {
    auto* cmd = g_gpu.cmdList.Get();
    int fi = g_gpu.frameIndex;
    float W = (float)g_gpu.width, H = (float)g_gpu.height;

    // The held-item pass narrows the viewport/scissor to the corner region;
    // restore the full window here for the HUD.
    D3D12_VIEWPORT vp = { 0, 0, W, H, 0.0f, 1.0f };
    D3D12_RECT sr = { 0, 0, (LONG)W, (LONG)H };
    cmd->RSSetViewports(1, &vp);
    cmd->RSSetScissorRects(1, &sr);

    // UI orthographic projection in its own CB region.
    mat4 ortho = OrthoLH(0.0f, W, H, 0.0f, 0.0f, 1.0f);
    FrameConstants* uicb = g_gpu.UiProjCb();
    memset(uicb, 0, sizeof(FrameConstants));
    SetMatColMajor(uicb->viewProj, ortho);

    // Re-establish the game render state (root signature, atlas heap/table),
    // since the blit step switched to its own root signature + descriptor heap.
    cmd->SetPipelineState(psoUI.Get());
    cmd->SetGraphicsRootSignature(g_gpu.rootSignature.Get());
    ID3D12DescriptorHeap* heaps[] = { g_gpu.srvHeap.Get() };
    cmd->SetDescriptorHeaps(1, heaps);
    cmd->SetGraphicsRootDescriptorTable(2, g_gpu.srvHeap->GetGPUDescriptorHandleForHeapStart());
    cmd->SetGraphicsRootConstantBufferView(0, g_gpu.UiProjGpu());
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    D3D12_VERTEX_BUFFER_VIEW uiVBV = { uiVB[fi]->GetGPUVirtualAddress(), uiCapacity * sizeof(UIVertex), sizeof(UIVertex) };
    cmd->IASetVertexBuffers(0, 1, &uiVBV);

    UIVertex* v = uiData[fi];
    UINT used = 0;
    auto pushQuad = [&](float x, float y, float w, float h, float u0, float v0, float u1, float v1,
                        float r, float g, float b, float a) {
        if (used + 6 > uiCapacity) return;
        UIVertex q[6] = {
            { x, y, u0, v0, r, g, b, a }, { x + w, y, u1, v0, r, g, b, a }, { x + w, y + h, u1, v1, r, g, b, a },
            { x, y, u0, v0, r, g, b, a }, { x + w, y + h, u1, v1, r, g, b, a }, { x, y + h, u0, v1, r, g, b, a },
        };
        memcpy(v + used, q, sizeof(q));
        used += 6;
    };

    // All UI quads are textured (solid-color quads sample the white atlas tile),
    // so the whole HUD is submitted as a single draw call.
    float wu0, wv0, wu1, wv1;
    g_atlas.TileUV(T_White, wu0, wv0, wu1, wv1);

    // Scale the UI relative to a 1080p reference so the crosshair and hotbar
    // stay a comfortable size at higher resolutions instead of shrinking to a
    // fixed pixel size.
    float uiScale = Clamp(H / 1080.0f, 0.6f, 2.5f);

    // Crosshair.
    {
        float cw = 18.0f * uiScale;   // arm length
        float ct = 2.0f * uiScale;    // arm thickness
        pushQuad(W * 0.5f - cw * 0.5f, H * 0.5f - ct * 0.5f, cw, ct, wu0, wv0, wu1, wv1,
                 1.0f, 1.0f, 1.0f, 0.9f);
        pushQuad(W * 0.5f - ct * 0.5f, H * 0.5f - cw * 0.5f, ct, cw, wu0, wv0, wu1, wv1,
                 1.0f, 1.0f, 1.0f, 0.9f);
    }

    // Hotbar.
    if (hotbarCount > 0) {
        const float S = 68.0f * uiScale, G = 3.0f * uiScale, P = 3.0f * uiScale;
        const float inset = 2.0f * uiScale;
        float totalW = hotbarCount * S + (hotbarCount - 1) * G + 2.0f * P;
        float x0 = (W - totalW) * 0.5f;
        float y0 = H - S - 2.0f * P - 4.0f * uiScale;

        for (int i = 0; i < hotbarCount; i++) {
            float sx = x0 + P + i * (S + G);
            float sy = y0 + P;

            // Border (selected = white, else gray).
            float br = i == hotbarSlot ? 1.0f : 0.45f;
            float ba = i == hotbarSlot ? 1.0f : 0.7f;
            pushQuad(sx - uiScale, sy - uiScale, S + 2.0f * uiScale, S + 2.0f * uiScale,
                     wu0, wv0, wu1, wv1, br, br, br, ba);

            // Slot background (translucent dark).
            pushQuad(sx, sy, S, S, wu0, wv0, wu1, wv1, 0.05f, 0.05f, 0.05f, 0.55f);

            // Item icon.
            uint8_t blk = hotbar[i];
            const BlockDef& def = BlockDefOf(blk);
            int tile = def.texTop;
            if (blk == B_Grass) tile = T_GrassSide;
            if (blk == B_LogOak) tile = T_LogSide;
            float u0, v0, u1, v1;
            g_atlas.TileUV(tile, u0, v0, u1, v1);
            pushQuad(sx + inset, sy + inset, S - 2.0f * inset, S - 2.0f * inset,
                     u0, v0, u1, v1, 1.0f, 1.0f, 1.0f, 1.0f);
        }
    }

    // One draw call for the entire HUD.
    DrawConstants dc = {};
    dc.tint[0] = 1.0f; dc.tint[1] = 1.0f; dc.tint[2] = 1.0f; dc.tint[3] = 1.0f;
    dc.flags[0] = 1.0f;
    cmd->SetGraphicsRoot32BitConstants(1, 20, &dc, 0);
    cmd->DrawInstanced(used, 1, 0, 0);
    stats.uiDrawCalls++;
    stats.totalDrawCalls++;
}
