#include "world.h"
#include "noise.h"
#include "texture_atlas.h"
#include "physics.h"
#include <unordered_set>

// ---------------------------------------------------------------------------
// Terrain height and biome helpers
// ---------------------------------------------------------------------------

static float MountainMask(float x, float z) {
    float m = noise::Fbm2(x * 0.0028f + 100.0f, z * 0.0028f + 100.0f, 3);
    return Clamp((m - 0.52f) / 0.48f, 0.0f, 1.0f);
}

int World::HeightAt(int x, int z) {
    float continental = noise::Fbm2(x * 0.0035f, z * 0.0035f, 4);
    float detail = noise::Fbm2(x * 0.02f, z * 0.02f, 3);
    float mm = MountainMask(x, z);
    float mountainHeight = mm * mm * mm * 80.0f;
    float base = (continental - 0.40f) * 52.0f;
    float h = (float)SEA_LEVEL + base + mountainHeight + (detail - 0.5f) * 6.0f;
    return (int)floorf(h);
}

static float TemperatureAt(int x, int z) {
    return noise::Fbm2(x * 0.0022f + 500.0f, z * 0.0022f + 500.0f, 2);
}
static float HumidityAt(int x, int z) {
    return noise::Fbm2(x * 0.0022f + 800.0f, z * 0.0022f + 800.0f, 2);
}

static bool IsDesertAt(int x, int z, int h) {
    return h >= SEA_LEVEL && TemperatureAt(x, z) > 0.60f && HumidityAt(x, z) < 0.45f;
}
static bool IsSnowyAt(int x, int z, int h) {
    return h > 96;
}

// ---------------------------------------------------------------------------
// Chunk storage
// ---------------------------------------------------------------------------

Chunk* World::GetChunk(int cx, int cz) {
    auto it = chunks.find(Key(cx, cz));
    return it == chunks.end() ? nullptr : it->second.get();
}

Chunk* World::GetOrCreateChunk(int cx, int cz) {
    uint64_t k = Key(cx, cz);
    auto it = chunks.find(k);
    if (it != chunks.end()) return it->second.get();
    auto c = std::make_unique<Chunk>(cx, cz);
    Chunk* p = c.get();
    chunks[k] = std::move(c);
    return p;
}

uint8_t World::GetBlock(int x, int y, int z) {
    if (y < 0 || y >= CHUNK_H) return B_Air;
    int cx = (int)floorf((float)x / CHUNK_X);
    int cz = (int)floorf((float)z / CHUNK_Z);
    Chunk* c = GetChunk(cx, cz);
    if (!c || !c->generated) return B_Air;
    int lx = x - cx * CHUNK_X;
    int lz = z - cz * CHUNK_Z;
    return c->GetBlock(lx, y, lz);
}

Chunk* World::SetBlockInternal(int x, int y, int z, uint8_t b) {
    if (y < 0 || y >= CHUNK_H) return nullptr;
    int cx = (int)floorf((float)x / CHUNK_X);
    int cz = (int)floorf((float)z / CHUNK_Z);
    Chunk* c = GetOrCreateChunk(cx, cz);
    if (!c->generated) { GenerateChunk(cx, cz); c->dirty = true; }
    int lx = x - cx * CHUNK_X;
    int lz = z - cz * CHUNK_Z;
    c->SetBlock(lx, y, lz, b);
    c->dirty = true;
    // Mark border neighbors dirty as well.
    if (lx == 0) { Chunk* n = GetChunk(cx - 1, cz); if (n) n->dirty = true; }
    if (lx == CHUNK_X - 1) { Chunk* n = GetChunk(cx + 1, cz); if (n) n->dirty = true; }
    if (lz == 0) { Chunk* n = GetChunk(cx, cz - 1); if (n) n->dirty = true; }
    if (lz == CHUNK_Z - 1) { Chunk* n = GetChunk(cx, cz + 1); if (n) n->dirty = true; }
    return c;
}

void World::SetBlock(int x, int y, int z, uint8_t b) {
    Chunk* c = SetBlockInternal(x, y, z, b);
    if (!c) return;
    // Keep the physics collider in sync immediately (not waiting for a mesh
    // rebuild) so the edited voxel is collision-correct this frame.
    if (physics) physics->SyncChunk(*c);
}

void World::SetBlockNoSync(int x, int y, int z, uint8_t b) {
    SetBlockInternal(x, y, z, b);
}

// ---------------------------------------------------------------------------
// Terrain generation
// ---------------------------------------------------------------------------

