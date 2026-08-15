#pragma once
#include "common.h"
#include "d3d12_core.h"
#include "renderer.h"
#include "world.h"
#include "player.h"
#include "debug_ui.h"
#include "physics.h"
#include "portal.h"

// 第一人称手持模型的全局缩放（定义在 app.cpp）。
extern float g_heldItemScale;

class App {
public:
    bool Init(HINSTANCE hInst, int nCmdShow, int width, int height,
              bool screenshotMode, const char* screenshotPath, uint32_t seed,
              float opacity, float renderScale, bool selftestMode,
              bool portalShotMode);
    int Run();
    void Shutdown();

    // Window / input hooks.
    void OnRawMouse(LONG dx, LONG dy) { mouseDX += dx; mouseDY += dy; }
    void OnWheel(short delta) { wheelDelta += delta; }
    void RequestExit() { running = false; }

private:
    void BuildScene(SceneState& sc);
    void HandleInput();
    void ComputeHeldTransform(HeldItemTransform& out, float dt, uint8_t heldBlockId);
    float3 HeldModelWorldPos(const HeldItemTransform& held) const;
    void Tick();
    void UpdateGrenades(float dt);
    void ExplodeGrenade(const b3Vec3& center);
    void SpawnExplosionParticles(const float3& center);
    int FindDynamicIndex(b3BodyId body);
    void RunScreenshot();
    void RunPortalShot();
    void RunSelfTest();
    void CaptureMouse();
    void ReleaseMouse();
    void ReclipCursor();
    void CenterCursor();
    void TogglePerfPanel();
    void ToggleSettings();
    void ToggleBorderlessFullscreen();
    void UpdateMouseCapture();
    void GatherStats(DebugStats& s, float dtMs);
    void ComputeLoadingProgress(float& progress, int& generated, int& totalGen,
                               int& meshed, int& totalMeshable);
    void RenderLoadingFrame(float dt, float progress, int generated, int totalGen,
                            int meshed, int totalMeshable);

    static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);

    HWND hwnd = nullptr;
    bool screenshotMode = false;
    bool selftestMode = false;
    bool portalShotMode = false;
    std::string screenshotPath;
    int width = 1280, height = 720;

    World world;
    Player player;
    PhysicsWorld physics;
    PortalSystem portals;
    Renderer renderer;
    DebugUI debugUI;

    InputState input;
    static constexpr int kHotbarCount = 7;
    uint8_t hotbar[kHotbarCount] = { B_Grass, B_Dirt, B_Stone, B_Planks,
                                     B_LogOak, B_LeavesOak, B_Sand };
    int hotbarSlot = 0;
    float dayTime = 0.24f;

    // Gravity gun state. `gravityGun` toggles the tool on/off (G key);
    // `grabbedIndex` is the Dynamics() index of the block being held (-1 = none).
    bool gravityGun = false;
    int grabbedIndex = -1;
    float holdDist = 2.5f;   // how far in front of the eye the block floats

    // Short-lived lightning bolt drawn between the gravity gun and the block
    // it launches with a left-click (HL2-style primary fire).
    struct GravityGunBolt {
        float3 from, to;
        float life = 0.0f, maxLife = 1.0f;
        b3BodyId body = b3_nullBodyId;   // launched body; the bolt tracks it while alive
    };
    std::vector<GravityGunBolt> gravityBolts;
    static constexpr float kGravityBoltLife = 0.22f;

    // Portal gun state. `portalGun` toggles the tool on/off (F key). While
    // active, left-click fires the blue portal and right-click fires the orange
    // portal (both attach to a targeted solid block's face).
    bool portalGun = false;

    // Grenade state. `grenadeMode` toggles the tool on/off (Q key). Thrown
    // grenades are tracked by Box3D body id (indices can shift when a dynamic
    // block is destroyed), and the timer counts down to detonation.
    struct GrenadeEnt {
        b3BodyId body = b3_nullBodyId;
        float timer = 0.0f;
    };
    struct ExplosionParticle {
        float3 pos, vel;
        float life = 0.0f, maxLife = 1.0f;
        float size = 0.1f;
        float r = 1.0f, g = 1.0f, b = 1.0f;
    };
    struct ExplosionFlash {
        float3 pos;
        float life = 0.0f, maxLife = 1.0f;
    };
    bool grenadeMode = false;
    static constexpr float kGrenadeSpeed = 26.0f;
    static constexpr float kGrenadeFuse = 2.0f;
    static constexpr float kExplosionRadius = 4.0f;
    std::vector<GrenadeEnt> grenades;
    std::vector<ExplosionParticle> particles;
    std::vector<ExplosionFlash> flashes;
    GrenadeVisualState grenadeVis;

    float mouseDX = 0.0f, mouseDY = 0.0f;
    int wheelDelta = 0;
    bool prevL = false, prevR = false, prevF = false, prevG = false, prevV = false, prevQ = false;

    // Held-item preview animation state.
    float heldBobPhase = 0.0f;    // advances with walking speed
    float heldBreathTime = 0.0f;  // idle breathing clock
    float heldSwitchTimer = 0.0f; // 1 -> 0 after a hotbar-slot switch
    float heldTurnVel = 0.0f;     // smoothed horizontal look velocity (rad/s)
    float heldTiltVel = 0.0f;     // smoothed vertical look velocity (rad/s)
    int prevHotbarSlot = 0;
    bool running = true;
    bool loading = true;    // friendly loading screen with real streaming progress
    bool mouseCaptured = false;
    bool mouseWanted = true;   // true = game owns the mouse (hidden/clipped); false = UI owns it
    bool showPerfPanel = false;
    bool perfPanelUiMouse = false; // perf panel is open and currently owns the mouse
    bool showSettings = false;
    bool borderlessFullscreen = false;
    WINDOWPLACEMENT windowedPlacement{};
    LONG_PTR windowedStyle = 0;
    float renderScale = 1.0f;  // 0.25 .. 2.0 of the window resolution
    int msaa = 1;              // 1 = off, 2/4/8 = MSAA (F1 settings)

    LARGE_INTEGER perfFreq{}, lastTime{};
};
