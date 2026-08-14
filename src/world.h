#pragma once
#include "common.h"
#include "chunk.h"

class PhysicsWorld;

class World {
public:
    int renderDistance = 6; // chunk radius

    // Optional physics backend (Box3D). When set, solid voxels are baked into
    // static collision and unsupported blocks become dynamic rigid bodies.
    PhysicsWorld* physics = nullptr;

    // Per-frame streaming counters, refreshed at the start of Update().
    int statChunksGeneratedThisFrame = 0;
    int statMeshesBuiltThisFrame = 0;

    std::unordered_map<uint64_t, std::unique_ptr<Chunk>> chunks;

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

    void GenerateChunk(int cx, int cz);
    void BuildChunkMesh(Chunk& c);
    bool NeighborsReady(int cx, int cz);

    void BuildInitial(int pcx, int pcz);   // synchronous full build
    void Update(int pcx, int pcz);         // incremental

    // After a block was placed/broken at (x,y,z), make any blocks that lost
    // support (sand/gravel, or floating blocks) fall as dynamic rigid bodies.
    void AfterBlockEdit(int x, int y, int z);

    int HeightAt(int x, int z);
    void FindSpawn(float& x, float& y, float& z);

private:
    void GenerateColumn(int x, int z, Chunk& c);
    void BuildTree(Chunk& c, int lx, int trunkBaseY, int lz);
};
