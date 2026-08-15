#pragma once
#include "common.h"
#include "chunk.h"

class PhysicsWorld;

// A fixed-size group of chunks whose meshes are merged into a single vertex
// and index buffer. Rendering one region mesh as one draw call per pass (instead
// of one per chunk) reduces draw-call count by roughly kChunkGroupSize^2 while
// still allowing coarse frustum culling on the region AABB.
struct ChunkRegion {
    int gx = 0, gz = 0;
    bool hasMesh = false;
    bool dirty = true;   // needs its merged mesh rebuilt from member chunks
    GpuMesh mesh;
    uint32_t indexOffset[PASS_COUNT] = { 0, 0, 0 };
    uint32_t indexCount[PASS_COUNT] = { 0, 0, 0 };
    float minX = 0, minY = 0, minZ = 0;
    float maxX = 0, maxY = 0, maxZ = 0;
};

class World {
public:
    int renderDistance = 6; // chunk radius
    static constexpr int kChunkGroupSize = 4; // chunks per region side

    // Optional physics backend (Box3D). When set, solid voxels are baked into
    // static collision and unsupported blocks become dynamic rigid bodies.
    PhysicsWorld* physics = nullptr;

    // Per-frame streaming counters, refreshed at the start of Update().
    int statChunksGeneratedThisFrame = 0;
    int statMeshesBuiltThisFrame = 0;

    std::unordered_map<uint64_t, std::unique_ptr<Chunk>> chunks;
    std::unordered_map<uint64_t, std::unique_ptr<ChunkRegion>> regions;

    static inline uint64_t Key(int cx, int cz) {
        return ((uint64_t)(uint32_t)cx << 32) | (uint32_t)cz;
    }

    // Compact 3D key. x/z stay well within +/-2^19 and y within 0..255, so this
    // packs losslessly into 48 bits.
    static inline uint64_t PosKey(int x, int y, int z) {
        return ((uint64_t)(x & 0xFFFFF) << 24) | ((uint64_t)(y & 0xFF) << 16) | (uint64_t)(z & 0xFFFFF);
    }

    Chunk* GetChunk(int cx, int cz);
    Chunk* GetOrCreateChunk(int cx, int cz);

    uint8_t GetBlock(int x, int y, int z);
    void SetBlock(int x, int y, int z, uint8_t b);
    // Like SetBlock, but does NOT immediately rebuild the chunk's static
    // physics collider. Used by bulk edits (explosions) so the collider is
    // rebuilt exactly once per touched chunk afterwards.
    void SetBlockNoSync(int x, int y, int z, uint8_t b);

    void GenerateChunk(int cx, int cz);
    void BuildChunkMesh(Chunk& c);
    void BuildRegionMesh(int gx, int gz);
    void BuildDirtyRegions();
    ChunkRegion* GetOrCreateRegion(int gx, int gz);
    bool NeighborsReady(int cx, int cz);

    void BuildInitial(int pcx, int pcz);          // synchronous full build
    void BuildInitial(int pcx, int pcz, int radius); // synchronous build of the given chunk radius
    void Update(int pcx, int pcz);                // incremental / streamed build

    // After a block was placed/broken at (x,y,z), make any blocks that lost
    // support (sand/gravel, or floating blocks) fall as dynamic rigid bodies.
    void AfterBlockEdit(int x, int y, int z);

    int HeightAt(int x, int z);
    void FindSpawn(float& x, float& y, float& z);

private:
    Chunk* SetBlockInternal(int x, int y, int z, uint8_t b);
    void GenerateColumn(int x, int z, Chunk& c);
    void BuildTree(Chunk& c, int lx, int trunkBaseY, int lz);
};
