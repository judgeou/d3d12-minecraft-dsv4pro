#include "physics.h"
#include "chunk.h"
#include "block.h"
#include <cmath>
#include <cfloat>

void PhysicsWorld::Init() {
    b3WorldDef def = b3DefaultWorldDef();
    def.gravity = b3Vec3{ 0.0f, -28.0f, 0.0f };
    def.enableSleep = true;
    worldId = b3CreateWorld(&def);
    initialized = true;
    accumulator = 0.0f;
}

void PhysicsWorld::Shutdown() {
    if (initialized && b3World_IsValid(worldId)) {
        b3DestroyWorld(worldId);
    }
    worldId = b3_nullWorldId;
    initialized = false;
    accumulator = 0.0f;

    // Baked compounds are owned by us, not by the world (shapes only hold a
    // pointer), so free them after the world (and its shapes) is gone.
    for (auto& kv : colliders) {
        if (kv.second.compound) b3DestroyCompound(kv.second.compound);
    }
    colliders.clear();
    dynamics.clear();
}

void PhysicsWorld::Step(float dt) {
    if (!initialized) return;
    accumulator += dt;
    if (accumulator > 0.25f) accumulator = 0.25f;   // avoid spiral of death
    while (accumulator >= kTimeStep) {
        b3World_Step(worldId, kTimeStep, kSubSteps);
        accumulator -= kTimeStep;
    }
}

void PhysicsWorld::SyncChunk(Chunk& c) {
    if (!initialized) return;

    uint64_t key = ((uint64_t)(uint32_t)c.cx << 32) | (uint32_t)c.cz;
    auto it = colliders.find(key);
    if (it != colliders.end()) {
        if (b3Body_IsValid(it->second.body)) b3DestroyBody(it->second.body);
        if (it->second.compound) b3DestroyCompound(it->second.compound);
        colliders.erase(it);
    }

    // Collect one unit-cube hull instance per solid block. Every child shares
    // the same unit-cube hull; only its local transform differs.
    std::vector<b3CompoundHullDef> hulls;
    b3BoxHull unitCube = b3MakeCubeHull(0.5f);
    b3SurfaceMaterial mat = b3DefaultSurfaceMaterial();
    mat.friction = 0.6f;

    for (int ly = 0; ly < CHUNK_H; ly++) {
        for (int lz = 0; lz < CHUNK_Z; lz++) {
            for (int lx = 0; lx < CHUNK_X; lx++) {
                if (!IsSolidBlock(c.GetBlock(lx, ly, lz))) continue;

                b3CompoundHullDef hd;
                hd.hull = &unitCube.base;
                hd.transform = b3Transform_identity;
                hd.transform.p.x = c.cx * CHUNK_X + lx + 0.5f;
                hd.transform.p.y = ly + 0.5f;
                hd.transform.p.z = c.cz * CHUNK_Z + lz + 0.5f;
                hd.material = mat;
                hulls.push_back(hd);
            }
        }
    }

    if (hulls.empty()) return;   // no solid blocks -> no collider needed

    b3CompoundDef cdef = { 0 };
    cdef.hulls = hulls.data();
    cdef.hullCount = (int)hulls.size();
    b3CompoundData* compound = b3CreateCompound(&cdef);
    if (!compound) return;

    b3BodyDef bd = b3DefaultBodyDef();
    bd.type = b3_staticBody;
    b3BodyId body = b3CreateBody(worldId, &bd);

    b3ShapeDef sd = b3DefaultShapeDef();
    b3CreateBakedCompoundShape(body, &sd, compound);

    ChunkCollider cc;
    cc.body = body;
    cc.compound = compound;
    colliders[key] = cc;
}

b3BodyId PhysicsWorld::CreateDynamicCube(float cx, float cy, float cz) {
    b3BodyDef bd = b3DefaultBodyDef();
    bd.type = b3_dynamicBody;
    bd.position = b3Vec3{ cx, cy, cz };
    // Lock all rotation so the block stays axis-aligned (rendering relies on
    // translation-only motion).
    bd.motionLocks.angularX = true;
    bd.motionLocks.angularY = true;
    bd.motionLocks.angularZ = true;
    b3BodyId body = b3CreateBody(worldId, &bd);

    b3BoxHull cube = b3MakeCubeHull(0.5f);
    b3ShapeDef sd = b3DefaultShapeDef();
    sd.density = 1.0f;
    sd.baseMaterial.friction = 0.6f;
    b3CreateHullShape(body, &sd, &cube.base);
    return body;
}

void PhysicsWorld::SpawnFallingBlock(int x, int y, int z, uint8_t blockId) {
    if (!initialized) return;
    b3BodyId body = CreateDynamicCube(x + 0.5f, y + 0.5f, z + 0.5f);
    DynamicBlock db;
    db.body = body;
    db.blockId = blockId;
    dynamics.push_back(db);
}

