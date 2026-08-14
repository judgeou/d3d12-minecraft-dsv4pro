#include "portal.h"
#include "player.h"
#include "physics.h"

// Trigger band depth: how far IN FRONT of the portal plane (on the approachable
// side) an object's representative point must get to count as "entering" the
// portal. This must exceed the largest half-thickness of the objects a portal
// carries (falling blocks are 0.5 half-size; the player capsule is 0.3), so the
// object trips the portal before the wall behind it stops its center short of
// the plane. This lets the portal plane sit flush against the wall.
static constexpr float kBand = 0.65f;

// Pick the in-plane axes for the portal from its unit normal. `u` is the long
// axis (world up for wall portals, so the ellipse stands upright).
static void AxesForNormal(const float3& n, float3& u, float3& v) {
    if (n.x != 0.0f)      { u = { 0, 1, 0 }; v = { 0, 0, 1 }; }
    else if (n.z != 0.0f) { u = { 0, 1, 0 }; v = { 1, 0, 0 }; }
    else                  { u = { 1, 0, 0 }; v = { 0, 0, 1 }; }
}

bool PortalSystem::Place(int color, const float3& center, const float3& normal) {
    if (color < 0 || color >= PC_Count) return false;
    float nlen = sqrtf(Dot(normal, normal));
    if (nlen < 1e-6f) return false;

    Portal& P = portals[color];
    P.active = true;
    P.center = center;
    P.n = normal / nlen;
    AxesForNormal(P.n, P.u, P.v);

    // Elliptical half-axes. Wall portals (horizontal normal) are upright ovals;
    // floor/ceiling portals (vertical normal) are near-circles.
    if (P.n.y == 0.0f) { P.rU = 0.90f; P.rV = 0.45f; }
    else               { P.rU = 0.60f; P.rV = 0.60f; }
    return true;
}

void PortalSystem::Clear(int color) {
    if (color < 0 || color >= PC_Count) return;
    portals[color].active = false;
}

void PortalSystem::ClearAll() {
    for (int c = 0; c < PC_Count; c++) portals[c].active = false;
    havePrevPlayer = false;
    prevDynCenter.clear();
}

float3 PortalSystem::TransformDir(const Portal& src, const Portal& dst, const float3& v) {
    // Re-point the velocity out of the exit portal: direction becomes the exit's
    // outward normal (+dst.n, away from its wall), magnitude is preserved. Same
    // rule for the player and falling blocks, so both travel away from the exit
    // instead of back into it.
    (void)src;
    float spd = sqrtf(v.x * v.x + v.y * v.y + v.z * v.z);
    return { dst.n.x * spd, dst.n.y * spd, dst.n.z * spd };
}

float3 PortalSystem::TransformPos(const Portal& src, const Portal& dst, const float3& p) {
    // Re-orient the position across the portals, keeping the object on the SAME
    // (approachable/air) side of both openings: a point offset from the source
    // opening on its front side re-appears offset the same way on the destination
    // opening's front side. This is what keeps a player walking INTO a floor
    // portal from being dropped UNDER the paired floor. Velocity is not reoriented
    // (see TransformDir).
    float3 d = p - src.center;
    float3 local = { Dot(d, src.u), Dot(d, src.v), Dot(d, src.n) };
    // Re-appear on the exit's approachable side at the SAME relative depth the
    // object had on the source side (local.z), mirroring how the original Portal
    // places you essentially at the exit plane. No extra offset: re-triggering is
    // prevented by the cooldown window, not by shoving the object forward.
    return dst.center + dst.u * local.x + dst.v * local.y + dst.n * local.z;
}

bool PortalSystem::Crossing(const Portal& P, const float3& prev, const float3& cur,
                            const Portal*& out) {
    float t0 = Dot(prev - P.center, P.n);
    float t1 = Dot(cur - P.center, P.n);
    // Entered the trigger band (from outside, still on the approachable side).
    // This fires when the object's representative point gets within kBand of the
    // plane, i.e. BEFORE the wall behind it stops it, so the portal can sit flush
    // against the wall and still carry 0.5-thick blocks.
    if (!(t0 > kBand && t1 <= kBand && t1 >= 0.0f)) return false;

    // The representative point must be within the elliptical opening.
    float3 d = cur - P.center;
    // Project onto the plane (the in-plane offset is what matters).
    float3 proj = d - P.n * Dot(d, P.n);
    float du = Dot(proj, P.u), dv = Dot(proj, P.v);
    float e = (du * du) / (P.rU * P.rU) + (dv * dv) / (P.rV * P.rV);
    if (e > 1.0f) return false;

    out = &P;
    return true;
}

