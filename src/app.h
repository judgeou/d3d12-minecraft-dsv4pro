#pragma once
#include "common.h"
#include "d3d12_core.h"
#include "renderer.h"
#include "world.h"
#include "player.h"
#include "debug_ui.h"
#include "physics.h"
#include "portal.h"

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
    void ComputeHeldTransform(HeldItemTransform& out, float dt);
    void Tick();
    void RunScreenshot();
    void RunPortalShot();
    void RunSelfTest();
    void CaptureMouse();
    void ReleaseMouse();
    void ReclipCursor();
    void CenterCursor();
    void TogglePerfPanel();
    void ToggleSettings();
    void UpdateMouseCapture();
    void GatherStats(DebugStats& s, float dtMs);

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

    // Portal gun state. `portalGun` toggles the tool on/off (F key). While
    // active, left-click fires the blue portal and right-click fires the orange
    // portal (both attach to a targeted solid block's face).
    bool portalGun = false;

    float mouseDX = 0.0f, mouseDY = 0.0f;
    int wheelDelta = 0;
    bool prevL = false, prevR = false, prevF = false, prevG = false, prevV = false;

    // Held-item preview animation state.
    float heldBobPhase = 0.0f;    // advances with walking speed
    float heldBreathTime = 0.0f;  // idle breathing clock
    float heldSwitchTimer = 0.0f; // 1 -> 0 after a hotbar-slot switch
    float heldTurnVel = 0.0f;     // smoothed horizontal look velocity (rad/s)
    float heldTiltVel = 0.0f;     // smoothed vertical look velocity (rad/s)
    int prevHotbarSlot = 0;
    bool running = true;
    bool mouseCaptured = false;
    bool mouseWanted = true;   // true = game owns the mouse (hidden/clipped); false = UI owns it
    bool showPerfPanel = false;
    bool perfPanelUiMouse = false; // perf panel is open and currently owns the mouse
    bool showSettings = false;
    float renderScale = 1.0f;  // 0.25 .. 2.0 of the window resolution

    LARGE_INTEGER perfFreq{}, lastTime{};
};
