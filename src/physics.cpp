#include "physics.h"
#include "chunk.h"
#include "block.h"
#include "world.h"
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
    playerBody = b3_nullBodyId;

    // Baked meshes are owned by us, not by the world (shapes only hold a
    // pointer), so free them after the world (and its shapes) is gone.
    for (auto& kv : colliders) {
        if (kv.second.mesh) b3DestroyMesh(kv.second.mesh);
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
        if (it->second.mesh) b3DestroyMesh(it->second.mesh);
        colliders.erase(it);
    }

    // Build a collision MESH from the visible solid faces (solid block adjacent
    // to a non-solid neighbor). A mesh gives the static terrain a single, clean
    // contact surface; the previous baked-compound (one unit-cube hull per voxel)
    // produced degenerate multi-manifold contacts along shared voxel edges that
    // froze a resting dynamic block (could not be pushed).
    std::vector<b3Vec3> verts;
    std::vector<int32_t> tris;

    const int originX = c.cx * CHUNK_X;
    const int originZ = c.cz * CHUNK_Z;

    // 6 directions with axis + sign, matching the render mesher's face normals.
    auto solidAt = [&](int x, int y, int z) -> bool {
        if (!world) return false;
        if (y < 0 || y >= CHUNK_H) return false;   // top/bottom of the world are air
        int ncx = (int)floorf((float)x / CHUNK_X);
        int ncz = (int)floorf((float)z / CHUNK_Z);
        Chunk* n = world->GetChunk(ncx, ncz);
        // Streaming: a not-yet-generated neighbor is treated as solid rather
        // than air. This keeps the physics mesh from baking temporary walls on
        // the edge of the generated area (walls that would otherwise persist
        // after the neighbor is generated). The player is never allowed to
        // stand on a missing chunk; World::Update generates the 3x3 around the
        // player before physics runs.
        if (!n || !n->generated) return true;
        int lx = x - ncx * CHUNK_X;
        int lz = z - ncz * CHUNK_Z;
        return IsSolidBlock(n->GetBlock(lx, y, lz));
    };

    for (int ly = 0; ly < CHUNK_H; ly++) {
        for (int lz = 0; lz < CHUNK_Z; lz++) {
            for (int lx = 0; lx < CHUNK_X; lx++) {
                if (!IsSolidBlock(c.GetBlock(lx, ly, lz))) continue;
                int wx = originX + lx;
                int wz = originZ + lz;
                float x0 = (float)wx, y0 = (float)ly, z0 = (float)wz;
                float x1 = x0 + 1.0f, y1 = y0 + 1.0f, z1 = z0 + 1.0f;

                // +Y (top)
                if (!solidAt(wx, ly + 1, wz)) {
                    int b = (int)verts.size();
                    verts.push_back({ x0, y1, z0 });
                    verts.push_back({ x1, y1, z0 });
                    verts.push_back({ x1, y1, z1 });
                    verts.push_back({ x0, y1, z1 });
                    tris.insert(tris.end(), { b, b + 2, b + 1, b, b + 3, b + 2 });
                }
                // -Y (bottom) — only if exposed (rare, e.g. overhangs/caves)
                if (!solidAt(wx, ly - 1, wz)) {
                    int b = (int)verts.size();
                    verts.push_back({ x0, y0, z0 });
                    verts.push_back({ x1, y0, z0 });
                    verts.push_back({ x1, y0, z1 });
                    verts.push_back({ x0, y0, z1 });
                    tris.insert(tris.end(), { b, b + 1, b + 2, b, b + 2, b + 3 });
                }
                // +X
                if (!solidAt(wx + 1, ly, wz)) {
                    int b = (int)verts.size();
                    verts.push_back({ x1, y0, z0 });
                    verts.push_back({ x1, y0, z1 });
                    verts.push_back({ x1, y1, z1 });
                    verts.push_back({ x1, y1, z0 });
                    tris.insert(tris.end(), { b, b + 2, b + 1, b, b + 3, b + 2 });
                }
                // -X
                if (!solidAt(wx - 1, ly, wz)) {
                    int b = (int)verts.size();
                    verts.push_back({ x0, y0, z0 });
                    verts.push_back({ x0, y1, z0 });
                    verts.push_back({ x0, y1, z1 });
                    verts.push_back({ x0, y0, z1 });
                    tris.insert(tris.end(), { b, b + 1, b + 2, b, b + 2, b + 3 });
                }
                // +Z
                if (!solidAt(wx, ly, wz + 1)) {
                    int b = (int)verts.size();
                    verts.push_back({ x0, y0, z1 });
                    verts.push_back({ x1, y0, z1 });
                    verts.push_back({ x1, y1, z1 });
                    verts.push_back({ x0, y1, z1 });
                    tris.insert(tris.end(), { b, b + 1, b + 2, b, b + 2, b + 3 });
                }
                // -Z
                if (!solidAt(wx, ly, wz - 1)) {
                    int b = (int)verts.size();
                    verts.push_back({ x0, y0, z0 });
                    verts.push_back({ x1, y1, z0 });
                    verts.push_back({ x1, y0, z0 });
                    verts.push_back({ x0, y1, z0 });
                    tris.insert(tris.end(), { b, b + 1, b + 2, b, b + 3, b + 1 });
                }
            }
        }
    }

    if (tris.empty()) return;   // no exposed solid faces -> no collider needed

    b3MeshDef mdef = { 0 };
    mdef.vertices = verts.data();
    mdef.vertexCount = (int)verts.size();
    mdef.indices = tris.data();
    mdef.triangleCount = (int)(tris.size() / 3);
    mdef.materialIndices = nullptr;
    mdef.weldVertices = true;
    mdef.weldTolerance = 0.001f;
    mdef.identifyEdges = true;
    b3MeshData* mesh = b3CreateMesh(&mdef, nullptr, 0);
    if (!mesh) return;

    b3BodyDef bd = b3DefaultBodyDef();
    bd.type = b3_staticBody;
    b3BodyId body = b3CreateBody(worldId, &bd);

    b3ShapeDef sd = b3DefaultShapeDef();
    // Static chunks collide with falling blocks (shape-vs-shape). The PLAYER bit
    // in the mask only makes the chunk visible to the mover query (whose category
    // is PLAYER); it does not enable shape-vs-shape collision with the player body
    // because the player body's own mask excludes the STATIC bit.
    sd.filter.categoryBits = kCatStatic;
    sd.filter.maskBits = kCatDynamic | kCatPlayer;
    b3CreateMeshShape(body, &sd, mesh, b3Vec3_one);

    ChunkCollider cc;
    cc.body = body;
    cc.mesh = mesh;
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
    // Keep blocks awake so they always respond to player pushes (a sleeping block
    // would otherwise ignore SetLinearVelocity) and always collide with the player.
    bd.enableSleep = false;
    b3BodyId body = b3CreateBody(worldId, &bd);

    b3BoxHull cube = b3MakeCubeHull(0.5f);
    b3ShapeDef sd = b3DefaultShapeDef();
    sd.density = 1.0f;
    sd.baseMaterial.friction = 0.6f;
    // Falling blocks collide with static chunks, each other, and the player body.
    sd.filter.categoryBits = kCatDynamic;
    sd.filter.maskBits = kCatStatic | kCatDynamic | kCatPlayer;
    b3CreateHullShape(body, &sd, &cube.base);
    return body;
}

