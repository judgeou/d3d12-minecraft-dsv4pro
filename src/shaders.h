#pragma once

// Embedded HLSL source (compiled at runtime with D3DCompile to DXBC/SM5.0).
static const char* kShaderSource = R"(
cbuffer Frame : register(b0) {
    float4x4 viewProj;
    float4x4 invViewProj;
    float4 cameraPos;   // xyz
    float4 sunDir;      // xyz direction to sun
    float4 sunColor;    // rgb daylight tint
    float4 skyZenith;   // rgb
    float4 skyHorizon;  // rgb
    float4 fogColor;    // rgb
    float4 misc;        // x=fogStart, y=fogEnd, z=time, w=sunIntensity
    float4 ambient;     // rgb ambient floor
    float4 playerLight; // xyz = player light color, w = radius
    float4 clipPlane;   // xyz = world-space plane normal (kept half-space), w = -dot(n, point)
    float4 fogOrigin;   // xyz = reference point for distance fog (exit portal center in portal views)
};

cbuffer Draw : register(b1) {
    float4 tint;   // rgb color, a = alpha (for solid-color draws)
    float4 flags;  // x = useTexture
    float4 rotCol0; // 3x3 rotation matrix columns (4th component unused)
    float4 rotCol1;
    float4 rotCol2;
};

Texture2D tex : register(t0);
SamplerState samp : register(s0);
Texture2D portalTex : register(t1);
SamplerState portalSamp : register(s1);

// Clip a world-space point against the optional portal plane. Returns true if
// the point is kept. Disabled when clipPlane.xyz is (near) zero.
bool ClipWorldPosition(float3 worldPos) {
    if (dot(clipPlane.xyz, clipPlane.xyz) < 1e-6)
        return true;
    float d = dot(clipPlane.xyz, worldPos) + clipPlane.w;
    return d >= 0.0;
}

// The player becomes a point light at night: a warm glow that fades in as the
// sun sets and falls off smoothly out to playerLight.w (radius in blocks).
float3 PlayerLight(float3 worldPos) {
    float night = saturate(1.0 - misc.w);          // 0 in full day, 1 at night
    float3 delta = worldPos - cameraPos.xyz;
    float d = length(delta);
    float atten = saturate(1.0 - d / max(1e-4, playerLight.w));
    atten *= atten;                                 // smooth quadratic falloff
    return playerLight.rgb * (atten * night);
}

// Tree blocks are their own light sources at night. The emissive value is
// baked into the vertex: 1.0 on log/leaves surfaces and a distance falloff
// on nearby blocks, so every tree glows and lights the ground around it.
float TreeLight(float emissive) {
    float night = saturate(1.0 - misc.w);          // 0 in full day, 1 at night
    return emissive * night;
}

// ---------------- World (opaque / cutout) ----------------
struct VSIn {
    float3 pos : POSITION;
    float2 uv  : TEXCOORD;
    float  bright : COLOR;
    float  emissive : COLOR1;
};
struct PSIn {
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD;
    float  bright : COLOR;
    float  emissive : COLOR1;
    float3 worldPos : TEXCOORD1;
};

PSIn VSMain_World(VSIn i) {
    PSIn o;
    o.pos = mul(viewProj, float4(i.pos, 1.0));
    o.uv = i.uv;
    o.bright = i.bright;
    o.emissive = i.emissive;
    o.worldPos = i.pos;
    return o;
}

// World vertex shader for dynamic (falling) blocks: the cube mesh is centered
// on its body origin, and flags.xyz is the body's world position. The body's
// orientation (a 3x3 rotation matrix built from rotCol0/1/2) rotates the mesh
// so launched blocks visibly tumble.
PSIn VSMain_Block(VSIn i) {
    PSIn o;
    float3 worldPos = flags.xyz
        + rotCol0.xyz * i.pos.x
        + rotCol1.xyz * i.pos.y
        + rotCol2.xyz * i.pos.z;
    o.pos = mul(viewProj, float4(worldPos, 1.0));
    o.uv = i.uv;
    o.bright = i.bright;
    o.emissive = i.emissive;
    o.worldPos = worldPos;
    return o;
}

// Instanced variant for dynamic (falling) blocks. Each instance's body
// transform arrives from a per-instance vertex buffer (slot 1), so blocks that
// share a mesh (same block type) are submitted as ONE DrawIndexedInstanced.
struct VSInBlockInst {
    float3 pos : POSITION;
    float2 uv  : TEXCOORD0;
    float  bright : COLOR0;
    float  emissive : COLOR1;
    float4 instFlags : TEXCOORD1;
    float4 instRot0  : TEXCOORD2;
    float4 instRot1  : TEXCOORD3;
    float4 instRot2  : TEXCOORD4;
};

PSIn VSMain_BlockInst(VSInBlockInst i) {
    PSIn o;
    float3 worldPos = i.instFlags.xyz
        + i.instRot0.xyz * i.pos.x
        + i.instRot1.xyz * i.pos.y
        + i.instRot2.xyz * i.pos.z;
    o.pos = mul(viewProj, float4(worldPos, 1.0));
    o.uv = i.uv;
    o.bright = i.bright;
    o.emissive = i.emissive;
    o.worldPos = worldPos;
    return o;
}

