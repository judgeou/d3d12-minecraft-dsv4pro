#pragma once
#include "common.h"

// Block type enumeration. Values are the storage ids.
enum BlockId : uint8_t {
    B_Air = 0,
    B_Grass,
    B_Dirt,
    B_Stone,
    B_Cobblestone,
    B_Bedrock,
    B_Sand,
    B_Gravel,
    B_Sandstone,
    B_LogOak,
    B_LeavesOak,
    B_Planks,
    B_Water,
    B_Snow,
    B_Ice,
    B_Glass,
    B_CoalOre,
    B_IronOre,
    B_GoldOre,
    B_DiamondOre,
    B_Brick,
    B_TallGrass,
    B_FlowerRed,
    B_FlowerYellow,
    B_Mushroom,
    B_Grenade,
    B_Count
};

// Per-block static definition.
struct BlockDef {
    const char* name;
    bool solid;      // participates in collision / occludes faces
    bool transparent; // rendered in the translucent pass (water, glass, ice)
    bool cross;      // rendered as an X cross (plants) rather than a cube
    int texTop;      // texture tile index
    int texBottom;
    int texSide;
};

// Texture tile ids are assigned in texture_atlas.cpp; these constants must
// match the order in which tiles are packed there.
enum TileId {
    T_White = 0,
    T_GrassTop,
    T_GrassSide,
    T_Dirt,
    T_Stone,
    T_Cobblestone,
    T_Bedrock,
    T_Sand,
    T_Gravel,
    T_Sandstone,
    T_LogSide,
    T_LogTop,
    T_Leaves,
    T_Planks,
    T_Water,
    T_Snow,
    T_Ice,
    T_Glass,
    T_CoalOre,
    T_IronOre,
    T_GoldOre,
    T_DiamondOre,
    T_Brick,
    T_TallGrass,
    T_FlowerRed,
    T_FlowerYellow,
    T_Mushroom,
    T_Grenade,
    T_Count
};

extern const BlockDef g_blockDefs[B_Count];

inline const BlockDef& BlockDefOf(uint8_t id) { return g_blockDefs[id]; }
inline bool IsSolidBlock(uint8_t id) { return g_blockDefs[id].solid; }
inline bool IsTransparentBlock(uint8_t id) { return g_blockDefs[id].transparent; }
inline bool IsOpaqueBlock(uint8_t id) { return g_blockDefs[id].solid && !g_blockDefs[id].transparent && !g_blockDefs[id].cross; }