void World::GenerateColumn(int x, int z, Chunk& c) {
    int lx = x - c.cx * CHUNK_X;
    int lz = z - c.cz * CHUNK_Z;
    int h = HeightAt(x, z);
    bool desert = IsDesertAt(x, z, h);
    bool snowy = IsSnowyAt(x, z, h);
    bool beach = (h >= SEA_LEVEL - 1 && h <= SEA_LEVEL + 1);
    bool oceanFloor = h < SEA_LEVEL;

    for (int y = 0; y < CHUNK_H; y++) {
        uint8_t b = B_Air;
        if (y == 0) {
            b = B_Bedrock;
        } else if (y <= h) {
            if (y == h) {
                // Surface block.
                if (snowy) b = B_Snow;
                else if (desert || beach || oceanFloor) b = B_Sand;
                else b = B_Grass;
            } else if (y >= h - 3) {
                // Subsurface layer.
                if (snowy) b = B_Stone;
                else if (desert || beach || oceanFloor) b = B_Sand;
                else b = B_Dirt;
            } else {
                // Deep rock with caves and ores.
                b = B_Stone;
                // Caves.
                if (y > 2 && y < h - 2) {
                    float cave1 = noise::Fbm3(x * 0.045f, y * 0.06f, z * 0.045f, 3);
                    float cave2 = noise::Fbm3(x * 0.02f + 50.0f, y * 0.03f + 50.0f, z * 0.02f + 50.0f, 2);
                    if (cave1 > 0.62f && cave2 > 0.42f) {
                        b = B_Air;
                    }
                }
                // Ores (only where still stone).
                if (b == B_Stone) {
                    float coalN = noise::Fbm3(x * 0.15f + 10.0f, y * 0.15f + 10.0f, z * 0.15f + 10.0f, 2);
                    float ironN = noise::Fbm3(x * 0.12f + 40.0f, y * 0.12f + 40.0f, z * 0.12f + 40.0f, 2);
                    float goldN = noise::Fbm3(x * 0.10f + 70.0f, y * 0.10f + 70.0f, z * 0.10f + 70.0f, 2);
                    float diaN  = noise::Fbm3(x * 0.09f + 100.0f, y * 0.09f + 100.0f, z * 0.09f + 100.0f, 2);
                    if (coalN > 0.80f) b = B_CoalOre;
                    else if (y < 90 && ironN > 0.84f) b = B_IronOre;
                    else if (y < 48 && goldN > 0.86f) b = B_GoldOre;
                    else if (y < 24 && diaN > 0.88f) b = B_DiamondOre;
                }
            }
        } else if (y <= SEA_LEVEL) {
            b = B_Water;
        }
        c.SetBlock(lx, y, lz, b);
    }

    // Grass tufts and flowers on grass surfaces.
    if (h > SEA_LEVEL && h < CHUNK_H - 1 && !desert && !snowy) {
        uint8_t surf = c.GetBlock(lx, h, lz);
        if (surf == B_Grass) {
            float r = HashF(Hash32_2((uint32_t)x, (uint32_t)z));
            if (r > 0.94f) {
                c.SetBlock(lx, h + 1, lz, (r > 0.985f) ? B_FlowerRed :
                    (r > 0.97f) ? B_FlowerYellow : B_TallGrass);
            }
        }
    }
}

void World::BuildTree(Chunk& c, int lx, int trunkBaseY, int lz) {
    int trunkH = 4 + (int)(HashF(Hash32_2((uint32_t)(c.cx * CHUNK_X + lx), (uint32_t)(c.cz * CHUNK_Z + lz))) * 3.0f);
    int topY = trunkBaseY + trunkH;

    for (int i = 0; i < trunkH; i++) {
        if (trunkBaseY + i < CHUNK_H)
            c.SetBlock(lx, trunkBaseY + i, lz, B_LogOak);
    }

    // Leaves: layered canopy.
    for (int dy = -2; dy <= 1; dy++) {
        int radius = (dy <= -1) ? 2 : 1;
        for (int dx = -radius; dx <= radius; dx++) {
            for (int dz = -radius; dz <= radius; dz++) {
                if (dx == 0 && dz == 0 && dy <= 0) continue; // trunk space
                // Round off the very corners.
                if (abs(dx) == radius && abs(dz) == radius && dy <= -1) {
                    if (HashF(Hash32_3((uint32_t)(lx + dx), (uint32_t)(topY + dy), (uint32_t)(lz + dz))) < 0.5f)
                        continue;
                }
                int wx = lx + dx, wy = topY + dy, wz = lz + dz;
                if (wx < 0 || wx >= CHUNK_X || wz < 0 || wz >= CHUNK_Z || wy < 0 || wy >= CHUNK_H) continue;
                if (c.GetBlock(wx, wy, wz) == B_Air)
                    c.SetBlock(wx, wy, wz, B_LeavesOak);
            }
        }
    }
    if (topY + 1 < CHUNK_H) c.SetBlock(lx, topY + 1, lz, B_LeavesOak);
}

void World::GenerateChunk(int cx, int cz) {
    Chunk* c = GetOrCreateChunk(cx, cz);
    if (c->generated) return;
    c->generated = true;

    for (int lz = 0; lz < CHUNK_Z; lz++) {
        for (int lx = 0; lx < CHUNK_X; lx++) {
            int x = cx * CHUNK_X + lx;
            int z = cz * CHUNK_Z + lz;
            GenerateColumn(x, z, *c);
        }
    }

    // Trees: trunk kept inside the chunk so canopies never cross borders.
    for (int lz = 2; lz <= 13; lz++) {
        for (int lx = 2; lx <= 13; lx++) {
            int x = cx * CHUNK_X + lx;
            int z = cz * CHUNK_Z + lz;
            int h = HeightAt(x, z);
            if (h < SEA_LEVEL || h >= CHUNK_H - 8) continue;
            if (c->GetBlock(lx, h, lz) != B_Grass) continue;
            float humid = HumidityAt(x, z);
            float density = (humid > 0.55f) ? 0.05f : 0.012f;
            float r = HashF(Hash32_2((uint32_t)x, (uint32_t)z));
            if (r < density) {
                BuildTree(*c, lx, h + 1, lz);
            }
        }
    }

    // Bake the collider now that all blocks are in place. (Falling blocks are
    // only triggered by later edits, not by generation-time terrain features.)
    if (physics) physics->SyncChunk(*c);
}