float4 PSMain_World(PSIn i) : SV_TARGET {
    if (!ClipWorldPosition(i.worldPos)) discard;
    float4 c = tex.Sample(samp, i.uv);
    float dist = distance(i.worldPos, fogOrigin.xyz);
    float fog = saturate((dist - misc.x) / max(1e-4, (misc.y - misc.x)));
    float3 light = ambient.rgb + sunColor.rgb * misc.w + PlayerLight(i.worldPos);
    float3 treeGlow = float3(0.60f, 1.0f, 0.38f) * TreeLight(i.emissive);
    float3 lit = c.rgb * i.bright * light + c.rgb * treeGlow;
    float3 col = lerp(lit, fogColor.rgb, fog);
    return float4(col, 1.0);
}

// Cutout version: discards fully transparent pixels (plants).
float4 PSMain_Cutout(PSIn i) : SV_TARGET {
    if (!ClipWorldPosition(i.worldPos)) discard;
    float4 c = tex.Sample(samp, i.uv);
    if (c.a < 0.5) discard;
    float dist = distance(i.worldPos, fogOrigin.xyz);
    float fog = saturate((dist - misc.x) / max(1e-4, (misc.y - misc.x)));
    float3 light = ambient.rgb + sunColor.rgb * misc.w + PlayerLight(i.worldPos);
    float3 treeGlow = float3(0.60f, 1.0f, 0.38f) * TreeLight(i.emissive);
    float3 lit = c.rgb * i.bright * light + c.rgb * treeGlow;
    float3 col = lerp(lit, fogColor.rgb, fog);
    return float4(col, 1.0);
}

// ---------------- Water (translucent) ----------------
float4 PSMain_Water(PSIn i) : SV_TARGET {
    if (!ClipWorldPosition(i.worldPos)) discard;
    float4 c = tex.Sample(samp, i.uv);
    float dist = distance(i.worldPos, fogOrigin.xyz);
    float fog = saturate((dist - misc.x) / max(1e-4, (misc.y - misc.x)));
    float3 light = ambient.rgb + sunColor.rgb * misc.w + PlayerLight(i.worldPos);
    float3 treeGlow = float3(0.60f, 1.0f, 0.38f) * TreeLight(i.emissive);
    float3 lit = c.rgb * i.bright * light + c.rgb * treeGlow;
    float3 col = lerp(lit, fogColor.rgb, fog);
    return float4(col, c.a / 255.0);
}

// ---------------- Portal opening ----------------
// Uses the world (block) vertex shader path (flags.xyz = portal center,
// rotCol0/1/2 = orientation); outputs a flat tinted translucent color so the
// portal opening reads as a clearly visible blue/orange surface.
float4 PSMain_Portal(PSIn i) : SV_TARGET {
    if (!ClipWorldPosition(i.worldPos)) discard;
    return float4(tint.rgb, tint.a);
}

// Portal opening that samples a recursive render target (portalTex, t1) using
// a linear clamped sampler (s1). The sampled view is shown UNMODIFIED (no tint
// multiply — that would wash the whole scene in the portal's color like a
// tinted mirror); only alpha is modulated.
float4 PSMain_PortalTex(PSIn i) : SV_TARGET {
    if (!ClipWorldPosition(i.worldPos)) discard;
    float4 c = portalTex.Sample(portalSamp, i.uv);
    return float4(c.rgb, tint.a);
}

// ---------------- Solid-color particle / trajectory cubes ----------------
// Uses VSMain_Block (flags.xyz = center, rotCol0/1/2 = scale/orientation) to
// draw small colored cubes for the grenade trajectory and explosion effects.
float4 PSMain_Particle(PSIn i) : SV_TARGET {
    if (!ClipWorldPosition(i.worldPos)) discard;
    return float4(tint.rgb, tint.a);
}

// ---------------- Held item (first-person viewmodel) ----------------
// The main-camera projection and the item's camera-space model matrix are
// combined into `viewProj` on the CPU (view = identity). i.worldPos is the
// item-local position; the item sits close to the (camera) origin, so
// PlayerLight() and distance-based effects still behave sensibly.
PSIn VSMain_Held(VSIn i) {
    PSIn o;
    o.pos = mul(viewProj, float4(i.pos, 1.0));
    o.uv = i.uv;
    o.bright = i.bright;
    o.emissive = i.emissive;
    o.worldPos = i.pos;
    return o;
}

float4 PSMain_Held(PSIn i) : SV_TARGET {
    float4 c = tex.Sample(samp, i.uv);
    float3 light = ambient.rgb + sunColor.rgb * misc.w + PlayerLight(i.worldPos);
    float3 lit = c.rgb * i.bright * light;
    return float4(lit, 1.0);
}

float4 PSMain_HeldCutout(PSIn i) : SV_TARGET {
    float4 c = tex.Sample(samp, i.uv);
    if (c.a < 0.5) discard;
    float3 light = ambient.rgb + sunColor.rgb * misc.w + PlayerLight(i.worldPos);
    float3 lit = c.rgb * i.bright * light;
    return float4(lit, 1.0);
}

