#pragma once
#include "common.h"
#include "math3d.h"
#include <unordered_map>

class World;
class Player;
class PhysicsWorld;

// Portal colors. Matches the classic Portal pair: blue links to orange and
// orange links to blue.
enum PortalColor : int {
    PC_Blue = 0,
    PC_Orange = 1,
    PC_Count = 2
};

// A portal is a FREE-STANDING entity, not a property of any voxel. It has its
// own position, orientation and size in world space, independent of the block
// grid. This is what lets it be a clean upright ellipse that the player and
// falling blocks pass through:
//
//   - `center` : world position of the portal plane's center.
//   - `n`      : unit normal pointing OUT of the opening (the approachable side).
//   - `u`, `v` : orthonormal in-plane axes (u = long axis, v = short axis).
//   - `rU`,`rV`: elliptical half-axes along u and v.
//
// Transport maps across the plane: an object crossing the plane (front -> back)
// through the ellipse is re-seated just outside the paired portal, and its
// velocity is re-expressed in that portal's frame so momentum is preserved.
struct Portal {
    bool active = false;
    float3 center;
    float3 n;
    float3 u, v;
    float rU = 0.0f, rV = 0.0f;
};

class PortalSystem {
public:
    // Place `color` at `center` (world) facing `normal` (unit, out of the opening).
    // Returns true. No voxel is consulted -- the portal is a free-floating entity.
    bool Place(int color, const float3& center, const float3& normal);

    void Clear(int color);
    void ClearAll();

    bool Active(int color) const { return portals[color].active; }
    const Portal& Get(int color) const { return portals[color]; }

    // Teleport the player / falling blocks when they cross a portal's plane.
    void UpdatePlayer(Player& player);
    void UpdateDynamics(PhysicsWorld& phys);

private:
    // Map a world vector through src -> dst (rotation only).
    static float3 TransformDir(const Portal& src, const Portal& dst, const float3& v);
    // Map a world point through src -> dst.
    static float3 TransformPos(const Portal& src, const Portal& dst, const float3& p);

    // If `prev` -> `cur` crossed `portal`'s plane within its ellipse, set `out`
    // and return true.
    static bool Crossing(const Portal& portal, const float3& prev, const float3& cur, const Portal*& out);

    Portal portals[PC_Count];

    bool havePrevPlayer = false;
    float3 prevPlayerFeet;
    float3 prevPlayerCenter;
    float3 prevPlayerHead;

    // Previous frame's dynamic-block centers (keyed by stored body id) for
    // robust plane-crossing detection.
    std::unordered_map<uint64_t, float3> prevDynCenter;
};
