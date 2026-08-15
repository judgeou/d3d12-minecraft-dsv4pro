#pragma once
#include "common.h"
#include <box3d/box3d.h>
#include <vector>
#include <unordered_map>

// Forward declarations (definitions live in chunk.h / world.h to avoid pulling
// box3d's headers into those translation units).
class Chunk;
class World;

// Collision category bits. Shape-vs-shape collision and shape-vs-query collision
// both require a two-way match, so these bits let us route interactions precisely:
//   - static voxel chunks  -> collide with dynamic blocks only (the mover query
//     handles the player's static collision, not shape-vs-shape).
//   - dynamic falling blocks -> collide with static, other blocks, and the player.
//   - player kinematic capsule -> collides with dynamic blocks only.
inline constexpr uint64_t kCatStatic  = 0x01;
inline constexpr uint64_t kCatDynamic = 0x02;
inline constexpr uint64_t kCatPlayer  = 0x04;

// A rigid body that was spawned from a voxel that lost its support. It stays a
// permanent dynamic body (it never re-bakes back into the voxel grid), carrying
// its block id only for texturing.
struct DynamicBlock {
    b3BodyId body = b3_nullBodyId;
    uint8_t blockId = 0;
};

// One integer voxel plus its id, used to hand a whole floating component to the
// physics layer so it can be spawned as one welded rigid cluster rather than a
// pile of independent bodies (which would shatter on contact with the ground).
struct FallingVoxel {
    int x, y, z;
    uint8_t blockId;
};

// CPU-side snapshot of a dynamic block, gathered once per frame for rendering.
struct DynamicBlockRender {
    uint8_t blockId = 0;
    float x = 0.0f, y = 0.0f, z = 0.0f;   // world position (cube center)
    float qx = 0.0f, qy = 0.0f, qz = 0.0f, qw = 1.0f;   // orientation (unit quaternion)
};

// Result of a ray cast against the dynamic (falling) blocks.
struct DynamicBlockHit {
    int index = -1;            // index into Dynamics(), or -1 if none
    float dist = 0.0f;         // hit distance along the (unit) ray
    int nx = 0, ny = 0, nz = 0; // unit face normal (toward the air side)
};

// Thin C++ wrapper around a Box3D world.
//
// Conventions:
//   - 1 block == 1 meter, +Y up (matches the voxel world).
//   - Fixed time step (1/60 s, 4 sub-steps) advanced with an accumulator.
//   - Static voxel chunks are baked into one baked-compound shape per chunk.
//   - Falling blocks become permanent dynamic bodies with rotation locked
//     (they only translate), so they render as axis-aligned cubes.
class PhysicsWorld {
public:
    static constexpr float kTimeStep = 1.0f / 60.0f;
    static constexpr int kSubSteps = 4;

    void Init();
    void Shutdown();
    void Step(float dt);

    // Provide access to the voxel world so SyncChunk can query neighbor blocks
    // across chunk borders when building collision faces.
    void SetWorld(World* w) { world = w; }

    // (Re)bake a chunk's solid voxels into a static collision mesh.
    void SyncChunk(Chunk& c);

    // Turn one voxel into a permanent dynamic cube. The caller is responsible
    // for having removed the block from the voxel grid already.
    void SpawnFallingBlock(int x, int y, int z, uint8_t blockId);

    // Spawn a whole floating component as ONE welded rigid cluster: the first
    // voxel becomes the anchor body and every other voxel is weld-jointed to it,
    // so the structure falls, lands, and rests as a single piece instead of
    // shattering into independent cubes.
    void SpawnFallingCluster(const std::vector<FallingVoxel>& voxels);

    // Spawn a dynamic cube glued (weld-jointed) to the face (nx,ny,nz) of the
    // dynamic block at `targetIndex`, placing it one block away on the air side.
    void SpawnGluedBlock(int targetIndex, uint8_t blockId, int nx, int ny, int nz);

    // Spawn a hand-grenade projectile at a continuous world position with an
    // initial velocity. The body is a rotation-free unit cube carrying the
    // B_Grenade block id (so it renders through the normal dynamic-block path),
    // with extra restitution so it bounces. Returns its index in Dynamics().
    int SpawnGrenade(const b3Vec3& pos, const b3Vec3& vel);

    const std::vector<DynamicBlock>& Dynamics() const { return dynamics; }
    void GatherDynamicBlocks(std::vector<DynamicBlockRender>& out) const;

    // Raycast against the dynamic (falling) blocks only. Returns the closest
    // body hit within maxDist (index == -1 if none), including the hit face
    // normal so the caller can place a glued block on the clicked face.
    DynamicBlockHit RaycastDynamic(const b3Vec3& origin, const b3Vec3& dir, float maxDist) const;

    // Destroy the dynamic block at index (removes its body and rendering entry).
    void DestroyDynamic(int index);

    // ---- Gravity gun support ----
    // Begin holding the dynamic block at `index`: switch it to kinematic so it
    // stops falling and can be teleported each frame by UpdateHold.
    void BeginHold(int index);
    // Teleport the held kinematic block toward `target` (world center) this frame.
    void UpdateHold(int index, const b3Vec3& target, float dt);
    // Stop holding: restore the dynamic type so gravity resumes. A non-zero
    // `launchVel` launches the block (gravity-gun "shoot"); a zero velocity
    // releases it gently in place.
    void EndHold(int index, const b3Vec3& launchVel);
    // Directly launch a dynamic block (gravity-gun primary fire on a body the
    // player is not currently holding). The block becomes dynamic, gets the
    // requested velocity, and tumbles if the launch is fast enough.
    void LaunchDynamic(int index, const b3Vec3& vel);

    b3WorldId GetWorldId() const { return worldId; }

    // Player kinematic capsule body. This gives the player a physical presence in
    // the world so falling (dynamic) blocks collide with it instead of passing
    // through, and so the player can push them. The mover still handles all static
    // collision; the kinematic body is filtered to collide with dynamic blocks only.
    b3BodyId GetPlayerBody() const { return playerBody; }
    void EnsurePlayerBody(float radius, float height, const b3Vec3& position);
    void UpdatePlayerBody(const b3Vec3& position, const b3Vec3& velocity);

private:
    // Create a rotation-locked dynamic unit cube centered at (cx, cy, cz).
    b3BodyId CreateDynamicCube(float cx, float cy, float cz);

    struct ChunkCollider {
        b3BodyId body = b3_nullBodyId;
        b3MeshData* mesh = nullptr;
    };

    b3WorldId worldId = b3_nullWorldId;
    World* world = nullptr;
    bool initialized = false;
    float accumulator = 0.0f;

    // Kinematic capsule representing the player (created lazily).
    b3BodyId playerBody = b3_nullBodyId;

    // Static chunk colliders, keyed by the same key as World::Key(cx, cz).
    std::unordered_map<uint64_t, ChunkCollider> colliders;

    // Permanent dynamic bodies (falling blocks).
    std::vector<DynamicBlock> dynamics;
};
