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

    const std::vector<DynamicBlock>& Dynamics() const { return dynamics; }
    void GatherDynamicBlocks(std::vector<DynamicBlockRender>& out) const;

    b3WorldId GetWorldId() const { return worldId; }

private:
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