bool World::NeighborsReady(int cx, int cz) {
    for (int dz = -1; dz <= 1; dz++)
        for (int dx = -1; dx <= 1; dx++) {
            Chunk* n = GetChunk(cx + dx, cz + dz);
            if (!n || !n->generated) return false;
        }
    return true;
}

// ---------------------------------------------------------------------------
// Meshing (with ambient occlusion and per-face directional shading)
// ---------------------------------------------------------------------------

namespace {

struct FaceCorner {
    float ox, oy, oz;
    float u, v;
    int s1[3], s2[3], c[3];
};
struct FaceDef {
    float shade;
    FaceCorner corners[4];
};

// Faces: 0=+Y, 1=-Y, 2=+X, 3=-X, 4=+Z, 5=-Z
const FaceDef kFaces[6] = {
    // +Y top (shade 1.0)
    { 1.0f, {
        { 0,1,0, 0,0, {-1,1,0},{0,1,-1},{-1,1,-1} },
        { 1,1,0, 1,0, { 1,1,0},{0,1,-1},{ 1,1,-1} },
        { 1,1,1, 1,1, { 1,1,0},{0,1, 1},{ 1,1, 1} },
        { 0,1,1, 0,1, {-1,1,0},{0,1, 1},{-1,1, 1} },
    }},
    // -Y bottom (shade 0.5)
    { 0.5f, {
        { 0,0,0, 0,0, {-1,-1,0},{0,-1,-1},{-1,-1,-1} },
        { 1,0,0, 1,0, { 1,-1,0},{0,-1,-1},{ 1,-1,-1} },
        { 1,0,1, 1,1, { 1,-1,0},{0,-1, 1},{ 1,-1, 1} },
        { 0,0,1, 0,1, {-1,-1,0},{0,-1, 1},{-1,-1, 1} },
    }},
    // +X east (shade 0.8)
    { 0.8f, {
        { 1,0,0, 0,1, {1,-1,0},{1,0,-1},{1,-1,-1} },
        { 1,1,0, 0,0, {1, 1,0},{1,0,-1},{1, 1,-1} },
        { 1,1,1, 1,0, {1, 1,0},{1,0, 1},{1, 1, 1} },
        { 1,0,1, 1,1, {1,-1,0},{1,0, 1},{1,-1, 1} },
    }},
    // -X west (shade 0.8)
    { 0.8f, {
        { 0,0,0, 0,1, {-1,-1,0},{-1,0,-1},{-1,-1,-1} },
        { 0,1,0, 0,0, {-1, 1,0},{-1,0,-1},{-1, 1,-1} },
        { 0,1,1, 1,0, {-1, 1,0},{-1,0, 1},{-1, 1, 1} },
        { 0,0,1, 1,1, {-1,-1,0},{-1,0, 1},{-1,-1, 1} },
    }},
    // +Z south (shade 0.6)
    { 0.6f, {
        { 0,0,1, 0,1, {-1,0,1},{0,-1,1},{-1,-1,1} },
        { 1,0,1, 1,1, { 1,0,1},{0,-1,1},{ 1,-1,1} },
        { 1,1,1, 1,0, { 1,0,1},{0, 1,1},{ 1, 1,1} },
        { 0,1,1, 0,0, {-1,0,1},{0, 1,1},{-1, 1,1} },
    }},
    // -Z north (shade 0.6)
    { 0.6f, {
        { 0,0,0, 0,1, {-1,0,-1},{0,-1,-1},{-1,-1,-1} },
        { 1,0,0, 1,1, { 1,0,-1},{0,-1,-1},{ 1,-1,-1} },
        { 1,1,0, 1,0, { 1,0,-1},{0, 1,-1},{ 1, 1,-1} },
        { 0,1,0, 0,0, {-1,0,-1},{0, 1,-1},{-1, 1,-1} },
    }},
};

const int kFaceNormal[6][3] = {
    {0,1,0},{0,-1,0},{1,0,0},{-1,0,0},{0,0,1},{0,0,-1}
};

const float kAoTable[4] = { 0.5f, 0.72f, 0.86f, 1.0f };

} // namespace

