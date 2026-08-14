#include "physics.h"
#include "chunk.h"
#include "block.h"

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

void PhysicsWorld::SpawnFallingBlock(int x, int y, int z, uint8_t blockId) {
    if (!initialized) return;

    b3BodyDef bd = b3DefaultBodyDef();
    bd.type = b3_dynamicBody;
    bd.position = b3Vec3{ x + 0.5f, y + 0.5f, z + 0.5f };
    // Lock all rotation so the block falls axis-aligned (rendering relies on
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

    DynamicBlock db;
    db.body = body;
    db.blockId = blockId;
    dynamics.push_back(db);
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
