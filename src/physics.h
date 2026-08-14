#pragma once
#include "common.h"
#include <box3d/box3d.h>
#include <vector>
#include <unordered_map>

// Forward declarations (definitions live in chunk.h / world.h to avoid pulling
// box3d's headers into those translation units).
class Chunk;

// A rigid body that was spawned from a voxel that lost its support. It stays a
// permanent dynamic body (it never re-bakes back into the voxel grid), carrying
// its block id only for texturing.
struct DynamicBlock {
    b3BodyId body = b3_nullBodyId;
    uint8_t blockId = 0;
};

// CPU-side snapshot of a dynamic block, gathered once per frame for rendering.
struct DynamicBlockRender {
    uint8_t blockId = 0;
    float x = 0.0f, y = 0.0f, z = 0.0f;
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

    // (Re)bake a chunk's solid voxels into a static baked-compound body.
    void SyncChunk(Chunk& c);

    // Turn one voxel into a permanent dynamic cube. The caller is responsible
    // for having removed the block from the voxel grid already.
    void SpawnFallingBlock(int x, int y, int z, uint8_t blockId);

    // Spawn a dynamic cube glued (weld-jointed) to the face (nx,ny,nz) of the
    // dynamic block at `targetIndex`, placing it one block away on the air side.
    void SpawnGluedBlock(int targetIndex, uint8_t blockId, int nx, int ny, int nz);

    const std::vector<DynamicBlock>& Dynamics() const { return dynamics; }
    void GatherDynamicBlocks(std::vector<DynamicBlockRender>& out) const;

    // Raycast against the dynamic (falling) blocks only. Returns the closest
    // body hit within maxDist (index == -1 if none), including the hit face
    // normal so the caller can place a glued block on the clicked face.
    DynamicBlockHit RaycastDynamic(const b3Vec3& origin, const b3Vec3& dir, float maxDist) const;

    // Destroy the dynamic block at index (removes its body and rendering entry).
    void DestroyDynamic(int index);

    b3WorldId GetWorldId() const { return worldId; }

private:
    // Create a rotation-locked dynamic unit cube centered at (cx, cy, cz).
    b3BodyId CreateDynamicCube(float cx, float cy, float cz);

    struct ChunkCollider {
        b3BodyId body = b3_nullBodyId;
        b3CompoundData* compound = nullptr;
    };

    b3WorldId worldId = b3_nullWorldId;
    bool initialized = false;
    float accumulator = 0.0f;

    // Static chunk colliders, keyed by the same key as World::Key(cx, cz).
    std::unordered_map<uint64_t, ChunkCollider> colliders;

    // Permanent dynamic bodies (falling blocks).
    std::vector<DynamicBlock> dynamics;
};