void World::BuildChunkMesh(Chunk& c) {
    std::vector<WorldVertex> verts;
    std::vector<uint32_t> idx[PASS_COUNT];
    verts.reserve(4096);

    // Bake a night-time tree-light field into the vertex emissive channel.
    // Log/leaves cells glow at full strength and surrounding cells receive a
    // smooth falloff, so every tree becomes a small light source at night.
    constexpr int kTreeLightR = 6;
    const int baseX = c.cx * CHUNK_X;
    const int baseZ = c.cz * CHUNK_Z;
    const int GW = CHUNK_X + 2 * kTreeLightR;
    const int GD = CHUNK_Z + 2 * kTreeLightR;
    const int GH = CHUNK_H;
    std::vector<float> treeGlow((size_t)GH * GD * GW, 0.0f);

    auto paintTreeLight = [&](int tx, int ty, int tz) {
        for (int dy = -kTreeLightR; dy <= kTreeLightR; dy++) {
            int y = ty + dy;
            if (y < 0 || y >= GH) continue;
            for (int dz = -kTreeLightR; dz <= kTreeLightR; dz++) {
                int z = tz + dz;
                int zl = z - baseZ + kTreeLightR;
                if (zl < 0 || zl >= GD) continue;
                for (int dx = -kTreeLightR; dx <= kTreeLightR; dx++) {
                    int x = tx + dx;
                    int xl = x - baseX + kTreeLightR;
                    if (xl < 0 || xl >= GW) continue;
                    float d2 = (float)(dx * dx + dy * dy + dz * dz);
                    float r2 = (float)(kTreeLightR * kTreeLightR);
                    if (d2 > r2) continue;
                    float a = 1.0f - sqrtf(d2) / (float)kTreeLightR;
                    a *= a;
                    float& g = treeGlow[((size_t)y * GD + zl) * GW + xl];
                    if (a > g) g = a;
                }
            }
        }
    };

    for (int y = 0; y < GH; y++) {
        for (int z = baseZ - kTreeLightR; z < baseZ + CHUNK_Z + kTreeLightR; z++) {
            for (int x = baseX - kTreeLightR; x < baseX + CHUNK_X + kTreeLightR; x++) {
                uint8_t b = GetBlock(x, y, z);
                if (b == B_LogOak || b == B_LeavesOak)
                    paintTreeLight(x, y, z);
            }
        }
    }

    auto glowAt = [&](int px, int py, int pz) -> float {
        int xl = px - baseX + kTreeLightR;
        int yl = py;
        int zl = pz - baseZ + kTreeLightR;
        if (xl < 0 || xl >= GW || yl < 0 || yl >= GH || zl < 0 || zl >= GD) return 0.0f;
        return treeGlow[((size_t)yl * GD + zl) * GW + xl];
    };

    auto tileUV = [](int tile, float& u0, float& v0, float& u1, float& v1) {
        g_atlas.TileUV(tile, u0, v0, u1, v1);
    };

    auto emitCubeFace = [&](int face, int tile, int px, int py, int pz, int pass) {
        const FaceDef& fd = kFaces[face];
        float u0, v0, u1, v1;
        tileUV(tile, u0, v0, u1, v1);
        uint32_t base = (uint32_t)verts.size();
        for (int k = 0; k < 4; k++) {
            const FaceCorner& fc = fd.corners[k];
            WorldVertex wv;
            wv.x = px + fc.ox;
            wv.y = py + fc.oy;
            wv.z = pz + fc.oz;
            wv.u = u0 + fc.u * (u1 - u0);
            wv.v = v0 + fc.v * (v1 - v0);
            int s1 = IsOpaqueBlock(GetBlock(px + fc.s1[0], py + fc.s1[1], pz + fc.s1[2])) ? 1 : 0;
            int s2 = IsOpaqueBlock(GetBlock(px + fc.s2[0], py + fc.s2[1], pz + fc.s2[2])) ? 1 : 0;
            int cc = IsOpaqueBlock(GetBlock(px + fc.c[0],  py + fc.c[1],  pz + fc.c[2])) ? 1 : 0;
            int level = (s1 && s2) ? 0 : (3 - s1 - s2 - cc);
            wv.bright = fd.shade * kAoTable[level];
            wv.emissive = glowAt(px, py, pz);
            verts.push_back(wv);
        }
        idx[pass].push_back(base + 0);
        idx[pass].push_back(base + 1);
        idx[pass].push_back(base + 2);
        idx[pass].push_back(base + 0);
        idx[pass].push_back(base + 2);
        idx[pass].push_back(base + 3);
    };

    auto emitCross = [&](int tile, int px, int py, int pz) {
        float u0, v0, u1, v1;
        tileUV(tile, u0, v0, u1, v1);
        // Two crossed quads.
        float x0 = px, x1 = px + 1.0f;
        float y0 = py, y1 = py + 1.0f;
        float z0 = pz, z1 = pz + 1.0f;
        WorldVertex q[8];
        // Quad 1 (diagonal \ when seen from above)
        float e = glowAt(px, py, pz);
        q[0] = { x0, y0, z0, u0, v1, 1.0f, e };
        q[1] = { x1, y0, z1, u1, v1, 1.0f, e };
        q[2] = { x1, y1, z1, u1, v0, 1.0f, e };
        q[3] = { x0, y1, z0, u0, v0, 1.0f, e };
        // Quad 2 (diagonal /)
        q[4] = { x0, y0, z1, u1, v1, 0.9f, e };
        q[5] = { x1, y0, z0, u0, v1, 0.9f, e };
        q[6] = { x1, y1, z0, u0, v0, 0.9f, e };
        q[7] = { x0, y1, z1, u1, v0, 0.9f, e };
        uint32_t base = (uint32_t)verts.size();
        for (int k = 0; k < 8; k++) verts.push_back(q[k]);
        idx[PASS_CUTOUT].push_back(base + 0);
        idx[PASS_CUTOUT].push_back(base + 1);
        idx[PASS_CUTOUT].push_back(base + 2);
        idx[PASS_CUTOUT].push_back(base + 0);
        idx[PASS_CUTOUT].push_back(base + 2);
        idx[PASS_CUTOUT].push_back(base + 3);
        idx[PASS_CUTOUT].push_back(base + 4);
        idx[PASS_CUTOUT].push_back(base + 5);
        idx[PASS_CUTOUT].push_back(base + 6);
        idx[PASS_CUTOUT].push_back(base + 4);
        idx[PASS_CUTOUT].push_back(base + 6);
        idx[PASS_CUTOUT].push_back(base + 7);
    };

    for (int ly = 0; ly < CHUNK_H; ly++) {
        for (int lz = 0; lz < CHUNK_Z; lz++) {
            for (int lx = 0; lx < CHUNK_X; lx++) {
                uint8_t b = c.GetBlock(lx, ly, lz);
                if (b == B_Air) continue;
                const BlockDef& def = BlockDefOf(b);
                int px = c.cx * CHUNK_X + lx;
                int py = ly;
                int pz = c.cz * CHUNK_Z + lz;

                if (def.cross) {
                    emitCross(def.texTop, px, py, pz);
                    continue;
                }

                for (int f = 0; f < 6; f++) {
                    int nx = px + kFaceNormal[f][0];
                    int ny = py + kFaceNormal[f][1];
                    int nz = pz + kFaceNormal[f][2];
                    uint8_t nb = GetBlock(nx, ny, nz);
                    int tile = (f == 0) ? def.texTop : (f == 1) ? def.texBottom : def.texSide;

                    if (def.transparent) {
                        bool visible = (nb == B_Air) || BlockDefOf(nb).cross ||
                            (BlockDefOf(nb).transparent && nb != b);
                        if (visible) emitCubeFace(f, tile, px, py, pz, PASS_TRANSLUCENT);
                    } else {
                        if (!IsOpaqueBlock(nb))
                            emitCubeFace(f, tile, px, py, pz, PASS_OPAQUE);
                    }
                }
            }
        }
    }

    // Concatenate the three index lists.
    std::vector<uint32_t> allIdx;
    allIdx.reserve(idx[0].size() + idx[1].size() + idx[2].size());
    for (int p = 0; p < PASS_COUNT; p++) {
        c.indexOffset[p] = (uint32_t)allIdx.size();
        c.indexCount[p] = (uint32_t)idx[p].size();
        allIdx.insert(allIdx.end(), idx[p].begin(), idx[p].end());
    }

    if (!allIdx.empty()) {
        g_gpu.UploadMesh(verts.data(), (UINT)sizeof(WorldVertex), (UINT)verts.size(),
                         allIdx.data(), (UINT)allIdx.size(), c.mesh);
        // Cache the actual world-space AABB for renderer-side frustum culling
        // (much tighter than the full 16x128x16 chunk volume for most terrain).
        float mnx = 1e30f, mny = 1e30f, mnz = 1e30f;
        float mxx = -1e30f, mxy = -1e30f, mxz = -1e30f;
        for (const auto& v : verts) {
            if (v.x < mnx) mnx = v.x;
            if (v.y < mny) mny = v.y;
            if (v.z < mnz) mnz = v.z;
            if (v.x > mxx) mxx = v.x;
            if (v.y > mxy) mxy = v.y;
            if (v.z > mxz) mxz = v.z;
        }
        c.meshMinX = mnx; c.meshMinY = mny; c.meshMinZ = mnz;
        c.meshMaxX = mxx; c.meshMaxY = mxy; c.meshMaxZ = mxz;
    }
    c.hasMesh = true;
    c.cpuVerts = std::move(verts);
    c.cpuIndices = std::move(allIdx);

    // Mark the region containing this chunk dirty; BuildDirtyRegions() rebuilds
    // merged meshes in batch after the per-chunk build loop, so a region with
    // several chunks updated in the same frame is assembled only once.
    int gx = (int)floorf((float)c.cx / kChunkGroupSize);
    int gz = (int)floorf((float)c.cz / kChunkGroupSize);
    GetOrCreateRegion(gx, gz)->dirty = true;
}

