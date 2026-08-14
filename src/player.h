#pragma once
#include "common.h"
#include "math3d.h"
#include "world.h"

struct InputState {
    bool w = false, a = false, s = false, d = false;
    bool space = false, ctrl = false, shift = false;
    bool breakL = false, placeR = false;   // edge-triggered clicks this frame
    bool flyToggle = false;
    bool gravityGunToggle = false;
    float mouseDX = 0.0f, mouseDY = 0.0f;
    int hotbarDelta = 0;
};

struct HitResult {
    bool hit = false;
    int x = 0, y = 0, z = 0;       // targeted block
    int nx = 0, ny = 0, nz = 0;    // face normal (points toward the air side)
    float dist = 0.0f;             // distance along the ray to the hit face
};

class Player {
public:
    float3 pos;         // feet position
    float3 vel;
    float yaw = 0.0f;   // radians around Y
    float pitch = 0.0f;
    bool onGround = false;
    bool flying = false;

    float width = 0.6f, height = 1.8f, eyeHeight = 1.62f;

    World* world = nullptr;

    float3 EyePos() const { return { pos.x, pos.y + eyeHeight, pos.z }; }
    float3 Forward() const;

    void Update(float dt, const InputState& in);
    HitResult Raycast(float maxDist) const;

    mat4 ViewMatrix() const {
        float3 eye = EyePos();
        return LookAtLH(eye, eye + Forward(), { 0, 1, 0 });
    }
};