void PhysicsWorld::SpawnFallingBlock(int x, int y, int z, uint8_t blockId) {
    FallingVoxel v{ x, y, z, blockId };
    SpawnFallingCluster(std::vector<FallingVoxel>{ v });
}

void PhysicsWorld::SpawnFallingCluster(const std::vector<FallingVoxel>& voxels) {
    if (!initialized || voxels.empty()) return;

    // First voxel becomes the anchor body; every subsequent voxel is welded to it
    // so the whole component moves and lands as a single rigid piece.
    const FallingVoxel& anchor = voxels[0];
    b3BodyId anchorBody = CreateDynamicCube(anchor.x + 0.5f, anchor.y + 0.5f, anchor.z + 0.5f);

    DynamicBlock db;
    db.body = anchorBody;
    db.blockId = anchor.blockId;
    dynamics.push_back(db);

    for (size_t i = 1; i < voxels.size(); i++) {
        const FallingVoxel& v = voxels[i];
        b3BodyId body = CreateDynamicCube(v.x + 0.5f, v.y + 0.5f, v.z + 0.5f);

        // Offset from the anchor center to this block's center, in whole blocks.
        float dx = (float)(v.x - anchor.x);
        float dy = (float)(v.y - anchor.y);
        float dz = (float)(v.z - anchor.z);

        b3WeldJointDef wd = b3DefaultWeldJointDef();
        wd.base.bodyIdA = anchorBody;
        wd.base.bodyIdB = body;
        // Both bodies are rotation-locked and axis-aligned, so we can weld at the
        // shared center between the two blocks (halfway along the offset) for a
        // fully rigid connection regardless of how far apart they are.
        wd.base.localFrameA = b3Transform_identity;
        wd.base.localFrameA.p = b3Vec3{ dx * 0.5f, dy * 0.5f, dz * 0.5f };
        wd.base.localFrameB = b3Transform_identity;
        wd.base.localFrameB.p = b3Vec3{ -dx * 0.5f, -dy * 0.5f, -dz * 0.5f };
        wd.base.constraintHertz = 240.0f;
        b3CreateWeldJoint(worldId, &wd);

        DynamicBlock d;
        d.body = body;
        d.blockId = v.blockId;
        dynamics.push_back(d);
    }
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

int PhysicsWorld::SpawnGrenade(const b3Vec3& pos, const b3Vec3& vel) {
    if (!initialized) return -1;

    b3BodyId body = CreateDynamicCube(pos.x, pos.y, pos.z);

    // A grenade is a projectile, not a falling voxel: allow it to tumble and
    // bounce. CreateDynamicCube locks rotation for voxel debris; unlock it here.
    b3MotionLocks locks = { false, false, false, false, false, false };
    b3Body_SetMotionLocks(body, locks);

    // Give the grenade's shape some restitution so it bounces off terrain.
    b3ShapeId shapes[1];
    if (b3Body_GetShapes(body, shapes, 1) > 0)
        b3Shape_SetRestitution(shapes[0], 0.55f);

    b3Body_SetLinearVelocity(body, vel);
    b3Body_SetAngularVelocity(body, b3Vec3{ 1.5f, 4.0f, -2.0f });
    b3Body_SetAwake(body, true);

    DynamicBlock db;
    db.body = body;
    db.blockId = B_Grenade;
    dynamics.push_back(db);
    return (int)dynamics.size() - 1;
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

void PhysicsWorld::BeginHold(int index) {
    if (!initialized) return;
    if (index < 0 || index >= (int)dynamics.size()) return;
    b3BodyId body = dynamics[index].body;
    if (!b3Body_IsValid(body)) return;
    // Kinematic: gravity stops acting, and UpdateHold teleports it each frame.
    b3Body_SetType(body, b3_kinematicBody);
    b3Body_SetAwake(body, true);
    b3Body_SetLinearVelocity(body, b3Vec3_zero);
}

void PhysicsWorld::UpdateHold(int index, const b3Vec3& target, float dt) {
    if (!initialized) return;
    if (index < 0 || index >= (int)dynamics.size()) return;
    b3BodyId body = dynamics[index].body;
    if (!b3Body_IsValid(body)) return;
    if (dt <= 1e-4f) dt = 1e-4f;

    b3Vec3 cur = b3Body_GetPosition(body);
    b3Quat rot = b3Body_GetRotation(body);
    // Kinematic bodies push what they run into using their velocity, so derive
    // the velocity from the per-frame displacement; keep the block from gaining
    // absurd speed on a frame hitch.
    b3Vec3 tgt = target;
    b3Vec3 delta = b3Vec3{ tgt.x - cur.x, tgt.y - cur.y, tgt.z - cur.z };
    float dlen = sqrtf(delta.x * delta.x + delta.y * delta.y + delta.z * delta.z);
    float maxStep = 24.0f * dt;
    if (dlen > maxStep) {
        float s = maxStep / dlen;
        delta.x *= s; delta.y *= s; delta.z *= s;
        tgt = b3Vec3{ cur.x + delta.x, cur.y + delta.y, cur.z + delta.z };
    }
    b3Body_SetTransform(body, b3Pos{ tgt.x, tgt.y, tgt.z }, rot);
    b3Body_SetLinearVelocity(body, b3Vec3{ delta.x / dt, delta.y / dt, delta.z / dt });
    b3Body_SetAwake(body, true);
}

void PhysicsWorld::EndHold(int index, const b3Vec3& launchVel) {
    if (!initialized) return;
    if (index < 0 || index >= (int)dynamics.size()) return;
    b3BodyId body = dynamics[index].body;
    if (!b3Body_IsValid(body)) return;

    // Restore dynamic so gravity takes over again.
    b3Body_SetType(body, b3_dynamicBody);
    b3Body_SetLinearVelocity(body, launchVel);

    float speed = sqrtf(launchVel.x * launchVel.x + launchVel.y * launchVel.y + launchVel.z * launchVel.z);
    if (speed > 1.0f) {
        // Launched: unlock rotation and give the block a tumbling spin (angular
        // momentum) so it flips end-over-end as it flies, like a thrown object.
        b3MotionLocks locks = { false, false, false, false, false, false };
        b3Body_SetMotionLocks(body, locks);
        // Spin axis leans off the launch direction so the tumble looks natural
        // rather than a pure barrel roll; magnitude scales with launch speed.
        float mag = speed * 3.0f;
        b3Vec3 axis = { launchVel.y - launchVel.z, launchVel.z - launchVel.x, launchVel.x - launchVel.y };
        float alen = sqrtf(axis.x * axis.x + axis.y * axis.y + axis.z * axis.z);
        if (alen < 1e-3f) axis = b3Vec3{ 1.0f, 0.0f, 0.0f };
        else { axis.x /= alen; axis.y /= alen; axis.z /= alen; }
        b3Body_SetAngularVelocity(body, b3Vec3{ axis.x * mag, axis.y * mag, axis.z * mag });
    } else {
        // Gently released: unlock rotation too, so if the block's center of
        // mass overhangs its support it topples off the edge and falls (instead
        // of unrealistically sticking while mostly unsupported). No initial spin,
        // so gravity takes over naturally.
        b3MotionLocks locks = { false, false, false, false, false, false };
        b3Body_SetMotionLocks(body, locks);
        b3Body_SetAngularVelocity(body, b3Vec3_zero);
    }
    b3Body_SetAwake(body, true);
}

void PhysicsWorld::LaunchDynamic(int index, const b3Vec3& vel) {
    if (!initialized) return;
    if (index < 0 || index >= (int)dynamics.size()) return;
    b3BodyId body = dynamics[index].body;
    if (!b3Body_IsValid(body)) return;

    b3Body_SetType(body, b3_dynamicBody);
    b3Body_SetLinearVelocity(body, vel);

    float speed = sqrtf(vel.x * vel.x + vel.y * vel.y + vel.z * vel.z);
    if (speed > 1.0f) {
        // Fast launch: unlock rotation and add a tumbling spin, matching the
        // held-block "shoot" behavior in EndHold.
        b3MotionLocks locks = { false, false, false, false, false, false };
        b3Body_SetMotionLocks(body, locks);
        float mag = speed * 3.0f;
        b3Vec3 axis = { vel.y - vel.z, vel.z - vel.x, vel.x - vel.y };
        float alen = sqrtf(axis.x * axis.x + axis.y * axis.y + axis.z * axis.z);
        if (alen < 1e-3f) axis = b3Vec3{ 1.0f, 0.0f, 0.0f };
        else { axis.x /= alen; axis.y /= alen; axis.z /= alen; }
        b3Body_SetAngularVelocity(body, b3Vec3{ axis.x * mag, axis.y * mag, axis.z * mag });
    } else {
        b3MotionLocks locks = { false, false, false, false, false, false };
        b3Body_SetMotionLocks(body, locks);
        b3Body_SetAngularVelocity(body, b3Vec3_zero);
    }
    b3Body_SetAwake(body, true);
}

void PhysicsWorld::GatherDynamicBlocks(std::vector<DynamicBlockRender>& out) const {
    out.clear();
    out.reserve(dynamics.size());
    for (const auto& d : dynamics) {
        b3Vec3 p = b3Body_GetPosition(d.body);
        b3Quat q = b3Body_GetRotation(d.body);
        DynamicBlockRender r;
        r.blockId = d.blockId;
        r.x = p.x;
        r.y = p.y;
        r.z = p.z;
        r.qx = q.v.x;
        r.qy = q.v.y;
        r.qz = q.v.z;
        r.qw = q.s;
        out.push_back(r);
    }
}

void PhysicsWorld::EnsurePlayerBody(float radius, float height, const b3Vec3& position) {
    if (!initialized) return;
    if (b3Body_IsValid(playerBody)) return;

    b3BodyDef bd = b3DefaultBodyDef();
    bd.type = b3_kinematicBody;
    bd.position = b3Pos{ position.x, position.y, position.z };
    bd.motionLocks.angularX = true;
    bd.motionLocks.angularY = true;
    bd.motionLocks.angularZ = true;
    bd.enableSleep = false;              // always awake: the body is teleported each frame
    bd.enableContactRecycling = false;   // avoid ghost collisions on the character
    playerBody = b3CreateBody(worldId, &bd);

    // Capsule matches the mover in Player::Update: bottom hemisphere at `radius`
    // above the feet, top at (height - radius), radius = width / 2.
    b3Capsule cap;
    cap.radius = radius;
    cap.center1 = b3Vec3{ 0.0f, radius, 0.0f };
    cap.center2 = b3Vec3{ 0.0f, height - radius, 0.0f };

    b3ShapeDef sd = b3DefaultShapeDef();
    // Only collide with dynamic blocks; static collision is handled by the mover.
    sd.filter.categoryBits = kCatPlayer;
    sd.filter.maskBits = kCatDynamic;
    b3CreateCapsuleShape(playerBody, &sd, &cap);
}

void PhysicsWorld::UpdatePlayerBody(const b3Vec3& position, const b3Vec3& velocity) {
    if (!b3Body_IsValid(playerBody)) return;
    b3Body_SetTransform(playerBody, b3Pos{ position.x, position.y, position.z }, b3Quat_identity);
    b3Body_SetLinearVelocity(playerBody, velocity);
}