ChunkRegion* World::GetOrCreateRegion(int gx, int gz) {
    uint64_t key = Key(gx, gz);
    auto it = regions.find(key);
    if (it != regions.end()) return it->second.get();
    auto r = std::make_unique<ChunkRegion>();
    r->gx = gx;
    r->gz = gz;
    ChunkRegion* p = r.get();
    regions[key] = std::move(r);
    return p;
}

void World::BuildRegionMesh(int gx, int gz) {
    ChunkRegion& r = *GetOrCreateRegion(gx, gz);

    std::vector<WorldVertex> verts;
    std::vector<uint32_t> idx[PASS_COUNT];
    verts.reserve(16384);

    float mnx = 1e30f, mny = 1e30f, mnz = 1e30f;
    float mxx = -1e30f, mxy = -1e30f, mxz = -1e30f;
    bool any = false;

    for (int dz = 0; dz < kChunkGroupSize; dz++) {
        for (int dx = 0; dx < kChunkGroupSize; dx++) {
            Chunk* c = GetChunk(gx * kChunkGroupSize + dx, gz * kChunkGroupSize + dz);
            if (!c || !c->hasMesh || c->cpuVerts.empty()) continue;
            any = true;
            uint32_t base = (uint32_t)verts.size();
            verts.insert(verts.end(), c->cpuVerts.begin(), c->cpuVerts.end());
            for (int p = 0; p < PASS_COUNT; p++) {
                for (uint32_t i = c->indexOffset[p]; i < c->indexOffset[p] + c->indexCount[p]; i++) {
                    idx[p].push_back(c->cpuIndices[i] + base);
                }
            }
            if (c->meshMinX < mnx) mnx = c->meshMinX;
            if (c->meshMinY < mny) mny = c->meshMinY;
            if (c->meshMinZ < mnz) mnz = c->meshMinZ;
            if (c->meshMaxX > mxx) mxx = c->meshMaxX;
            if (c->meshMaxY > mxy) mxy = c->meshMaxY;
            if (c->meshMaxZ > mxz) mxz = c->meshMaxZ;
        }
    }

    if (!any) {
        r.hasMesh = false;
        r.dirty = false;
        return;
    }

    std::vector<uint32_t> allIdx;
    allIdx.reserve(idx[0].size() + idx[1].size() + idx[2].size());
    for (int p = 0; p < PASS_COUNT; p++) {
        r.indexOffset[p] = (uint32_t)allIdx.size();
        r.indexCount[p] = (uint32_t)idx[p].size();
        allIdx.insert(allIdx.end(), idx[p].begin(), idx[p].end());
    }

    g_gpu.UploadMesh(verts.data(), (UINT)sizeof(WorldVertex), (UINT)verts.size(),
                     allIdx.data(), (UINT)allIdx.size(), r.mesh);
    r.minX = mnx; r.minY = mny; r.minZ = mnz;
    r.maxX = mxx; r.maxY = mxy; r.maxZ = mxz;
    r.hasMesh = true;
    r.dirty = false;
}