void PortalSystem::UpdatePlayer(Player& player) {
    float3 feet   = { player.pos.x, player.pos.y, player.pos.z };
    float3 center = { player.pos.x, player.pos.y + player.height * 0.5f, player.pos.z };
    float3 head   = { player.pos.x, player.pos.y + player.height, player.pos.z };

    // --- Portal re-entry cooldown ---
    // Right after a teleport the player lands near the exit doorway and his
    // capsule straddles that portal's plane; without a cooldown every frame
    // would look like another crossing and he'd jitter back and forth. During
    // the cooldown we keep the previous-pose tracking current but skip the
    // crossing test entirely.
    if (player.portalCooldown > 0) {
        player.portalCooldown--;
        prevPlayerFeet = feet;
        prevPlayerCenter = center;
        prevPlayerHead = head;
        havePrevPlayer = true;
        return;
    }

    if (havePrevPlayer) {
        const Portal* src = nullptr;
        if (Crossing(portals[PC_Blue],  prevPlayerFeet,   feet,   src) ||
            Crossing(portals[PC_Orange], prevPlayerFeet,  feet,   src) ||
            Crossing(portals[PC_Blue],  prevPlayerCenter, center, src) ||
            Crossing(portals[PC_Orange], prevPlayerCenter, center, src) ||
            Crossing(portals[PC_Blue],  prevPlayerHead,   head,   src) ||
            Crossing(portals[PC_Orange], prevPlayerHead,   head,   src)) {
            int dstColor = (src == &portals[PC_Blue]) ? PC_Orange : PC_Blue;
            Portal& dst = portals[dstColor];
            if (dst.active) {
                float3 newCenter = TransformPos(*src, dst, center);
                player.pos = { newCenter.x, newCenter.y - player.height * 0.5f, newCenter.z };

                // Turn the player to face out of the exit portal (its outward
                // normal +dst.n, away from the wall it sits on), and point the
                // velocity the same way so forward motion leaves the doorway.
                player.pitch = asinf(dst.n.y);
                player.yaw = atan2f(dst.n.x, dst.n.z);
                player.vel = TransformDir(*src, dst, player.vel);

                // Lock horizontal steering so the exit impulse carries the player
                // out, and set a cooldown so he cannot re-trigger immediately.
                player.portalLock = 10;
                player.portalCooldown = 15;
                havePrevPlayer = false;
                return;
            }
        }
    }

    prevPlayerFeet = feet;
    prevPlayerCenter = center;
    prevPlayerHead = head;
    havePrevPlayer = true;
}

void PortalSystem::UpdateDynamics(PhysicsWorld& phys) {
    if (!portals[PC_Blue].active || !portals[PC_Orange].active) {
        prevDynCenter.clear();
        return;
    }

    const auto& dyns = phys.Dynamics();
    struct Pending { int index; int srcColor; float3 center; float3 vel; };
    std::vector<Pending> pending;

    for (int i = 0; i < (int)dyns.size(); i++) {
        uint64_t key = b3StoreBodyId(dyns[i].body);
        b3Vec3 p = b3Body_GetPosition(dyns[i].body);
        float3 cur = { p.x, p.y, p.z };

        auto it = prevDynCenter.find(key);
        if (it != prevDynCenter.end()) {
            const Portal* src = nullptr;
            if (Crossing(portals[PC_Blue], it->second, cur, src) ||
                Crossing(portals[PC_Orange], it->second, cur, src)) {
                b3Vec3 v = b3Body_GetLinearVelocity(dyns[i].body);
                pending.push_back({ i, (src == &portals[PC_Blue]) ? PC_Blue : PC_Orange,
                                    cur, { v.x, v.y, v.z } });
            }
        }
        prevDynCenter[key] = cur;
    }

    for (const Pending& pen : pending) {
        if (pen.index >= (int)dyns.size()) continue;
        int dstColor = (pen.srcColor == PC_Blue) ? PC_Orange : PC_Blue;
        if (!portals[dstColor].active) continue;
        const Portal& src = portals[pen.srcColor];
        const Portal& dst = portals[dstColor];

        float3 newCenter = TransformPos(src, dst, pen.center);
        float3 newVel = TransformDir(src, dst, pen.vel);

        b3BodyId body = dyns[pen.index].body;
        b3Body_SetTransform(body, b3Pos{ newCenter.x, newCenter.y, newCenter.z },
                            b3Body_GetRotation(body));
        b3Body_SetLinearVelocity(body, b3Vec3{ newVel.x, newVel.y, newVel.z });
        b3Body_SetAwake(body, true);
        prevDynCenter[b3StoreBodyId(body)] = newCenter;
    }
}