void PhysicsWorld::SpawnGluedBlock(int targetIndex, uint8_t blockId, int nx, int ny, int nz) {
    if (!initialized) return;
    if (targetIndex < 0 || targetIndex >= (int)dynamics.size()) return;
    b3BodyId target = dynamics[targetIndex].body;
    if (!b3Body_IsValid(target)) return;

    float nfx = (float)nx, nfy = (float)ny, nfz = (float)nz;
    b3Vec3 tc = b3Body_GetPosition(target);
    b3Vec3 nc = b3Vec3{ tc.x + nfx, tc.y + nfy, tc.z + nfz };

    b3BodyId body = CreateDynamicCube(nc.x, nc.y, nc.z);

    // Weld the new block to the target so they move together as one rigid unit.
    // Both bodies are rotation-locked and axis-aligned, so a single weld joint
    // at the shared face center fully glues them.
    b3WeldJointDef wd = b3DefaultWeldJointDef();
    wd.base.bodyIdA = target;
    wd.base.bodyIdB = body;
    wd.base.localFrameA = b3Transform_identity;
    wd.base.localFrameA.p = b3Vec3{ nfx * 0.5f, nfy * 0.5f, nfz * 0.5f };
    wd.base.localFrameB = b3Transform_identity;
    wd.base.localFrameB.p = b3Vec3{ -nfx * 0.5f, -nfy * 0.5f, -nfz * 0.5f };
    wd.base.constraintHertz = 240.0f;   // stiffer weld (solver clamps to Nyquist)
    b3CreateWeldJoint(worldId, &wd);

    DynamicBlock db;
    db.body = body;
    db.blockId = blockId;
    dynamics.push_back(db);
}

DynamicBlockHit PhysicsWorld::RaycastDynamic(const b3Vec3& origin, const b3Vec3& dir, float maxDist) const {
    DynamicBlockHit best;
    best.dist = maxDist;
    const float half = 0.5f;
    const float o[3] = { origin.x, origin.y, origin.z };
    const float d[3] = { dir.x, dir.y, dir.z };

    for (int i = 0; i < (int)dynamics.size(); i++) {
        b3Vec3 center = b3Body_GetPosition(dynamics[i].body);
        const float c[3] = { center.x, center.y, center.z };

        float tmin = -FLT_MAX, tmax = FLT_MAX;
        int entryAxis = -1, exitAxis = -1;
        bool miss = false;
        for (int a = 0; a < 3; a++) {
            if (fabsf(d[a]) < 1e-8f) {
                if (o[a] < c[a] - half || o[a] > c[a] + half) { miss = true; break; }
            } else {
                float inv = 1.0f / d[a];
                float t1 = (c[a] - half - o[a]) * inv;
                float t2 = (c[a] + half - o[a]) * inv;
                if (t1 > t2) { float tmp = t1; t1 = t2; t2 = tmp; }
                if (t1 > tmin) { tmin = t1; entryAxis = a; }
                if (t2 < tmax) { tmax = t2; exitAxis = a; }
                if (tmin > tmax) { miss = true; break; }
            }
        }
        if (miss) continue;

        float t = tmin;
        if (t < 0.0f) t = 0.0f;   // eye inside the block counts as a hit
        if (t < best.dist) {
            best.dist = t;
            best.index = i;

            // Face normal: the entry face (opposite the ray) for outside hits,
            // or the exit face (along the ray) when the eye is inside the block.
            int axis = (tmin >= 0.0f) ? entryAxis : exitAxis;
            int sign = 0;
            if (axis >= 0)
                sign = (tmin >= 0.0f) ? (d[axis] > 0.0f ? -1 : 1)
                                      : (d[axis] > 0.0f ? 1 : -1);
            best.nx = best.ny = best.nz = 0;
            if (axis == 0) best.nx = sign;
            else if (axis == 1) best.ny = sign;
            else if (axis == 2) best.nz = sign;
        }
    }
    return best;
}

void PhysicsWorld::DestroyDynamic(int index) {
    if (index < 0 || index >= (int)dynamics.size()) return;
    if (b3Body_IsValid(dynamics[index].body)) b3DestroyBody(dynamics[index].body);
    dynamics[index] = dynamics.back();
    dynamics.pop_back();
}

void PhysicsWorld::GatherDynamicBlocks(std::vector<DynamicBlockRender>& out) const {
    out.clear();
    out.reserve(dynamics.size());
    for (const auto& d : dynamics) {
        b3Vec3 p = b3Body_GetPosition(d.body);
        DynamicBlockRender r;
        r.blockId = d.blockId;
        r.x = p.x;
        r.y = p.y;
        r.z = p.z;
        out.push_back(r);
    }
}