void World::BuildDirtyRegions() {
    for (auto& kv : regions) {
        ChunkRegion& r = *kv.second;
        if (r.dirty)
            BuildRegionMesh(r.gx, r.gz);
    }
}

// ---------------------------------------------------------------------------
// World update / streaming
// ---------------------------------------------------------------------------

void World::BuildInitial(int pcx, int pcz) {
    BuildInitial(pcx, pcz, renderDistance);
}

void World::BuildInitial(int pcx, int pcz, int radius) {
    int R = radius;
    for (int dz = -R; dz <= R; dz++)
        for (int dx = -R; dx <= R; dx++) {
            if (dx * dx + dz * dz > R * R) continue;
            int cx = pcx + dx, cz = pcz + dz;
            Chunk* c = GetOrCreateChunk(cx, cz);
            if (!c->generated) GenerateChunk(cx, cz);
            c->dirty = true;
        }
    for (int dz = -R; dz <= R; dz++)
        for (int dx = -R; dx <= R; dx++) {
            if (dx * dx + dz * dz > R * R) continue;
            int cx = pcx + dx, cz = pcz + dz;
            Chunk* c = GetChunk(cx, cz);
            if (c && c->dirty && NeighborsReady(cx, cz)) {
                BuildChunkMesh(*c);
                c->dirty = false;
            }
        }
    BuildDirtyRegions();
}

