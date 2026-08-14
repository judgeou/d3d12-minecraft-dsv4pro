#include "player.h"
#include "physics.h"
#include <cfloat>

// ---------------------------------------------------------------------------
// Vector conversion helpers
// ---------------------------------------------------------------------------
static b3Vec3 ToB3(const float3& v) { return b3Vec3{ v.x, v.y, v.z }; }
static float3 FromB3(const b3Vec3& v) { return float3{ v.x, v.y, v.z }; }

float3 Player::Forward() const {
    float cy = cosf(yaw), sy = sinf(yaw);
    float cp = cosf(pitch), sp = sinf(pitch);
    return { cp * sy, sp, cp * cy };
}

void Player::Update(float dt, const InputState& in) {
    if (dt > 0.05f) dt = 0.05f;
    PhysicsWorld* phys = world ? world->physics : nullptr;
    if (!phys) return;

    float3 fwd = Forward();
    float3 fwdH = Normalize({ fwd.x, 0.0f, fwd.z });
    float3 rightH = Normalize(Cross({ 0, 1, 0 }, fwdH));

    float3 wish = { 0, 0, 0 };
    if (in.w) wish += fwdH;
    if (in.s) wish -= fwdH;
    if (in.d) wish += rightH;
    if (in.a) wish -= rightH;
    if (Dot(wish, wish) > 0.0f) wish = Normalize(wish);

    bool inWater =
        world->GetBlock((int)floorf(pos.x), (int)floorf(pos.y + 0.3f), (int)floorf(pos.z)) == B_Water ||
        world->GetBlock((int)floorf(pos.x), (int)floorf(pos.y + eyeHeight * 0.5f), (int)floorf(pos.z)) == B_Water;

    float speed = flying ? 12.0f : (in.ctrl ? 5.6f : 4.3f);
    if (inWater) speed *= 0.6f;

    float3 target = wish * speed;
    float k = Clamp(dt * 12.0f, 0.0f, 1.0f);
    // While the portal exit velocity is "locked" (just teleported), keep the
    // horizontal velocity instead of steering it back toward the input, so the
    // player coasts out of the doorway rather than bouncing straight back in.
    if (portalLock > 0) {
        portalLock--;
        // Leave vel.x/vel.z untouched so the exit impulse carries through.
    } else {
        vel.x += (target.x - vel.x) * k;
        vel.z += (target.z - vel.z) * k;
    }

    if (flying) {
        vel.y += (target.y - vel.y) * k;
        if (in.space) vel.y = speed;
        if (in.shift) vel.y = -speed;
    } else if (inWater) {
        vel.y += -10.0f * dt;
        vel.y *= (1.0f - Clamp(dt * 6.0f, 0.0f, 1.0f));
        vel.y = Clamp(vel.y, -4.0f, 4.0f);
        if (in.space) vel.y = 3.5f;
    } else {
        vel.y += -28.0f * dt;
        vel.y = std::max(vel.y, -60.0f);
        if (in.space && onGround) vel.y = 8.4f;
    }

    // --- Box3D character mover (capsule) ---
    const float radius = width * 0.5f;

    // Give the player a kinematic capsule so dynamic (falling) blocks collide
    // with it. Created lazily on the first update.
    phys->EnsurePlayerBody(radius, height, ToB3(pos));

    b3Capsule cap;
    cap.radius = radius;
    cap.center1 = b3Vec3{ pos.x, pos.y + radius, pos.z };
    cap.center2 = b3Vec3{ pos.x, pos.y + height - radius, pos.z };

    // Keep the pre-clip horizontal velocity so the kinematic body can push a
    // dynamic block even when the mover stops the player against it.
    b3Vec3 pushVel = ToB3(vel);

    b3Vec3 translation = b3Vec3{ vel.x * dt, vel.y * dt, vel.z * dt };
    b3QueryFilter qf = b3DefaultQueryFilter();
    qf.categoryBits = kCatPlayer;
    qf.maskBits = kCatStatic | kCatDynamic;

    // 1. Swept cast: how far can the capsule actually travel?
    float fraction = b3World_CastMover(phys->GetWorldId(), b3Pos_zero, &cap, translation, qf, nullptr, nullptr);
    b3Vec3 safeDelta = b3Vec3{ fraction * translation.x, fraction * translation.y, fraction * translation.z };
    cap.center1.x += safeDelta.x; cap.center1.y += safeDelta.y; cap.center1.z += safeDelta.z;
    cap.center2.x += safeDelta.x; cap.center2.y += safeDelta.y; cap.center2.z += safeDelta.z;

    // 2. Gather contact planes (and the shape that produced each one, so we can
    //    identify dynamic blocks the player is pushing against).
    struct PlaneCtx {
        b3CollisionPlane planes[16];
        b3ShapeId shapes[16];
        int count = 0;
    };
    PlaneCtx ctx;
    auto planeCallback = [](b3ShapeId shapeId, const b3PlaneResult* plane, int planeCount, void* context) -> bool {
        PlaneCtx* c = (PlaneCtx*)context;
        for (int i = 0; i < planeCount && c->count < 16; i++) {
            b3CollisionPlane cp;
            cp.plane = plane[i].plane;
            cp.pushLimit = FLT_MAX;
            cp.push = 0.0f;
            cp.clipVelocity = true;
            c->shapes[c->count] = shapeId;
            c->planes[c->count] = cp;
            c->count++;
        }
        return c->count < 16;
    };
    b3World_CollideMover(phys->GetWorldId(), b3Pos_zero, &cap, qf, planeCallback, &ctx);

    // 3. Resolve overlap against the gathered planes.
    b3PlaneSolverResult solve = b3SolvePlanes(b3Vec3_zero, ctx.planes, ctx.count);
    cap.center1.x += solve.delta.x; cap.center1.y += solve.delta.y; cap.center1.z += solve.delta.z;
    cap.center2.x += solve.delta.x; cap.center2.y += solve.delta.y; cap.center2.z += solve.delta.z;

    pos = float3{ cap.center1.x, cap.center1.y - radius, cap.center1.z };

    // 4. Determine ground contact and clip velocity.
    onGround = false;
    for (int i = 0; i < ctx.count; i++) {
        if (ctx.planes[i].plane.normal.y > 0.5f) onGround = true;
    }
    b3Vec3 clipped = b3ClipVector(ToB3(vel), ctx.planes, ctx.count);
    vel = FromB3(clipped);

    // Push dynamic blocks the player is walking into. The kinematic capsule body
    // stops falling blocks from passing through the player, but it does not exert
    // a reaction force on dynamic bodies, so we drive that reaction explicitly:
    // when the mover is pressed against the side of a falling block, give the
    // block horizontal velocity in the direction the player is moving.
    float pushX = pushVel.x, pushZ = pushVel.z;
    float pushSpeed = sqrtf(pushX * pushX + pushZ * pushZ);
    if (pushSpeed > 0.5f) {
        float dirX = pushX / pushSpeed, dirZ = pushZ / pushSpeed;
        const auto& dyns = phys->Dynamics();
        for (int i = 0; i < ctx.count; i++) {
            if (!b3Shape_IsValid(ctx.shapes[i])) continue;
            b3BodyId b = b3Shape_GetBody(ctx.shapes[i]);
            if (!b3Body_IsValid(b)) continue;
            bool isDynBlock = false;
            for (const auto& db : dyns) {
                if (B3_ID_EQUALS(db.body, b)) { isDynBlock = true; break; }
            }
            if (!isDynBlock) continue;
            const b3Vec3& n = ctx.planes[i].plane.normal;
            float nhl = sqrtf(n.x * n.x + n.z * n.z);
            if (nhl < 0.1f) continue;                 // top/bottom face -> standing on it
            float nx = n.x / nhl, nz = n.z / nhl;
            if (nx * dirX + nz * dirZ > -0.3f) continue; // not moving into this block
            b3Vec3 bv = b3Body_GetLinearVelocity(b);
            bv.x = dirX * pushSpeed;
            bv.z = dirZ * pushSpeed;
            b3Body_SetLinearVelocity(b, bv);
            b3Body_SetAwake(b, true);
        }
    }

    // Sync the kinematic body to the resolved pose. Vertical velocity follows the
    // post-clip value (0 when grounded, so the body never presses down on a block
    // it is standing on).
    phys->UpdatePlayerBody(ToB3(pos), b3Vec3{ 0.0f, vel.y, 0.0f });
}

