#pragma once
#include "common.h"
#include "d3d12_core.h"
#include "block.h"

constexpr int CHUNK_X = 16;
constexpr int CHUNK_Z = 16;
constexpr int CHUNK_H = 128;
constexpr int SEA_LEVEL = 56;

// World mesh vertex: position (3), atlas uv (2), baked brightness (1).
struct WorldVertex {
    float x, y, z;
    float u, v;
    float bright;
    float emissive;   // baked tree-light / self-glow (0 = none)
};

// Pass indices into a chunk's index buffer.
enum MeshPass : int {
    PASS_OPAQUE = 0,
    PASS_CUTOUT = 1,
    PASS_TRANSLUCENT = 2,
    PASS_COUNT = 3
};

class Chunk {
public:
    int cx = 0, cz = 0;
    std::vector<uint8_t> blocks;   // CHUNK_X * CHUNK_H * CHUNK_Z
    bool generated = false;
    bool dirty = true;
    bool hasMesh = false;

    GpuMesh mesh;                  // one vertex buffer + one index buffer
    uint32_t indexOffset[PASS_COUNT] = { 0, 0, 0 };
    uint32_t indexCount[PASS_COUNT] = { 0, 0, 0 };

    // CPU copy of the built mesh, kept so region meshes can be assembled and
    // uploaded without re-running the mesher. cpuIndices is the concatenation
    // [opaque][cutout][translucent], matching indexOffset/indexCount.
    std::vector<WorldVertex> cpuVerts;
    std::vector<uint32_t> cpuIndices;

    // World-space AABB of the built mesh vertices (for CPU frustum culling).
    // Valid only when the mesh has at least one vertex; renderer skips chunks
    // with indexCount[pass] == 0 before consulting these bounds.
    float meshMinX = 0, meshMinY = 0, meshMinZ = 0;
    float meshMaxX = 0, meshMaxY = 0, meshMaxZ = 0;

    Chunk(int cx_, int cz_) : cx(cx_), cz(cz_) {
        blocks.assign((size_t)CHUNK_X * CHUNK_H * CHUNK_Z, B_Air);
    }

    inline uint8_t GetBlock(int lx, int ly, int lz) const {
        return blocks[((size_t)ly * CHUNK_Z + lz) * CHUNK_X + lx];
    }
    inline void SetBlock(int lx, int ly, int lz, uint8_t b) {
        blocks[((size_t)ly * CHUNK_Z + lz) * CHUNK_X + lx] = b;
    }
};