void World::Update(int pcx, int pcz) {
    int R = renderDistance;
    statChunksGeneratedThisFrame = 0;
    statMeshesBuiltThisFrame = 0;

    // The chunk the player is standing in (and its 8 immediate neighbors) must
    // exist before physics steps this frame: the player must never be standing
    // on a missing collider. This is a fixed-size 3x3 generation, so the very
    // first frame after launch does a few milliseconds of work instead of the
    // old full render-distance generation.
    const int kUrgentRadius = 1;
    for (int dz = -kUrgentRadius; dz <= kUrgentRadius; dz++) {
        for (int dx = -kUrgentRadius; dx <= kUrgentRadius; dx++) {
            int cx = pcx + dx, cz = pcz + dz;
            Chunk* c = GetOrCreateChunk(cx, cz);
            if (!c->generated) {
                GenerateChunk(cx, cz);
                c->dirty = true;
                statChunksGeneratedThisFrame++;
            }
        }
    }

    // Fill in the rest of the view radius incrementally, closest chunks first,
    // so the first interactive frame stays short and the world streams in over
    // the next few frames.
    int genBudget = 2;
    for (int ring = kUrgentRadius + 1; ring <= R && genBudget > 0; ring++) {
        for (int dz = -ring; dz <= ring && genBudget > 0; dz++) {
            for (int dx = -ring; dx <= ring && genBudget > 0; dx++) {
                if (dx * dx + dz * dz > R * R) continue;
                int cx = pcx + dx, cz = pcz + dz;
                Chunk* c = GetOrCreateChunk(cx, cz);
                if (!c->generated) {
                    GenerateChunk(cx, cz);
                    c->dirty = true;
                    genBudget--;
                    statChunksGeneratedThisFrame++;
                }
            }
        }
    }

    // Build a few dirty meshes per frame (closest first).
    int budget = 3;
    for (int ring = 0; ring <= R && budget > 0; ring++) {
        for (int dz = -ring; dz <= ring && budget > 0; dz++)
            for (int dx = -ring; dx <= ring && budget > 0; dx++) {
                if (dx * dx + dz * dz > R * R) continue;
                int cx = pcx + dx, cz = pcz + dz;
                Chunk* c = GetChunk(cx, cz);
                if (c && c->dirty && NeighborsReady(cx, cz)) {
                    BuildChunkMesh(*c);
                    c->dirty = false;
                    budget--;
                    statMeshesBuiltThisFrame++;
                }
            }
    }
    BuildDirtyRegions();
}

// ---------------------------------------------------------------------------
// Falling blocks (Box3D dynamic rigid bodies)
// ---------------------------------------------------------------------------

