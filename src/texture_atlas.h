#pragma once
#include "common.h"

// Procedurally generated texture atlas.
struct TextureAtlas {
    static const int TILE_PX = 16;
    static const int COLS = 16;
    static const int ROWS = 16;
    static const int WIDTH = TILE_PX * COLS;   // 256
    static const int HEIGHT = TILE_PX * ROWS;  // 256

    // Atlas image data, RGBA8, with CPU-generated mip chain.
    std::vector<uint8_t> pixels; // mip 0
    std::vector<std::vector<uint8_t>> mips;

    void Generate();

    // UV rectangle for a tile, inset by half a texel to avoid bleeding.
    void TileUV(int tile, float& u0, float& v0, float& u1, float& v1) const {
        int tx = tile % COLS;
        int ty = tile / COLS;
        u0 = (tx * TILE_PX + 0.5f) / (float)WIDTH;
        v0 = (ty * TILE_PX + 0.5f) / (float)HEIGHT;
        u1 = (tx * TILE_PX + TILE_PX - 0.5f) / (float)WIDTH;
        v1 = (ty * TILE_PX + TILE_PX - 0.5f) / (float)HEIGHT;
    }
};

// The single procedural atlas instance is generated once at startup.
extern TextureAtlas g_atlas;