float4 PSMain_HeldTranslucent(PSIn i) : SV_TARGET {
    float4 c = tex.Sample(samp, i.uv);
    float3 light = ambient.rgb + sunColor.rgb * misc.w + PlayerLight(i.worldPos);
    float3 lit = c.rgb * i.bright * light;
    return float4(lit, c.a / 255.0);
}

// ---------------- Held gravity gun (glTF model) ----------------
// Samples the model's base-color texture (t0) and emissive texture (t1) with
// the linear clamped sampler (s1). `i.bright` carries the per-vertex normal
// shading baked on the CPU, and the frame constants add the time-of-day light.
float4 PSMain_GravityGun(PSIn i) : SV_TARGET {
    float4 base = tex.Sample(portalSamp, i.uv);
    float4 emissive = portalTex.Sample(portalSamp, i.uv);
    float3 light = ambient.rgb + sunColor.rgb * misc.w + PlayerLight(i.worldPos);
    float3 lit = base.rgb * i.bright * light + emissive.rgb * 2.5;
    return float4(lit, 1.0);
}

// ---------------- Held colored model (portal gun GLB) ----------------
struct VSInHeldColor {
    float3 pos : POSITION;
    float2 uv  : TEXCOORD;
    float4 color : COLOR;
};
struct PSInHeldColor {
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD;
    float4 color : COLOR;
    float3 worldPos : TEXCOORD1;
};

PSInHeldColor VSMain_HeldColor(VSInHeldColor i) {
    PSInHeldColor o;
    o.pos = mul(viewProj, float4(i.pos, 1.0));
    o.uv = i.uv;
    o.color = i.color;
    o.worldPos = i.pos;
    return o;
}

float4 PSMain_HeldColor(PSInHeldColor i) : SV_TARGET {
    float3 light = ambient.rgb + sunColor.rgb * misc.w + PlayerLight(i.worldPos);
    float3 lit = i.color.rgb * light;
    return float4(lit, i.color.a);
}

// ---------------- Sky ----------------
struct SkyOut {
    float4 pos : SV_POSITION;
    float3 dir : TEXCOORD0;
};

SkyOut VSMain_Sky(uint vid : SV_VERTEXID) {
    float2 uv = float2((vid << 1) & 2, vid & 2);
    SkyOut o;
    o.pos = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 1.0, 1.0);
    float4 world = mul(invViewProj, o.pos);
    o.dir = world.xyz / max(1e-4, world.w) - cameraPos.xyz;
    return o;
}

float4 PSMain_Sky(SkyOut i) : SV_TARGET {
    float3 d = normalize(i.dir);
    float t = saturate(d.y);
    float3 sky = lerp(skyHorizon.rgb, skyZenith.rgb, pow(t, 0.55));
    // Sun disc.
    float s = dot(d, normalize(sunDir.xyz));
    sky += sunColor.rgb * smoothstep(0.9995, 0.9998, s) * 2.5 * (0.2 + misc.w);
    // Simple moon at night (opposite the sun).
    float m = dot(d, normalize(-sunDir.xyz));
    float moon = smoothstep(0.9992, 0.9997, m);
    sky += float3(0.8, 0.8, 0.9) * moon * (1.0 - misc.w) * 0.7;
    return float4(sky, 1.0);
}

// ---------------- UI ----------------
struct UIIn {
    float2 pos : POSITION;
    float2 uv  : TEXCOORD;
    float4 color : COLOR;
};
struct UIOut {
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD;
    float4 color : COLOR;
};

UIOut VSMain_UI(UIIn i) {
    UIOut o;
    o.pos = mul(viewProj, float4(i.pos, 0.0, 1.0));
    o.uv = i.uv;
    o.color = i.color;
    return o;
}

float4 PSMain_UI(UIOut i) : SV_TARGET {
    float4 c = tex.Sample(samp, i.uv);
    return float4(c.rgb * i.color.rgb * tint.rgb, c.a * i.color.a * tint.a);
}

// ---------------- Fullscreen blit (render resolution -> window) ----------------
// Reuses the t0 texture + s0 sampler globals; bound with a dedicated root
// signature whose s0 is a linear clamp sampler (smooth up/down scaling).
struct BlitOut {
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD0;
};

BlitOut VSMain_Blit(uint vid : SV_VERTEXID) {
    BlitOut o;
    float2 q = float2((vid << 1) & 2, vid & 2);   // (0,0),(2,0),(0,2)
    o.pos = float4(q.x * 2.0 - 1.0, 1.0 - q.y * 2.0, 0.0, 1.0);
    // The oversized triangle spans NDC x in [-1,3] and y in [1,-3], so a UV in
    // [0,2] makes the visible screen (NDC [-1,1]) sample exactly [0,1].
    o.uv = q;                                     // (0,0),(2,0),(0,2) -> visible 0..1
    return o;
}

float4 PSMain_Blit(BlitOut i) : SV_TARGET {
    return tex.Sample(samp, i.uv);
}
)";