HitResult Player::Raycast(float maxDist) const {
    HitResult r;
    float3 o = EyePos();
    float3 dir = Forward();

    int x = (int)floorf(o.x), y = (int)floorf(o.y), z = (int)floorf(o.z);
    int sx = dir.x > 0 ? 1 : -1;
    int sy = dir.y > 0 ? 1 : -1;
    int sz = dir.z > 0 ? 1 : -1;

    float tdx = (dir.x != 0.0f) ? fabsf(1.0f / dir.x) : 1e20f;
    float tdy = (dir.y != 0.0f) ? fabsf(1.0f / dir.y) : 1e20f;
    float tdz = (dir.z != 0.0f) ? fabsf(1.0f / dir.z) : 1e20f;

    float tMaxX = (dir.x > 0.0f) ? ((x + 1) - o.x) * tdx : (o.x - x) * tdx;
    float tMaxY = (dir.y > 0.0f) ? ((y + 1) - o.y) * tdy : (o.y - y) * tdy;
    float tMaxZ = (dir.z > 0.0f) ? ((z + 1) - o.z) * tdz : (o.z - z) * tdz;

    int nx = 0, ny = 0, nz = 0;
    float t = 0.0f;
    for (int i = 0; i < 256; i++) {
        uint8_t b = world->GetBlock(x, y, z);
        if (IsSolidBlock(b)) {
            r.hit = true;
            r.x = x; r.y = y; r.z = z;
            r.nx = nx; r.ny = ny; r.nz = nz;
            r.dist = t;
            return r;
        }
        if (tMaxX < tMaxY && tMaxX < tMaxZ) {
            x += sx; t = tMaxX; tMaxX += tdx; nx = -sx; ny = 0; nz = 0;
        } else if (tMaxY < tMaxZ) {
            y += sy; t = tMaxY; tMaxY += tdy; nx = 0; ny = -sy; nz = 0;
        } else {
            z += sz; t = tMaxZ; tMaxZ += tdz; nx = 0; ny = 0; nz = -sz;
        }
        if (t > maxDist) break;
    }
    return r;
}
