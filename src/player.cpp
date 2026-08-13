#include "player.h"

float3 Player::Forward() const {
    float cy = cosf(yaw), sy = sinf(yaw);
    float cp = cosf(pitch), sp = sinf(pitch);
    return { cp * sy, sp, cp * cy };
}

bool Player::Collides(const float3& p) const {
    float hw = width * 0.5f;
    float x0 = p.x - hw, x1 = p.x + hw;
    float y0 = p.y, y1 = p.y + height;
    float z0 = p.z - hw, z1 = p.z + hw;
    int bx0 = (int)floorf(x0), bx1 = (int)floorf(x1);
    int by0 = (int)floorf(y0), by1 = (int)floorf(y1);
    int bz0 = (int)floorf(z0), bz1 = (int)floorf(z1);
    for (int by = by0; by <= by1; by++)
        for (int bz = bz0; bz <= bz1; bz++)
            for (int bx = bx0; bx <= bx1; bx++) {
                if (IsSolidBlock(world->GetBlock(bx, by, bz))) return true;
            }
    return false;
}

void Player::MoveAxis(const float3& delta) {
    // X
    float3 np = pos; np.x += delta.x;
    if (!Collides(np)) pos = np; else vel.x = 0.0f;
    // Y
    np = pos; np.y += delta.y;
    if (!Collides(np)) { pos = np; onGround = false; }
    else { if (delta.y < 0.0f) onGround = true; vel.y = 0.0f; }
    // Z
    np = pos; np.z += delta.z;
    if (!Collides(np)) pos = np; else vel.z = 0.0f;
}

void Player::Update(float dt, const InputState& in) {
    if (dt > 0.05f) dt = 0.05f;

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
    vel.x += (target.x - vel.x) * k;
    vel.z += (target.z - vel.z) * k;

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

    MoveAxis(vel * dt);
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