// After a block was placed/broken, make every block that lost support fall.
// Rules:
//   - sand/gravel fall when the block directly below is non-solid (Minecraft);
//   - other solid blocks fall only when their whole 6-connected solid component
//     is not connected to bedrock (y==0) -- i.e. an entire floating
//     shelf/island/column collapses, while anything connected to the ground
//     (even hanging off a grounded column's side) stays.
void World::AfterBlockEdit(int x, int y, int z) {
    if (!physics) return;

    struct IVec3 { int x, y, z; };

    std::vector<IVec3> queue;
    std::unordered_set<uint64_t> visited;
    std::unordered_set<uint64_t> touched;

    auto enqueue = [&](int nx, int ny, int nz) {
        if (ny >= 0 && ny < CHUNK_H) queue.push_back({ nx, ny, nz });
    };

    auto removeBlock = [&](const IVec3& c, uint8_t b) {
        int ccx = (int)floorf((float)c.x / CHUNK_X);
        int ccz = (int)floorf((float)c.z / CHUNK_Z);
        int lx = c.x - ccx * CHUNK_X;
        int lz = c.z - ccz * CHUNK_Z;
        Chunk* ch = GetOrCreateChunk(ccx, ccz);
        ch->SetBlock(lx, c.y, lz, B_Air);
        ch->dirty = true;
        if (lx == 0) { Chunk* n = GetChunk(ccx - 1, ccz); if (n) n->dirty = true; }
        if (lx == CHUNK_X - 1) { Chunk* n = GetChunk(ccx + 1, ccz); if (n) n->dirty = true; }
        if (lz == 0) { Chunk* n = GetChunk(ccx, ccz - 1); if (n) n->dirty = true; }
        if (lz == CHUNK_Z - 1) { Chunk* n = GetChunk(ccx, ccz + 1); if (n) n->dirty = true; }
        touched.insert(Key(ccx, ccz));
        physics->SpawnFallingBlock(c.x, c.y, c.z, b);
    };

    // Remove a solid voxel from the grid (marking chunks dirty) WITHOUT spawning
    // a body, so a whole floating component can be collected first and spawned as
    // one welded rigid cluster (falls/lands as a single piece, never shatters).
    auto removeBlockNoSpawn = [&](const IVec3& c) {
        int ccx = (int)floorf((float)c.x / CHUNK_X);
        int ccz = (int)floorf((float)c.z / CHUNK_Z);
        int lx = c.x - ccx * CHUNK_X;
        int lz = c.z - ccz * CHUNK_Z;
        Chunk* ch = GetOrCreateChunk(ccx, ccz);
        ch->SetBlock(lx, c.y, lz, B_Air);
        ch->dirty = true;
        if (lx == 0) { Chunk* n = GetChunk(ccx - 1, ccz); if (n) n->dirty = true; }
        if (lx == CHUNK_X - 1) { Chunk* n = GetChunk(ccx + 1, ccz); if (n) n->dirty = true; }
        if (lz == 0) { Chunk* n = GetChunk(ccx, ccz - 1); if (n) n->dirty = true; }
        if (lz == CHUNK_Z - 1) { Chunk* n = GetChunk(ccx, ccz + 1); if (n) n->dirty = true; }
        touched.insert(Key(ccx, ccz));
    };

    // Flood-fill the 6-connected solid component containing (sx,sy,sz).
    // Returns true as soon as it reaches bedrock (y==0), which means the
    // component is grounded (this keeps the search cheap for terrain). The
    // "-Y" neighbor is pushed last so the depth-first search heads straight
    // down toward bedrock. Otherwise fills `component` with the whole floating
    // component and returns false.
    auto floodComponent = [&](int sx, int sy, int sz, std::vector<IVec3>& component) -> bool {
        std::vector<IVec3> stack;
        std::unordered_set<uint64_t> seen;
        stack.push_back({ sx, sy, sz });
        seen.insert(PosKey(sx, sy, sz));
        while (!stack.empty()) {
            IVec3 c = stack.back();
            stack.pop_back();
            if (c.y == 0) return true;   // reached bedrock -> grounded
            if (c.y < 0 || c.y >= CHUNK_H) continue;
            uint8_t b = GetBlock(c.x, c.y, c.z);
            if (!IsSolidBlock(b)) continue;
            component.push_back(c);
            // Order matters: push -Y last so it is popped first (fast descent).
            static const int d[6][3] = { {1,0,0},{-1,0,0},{0,1,0},{0,0,1},{0,0,-1},{0,-1,0} };
            for (int i = 0; i < 6; i++) {
                int nx = c.x + d[i][0], ny = c.y + d[i][1], nz = c.z + d[i][2];
                if (ny < 0 || ny >= CHUNK_H) continue;
                uint64_t nk = PosKey(nx, ny, nz);
                if (!seen.count(nk) && IsSolidBlock(GetBlock(nx, ny, nz))) {
                    seen.insert(nk);
                    stack.push_back({ nx, ny, nz });
                }
            }
        }
        return false;
    };

    // Seed with the edited cell and its six neighbors.
    enqueue(x, y, z);
    enqueue(x - 1, y, z); enqueue(x + 1, y, z);
    enqueue(x, y - 1, z); enqueue(x, y + 1, z);
    enqueue(x, y, z - 1); enqueue(x, y, z + 1);

    while (!queue.empty()) {
        IVec3 c = queue.back();
        queue.pop_back();
        if (c.y < 0 || c.y >= CHUNK_H) continue;
        if (visited.count(PosKey(c.x, c.y, c.z))) continue;

        uint8_t b = GetBlock(c.x, c.y, c.z);
        if (!IsSolidBlock(b)) { visited.insert(PosKey(c.x, c.y, c.z)); continue; }

        bool gravity = (b == B_Sand || b == B_Gravel);
        bool belowSolid = IsSolidBlock(GetBlock(c.x, c.y - 1, c.z));

        if (gravity) {
            visited.insert(PosKey(c.x, c.y, c.z));
            if (!belowSolid) {
                removeBlock(c, b);
                enqueue(c.x, c.y + 1, c.z);
                enqueue(c.x + 1, c.y, c.z); enqueue(c.x - 1, c.y, c.z);
                enqueue(c.x, c.y, c.z + 1); enqueue(c.x, c.y, c.z - 1);
            }
        } else if (belowSolid) {
            visited.insert(PosKey(c.x, c.y, c.z));
        } else {
            std::vector<IVec3> component;
            bool grounded = floodComponent(c.x, c.y, c.z, component);
            if (grounded) {
                visited.insert(PosKey(c.x, c.y, c.z));
            } else {
                // The whole 6-connected component is floating. Remove every block
                // from the grid, then spawn them as ONE welded rigid cluster so the
                // structure falls and lands as a single piece instead of scattering
                // into independent cubes (like a basketball that never atomizes).
                std::vector<FallingVoxel> cluster;
                cluster.reserve(component.size());
                for (const IVec3& blk : component) {
                    visited.insert(PosKey(blk.x, blk.y, blk.z));
                    uint8_t bb = GetBlock(blk.x, blk.y, blk.z);
                    if (!IsSolidBlock(bb)) continue;
                    removeBlockNoSpawn(blk);
                    cluster.push_back({ blk.x, blk.y, blk.z, bb });
                    enqueue(blk.x, blk.y + 1, blk.z);
                    enqueue(blk.x + 1, blk.y, blk.z); enqueue(blk.x - 1, blk.y, blk.z);
                    enqueue(blk.x, blk.y, blk.z + 1); enqueue(blk.x, blk.y, blk.z - 1);
                }
                physics->SpawnFallingCluster(cluster);
            }
        }
    }

    // Rebuild each affected chunk's collider once (not once per block).
    for (uint64_t k : touched) {
        auto it = chunks.find(k);
        if (it != chunks.end()) physics->SyncChunk(*it->second);
    }
}

void World::FindSpawn(float& x, float& y, float& z) {
    // Search a spiral for a land surface above the sea.
    for (int r = 0; r < 256; r++) {
        for (int ang = 0; ang < 4; ang++) {
            int px = 0, pz = 0;
            switch (ang) {
                case 0: px = r; pz = 0; break;
                case 1: px = 0; pz = r; break;
                case 2: px = -r; pz = 0; break;
                case 3: px = 0; pz = -r; break;
            }
            int h = HeightAt(px, pz);
            if (h > SEA_LEVEL + 1) {
                x = px + 0.5f;
                y = (float)h + 2.0f;
                z = pz + 0.5f;
                return;
            }
        }
    }
    x = 8.5f; y = 64.0f; z = 8.5f;
}
