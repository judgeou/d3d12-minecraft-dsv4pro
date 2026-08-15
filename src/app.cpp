#include "app.h"
#include "noise.h"
#include "png.h"
#include <unordered_set>

static App* s_app = nullptr;

// 第一人称手持模型的全局缩放，改这里即可让手持模型变大/变小。
float g_heldItemScale = 0.85f;
// 重力枪 glTF 模型的手持尺寸。调大 = 重力枪更大，调小 = 更小。
float g_gravityGunScale = 1.0f;
// 重力枪第一人称视模的屏幕位置偏移（视空间单位）。
// X: 正 = 右，负 = 左；Y: 正 = 上，负 = 下。
float g_gravityGunOffsetX = 0.38f;
float g_gravityGunOffsetY = -0.07f;
// 重力枪第一人称视模的旋转角度（度）。
// Yaw: 左右转向；Pitch: 上下俯仰；Roll: 左右翻滚。
float g_gravityGunYaw = 40.5f;
float g_gravityGunPitch = 90.0f;
float g_gravityGunRoll = -52.5f;
// 重力枪右键吸取方块后，方块保持位置的偏移（世界单位）。
// X: 正 = 右，负 = 左；Y: 正 = 上，负 = 下。
float g_gravityGunHoldOffsetX = 0.69f;
float g_gravityGunHoldOffsetY = -0.34f;
// 传送门枪第一人称/手持模型的位置和旋转。
// X: 正 = 右，负 = 左；Y: 正 = 上，负 = 下。旋转单位：度。
float g_portalGunOffsetX = 0.43f;
float g_portalGunOffsetY = -0.04f;
float g_portalGunYaw = 63.0f;
float g_portalGunPitch = 18.0f;
float g_portalGunRoll = 0.0f;
// 传送门枪模型缩放。1.0 = 默认大小。
float g_portalGunScale = 0.5f;
// 手持方块（普通方块/植物）的额外位置、旋转和缩放。
// X: 正 = 右，负 = 左；Y: 正 = 上，负 = 下。旋转单位：度。
float g_heldBlockOffsetX = 0.45f;
float g_heldBlockOffsetY = -0.12f;
float g_heldBlockYaw = 0.0f;
float g_heldBlockPitch = 0.0f;
float g_heldBlockRoll = 0.0f;
float g_heldBlockScale = 0.3f;

bool App::Init(HINSTANCE hInst, int nCmdShow, int width_, int height_,
               bool screenshotMode_, const char* screenshotPath_, uint32_t seed,
               float opacity, float renderScale_, bool selftestMode_,
               bool portalShotMode_) {
    width = width_;
    height = height_;
    screenshotMode = screenshotMode_;
    selftestMode = selftestMode_;
    portalShotMode = portalShotMode_;
    if (selftestMode) screenshotMode = true;   // self-test is headless (no visible window)
    if (portalShotMode) screenshotMode = true; // portal shot is headless too
    if (screenshotPath_) screenshotPath = screenshotPath_;
    s_app = this;

    // Apply the initial render scale before the GPU context (and its offscreen
    // scene target) is created, so it is used for the very first frame.
    renderScale = Clamp(renderScale_, GpuContext::kMinRenderScale, GpuContext::kMaxRenderScale);
    g_gpu.renderScale = renderScale;

    // Only opt into DirectComposition when actual transparency is requested;
    // otherwise keep the original opaque HWND (DirectFlip) path untouched.
    bool transparent = !screenshotMode && Clamp(opacity, 0.0f, 1.0f) < 1.0f;

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = App::WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hIcon = LoadIcon(nullptr, IDI_APPLICATION);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = L"D3D12MinecraftWindow";
    if (!RegisterClassExW(&wc)) {
        LogError("RegisterClassExW failed, GetLastError=%lu", GetLastError());
        return false;
    }

    RECT rc = { 0, 0, (LONG)width, (LONG)height };
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
    // WS_EX_NOREDIRECTIONBITMAP is only needed (and only valid) for the
    // DirectComposition path; the opaque path must use a plain window.
    hwnd = CreateWindowExW(transparent ? WS_EX_NOREDIRECTIONBITMAP : 0,
        wc.lpszClassName, L"Minecraft (D3D12)",
        WS_OVERLAPPEDWINDOW, 0, 0,
        rc.right - rc.left, rc.bottom - rc.top,
        nullptr, nullptr, hInst, nullptr);
    if (!hwnd) {
        LogError("CreateWindowExW failed, GetLastError=%lu", GetLastError());
        return false;
    }

    if (!screenshotMode) ShowWindow(hwnd, nCmdShow);

    if (!g_gpu.Init(hwnd, width, height, transparent)) return false;
    renderer.Init();
    if (transparent) g_gpu.SetOpacity(Clamp(opacity, 0.0f, 1.0f));

    if (!screenshotMode && !debugUI.Init(hwnd)) {
        LogError("DebugUI::Init failed");
        return false;
    }

    noise::SetSeed(seed);
    world.renderDistance = 6;

    player.world = &world;
    world.physics = &physics;
    physics.Init();
    physics.SetWorld(&world);
    float sx, sy, sz;
    world.FindSpawn(sx, sy, sz);
    player.pos = { sx, sy, sz };
    player.yaw = screenshotMode ? 0.8f : 0.0f;
    player.pitch = screenshotMode ? -0.18f : 0.0f;

    QueryPerformanceFrequency(&perfFreq);
    QueryPerformanceCounter(&lastTime);

    if (!screenshotMode) {
        RAWINPUTDEVICE rid = {};
        rid.usUsagePage = 0x01;
        rid.usUsage = 0x02; // mouse
        // Deliver raw input only while this window has focus (no RIDEV_INPUTSINK),
        // so the game stops reading the mouse once focus leaves the window.
        rid.dwFlags = 0;
        rid.hwndTarget = hwnd;
        RegisterRawInputDevices(&rid, 1, sizeof(rid));

        // Hide the cursor and confine it to the client area for as long as the
        // window is active. Focus/activation events keep this in sync (see WndProc).
        CaptureMouse();
    }

    return true;
}

// Re-apply the cursor clip to the current client area (in screen coordinates).
void App::ReclipCursor() {
    RECT cr;
    if (!GetClientRect(hwnd, &cr)) return;
    POINT tl = { cr.left, cr.top };
    POINT br = { cr.right, cr.bottom };
    if (!ClientToScreen(hwnd, &tl) || !ClientToScreen(hwnd, &br)) return;
    RECT r = { tl.x, tl.y, br.x, br.y };
    ClipCursor(&r);
}

// Hide the cursor and confine it to the window's client area.
void App::CaptureMouse() {
    if (screenshotMode || mouseCaptured || !mouseWanted) return;
    mouseCaptured = true;
    ReclipCursor();
    ShowCursor(FALSE);
}

// Free the cursor and show it again (so the user can interact with other apps).
void App::ReleaseMouse() {
    if (!mouseCaptured) return;
    mouseCaptured = false;
    ClipCursor(nullptr);
    ShowCursor(TRUE);
}

// Move the OS cursor to the center of the client area (screen coordinates).
void App::CenterCursor() {
    RECT cr;
    if (!GetClientRect(hwnd, &cr)) return;
    POINT c = { (cr.left + cr.right) / 2, (cr.top + cr.bottom) / 2 };
    if (ClientToScreen(hwnd, &c))
        SetCursorPos(c.x, c.y);
}

// ESC: toggle the performance panel. F1: toggle the game settings window.
//
// Perf-panel state machine:
//   closed  --ESC-->  open + mouse visible (UI mode)
//   open + mouse visible --click outside panel--> open + game controls (mouse hidden)
//   open + game controls --ESC--> open + mouse visible
//   open + mouse visible --ESC--> closed + game controls
// The panel itself stays visible while the player keeps moving after the
// outside click; it is a read-only overlay in that state.
void App::TogglePerfPanel() {
    if (!showPerfPanel) {
        showPerfPanel = true;
        perfPanelUiMouse = true;   // opening the panel shows the cursor
    } else if (perfPanelUiMouse) {
        showPerfPanel = false;     // ESC with the cursor visible closes the panel
        perfPanelUiMouse = false;
    } else {
        perfPanelUiMouse = true;   // ESC while playing shows the cursor again
    }
    UpdateMouseCapture();
    if (!mouseWanted) CenterCursor();
}

void App::ToggleSettings() {
    showSettings = !showSettings;
    UpdateMouseCapture();
    if (!mouseWanted) CenterCursor();
}

void App::ToggleBorderlessFullscreen() {
    if (!g_gpu.device) return;

    if (!borderlessFullscreen) {
        // Save the windowed state so Enter can toggle back to the original
        // position/size/style.
        windowedPlacement = {};
        windowedPlacement.length = sizeof(windowedPlacement);
        GetWindowPlacement(hwnd, &windowedPlacement);
        windowedStyle = GetWindowLongPtrW(hwnd, GWL_STYLE);

        // Use the monitor nearest to the current window for borderless
        // fullscreen (not necessarily the primary monitor).
        HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi = {};
        mi.cbSize = sizeof(mi);
        if (!GetMonitorInfoW(monitor, &mi)) return;

        SetWindowLongPtrW(hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowPos(hwnd, HWND_TOP,
                     mi.rcMonitor.left, mi.rcMonitor.top,
                     mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        borderlessFullscreen = true;
    } else {
        // Restore the previous overlapped window. WM_SIZE will resize the
        // swap chain and offscreen target automatically.
        SetWindowLongPtrW(hwnd, GWL_STYLE, windowedStyle);
        SetWindowPos(hwnd, HWND_NOTOPMOST,
                     windowedPlacement.rcNormalPosition.left,
                     windowedPlacement.rcNormalPosition.top,
                     windowedPlacement.rcNormalPosition.right - windowedPlacement.rcNormalPosition.left,
                     windowedPlacement.rcNormalPosition.bottom - windowedPlacement.rcNormalPosition.top,
                     SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        borderlessFullscreen = false;
    }
}

void App::UpdateMouseCapture() {
    // The settings window always owns the mouse while it is open. The perf
    // panel only owns it while perfPanelUiMouse is set; after an outside click
    // the panel remains visible but the mouse returns to gameplay.
    bool uiWantsMouse = showSettings || (showPerfPanel && perfPanelUiMouse);
    if (uiWantsMouse) {
        mouseWanted = false;
        ReleaseMouse();
    } else {
        mouseWanted = true;
        CaptureMouse();
    }
}

void App::Shutdown() {
    ReleaseMouse();
    if (g_gpu.device) g_gpu.WaitForGpuIdle();
    physics.Shutdown();
    debugUI.Shutdown();
}

void App::BuildScene(SceneState& sc) {
    mat4 view = player.ViewMatrix();
    // The scene is rendered into the offscreen target, so the projection aspect
    // must follow the render resolution (which preserves the window aspect).
    float aspect = (float)g_gpu.sceneWidth / (float)g_gpu.sceneHeight;
    mat4 proj = PerspectiveFovLH(70.0f * (float)M_PI / 180.0f, aspect, 0.1f, 2000.0f);
    sc.viewProj = MatMul(proj, view);
    sc.invViewProj = MatInverse(sc.viewProj);
    sc.camPos = player.EyePos();
    sc.fogOrigin = sc.camPos;   // main scene: fog/culling anchored to the camera
    sc.clipPlane[0] = sc.clipPlane[1] = sc.clipPlane[2] = sc.clipPlane[3] = 0.0f;
    ComputeSky(dayTime, sc);
    sc.fogEnd = (world.renderDistance - 1) * CHUNK_X * 0.85f;
    sc.fogStart = sc.fogEnd * 0.25f;
}

void App::ComputeHeldTransform(HeldItemTransform& out, float dt, uint8_t heldBlockId) {
    // Slot-switch raise: trigger when the selected slot changes.
    if (hotbarSlot != prevHotbarSlot) {
        heldSwitchTimer = 1.0f;
        prevHotbarSlot = hotbarSlot;
    }

    // Advance animation clocks.
    heldBreathTime += dt;
    heldSwitchTimer = std::max(0.0f, heldSwitchTimer - dt / 0.30f);

    // Walking bob: phase advances with horizontal speed while grounded.
    float hSpeed = sqrtf(player.vel.x * player.vel.x + player.vel.z * player.vel.z);
    float bobWeight = (player.onGround && !player.flying) ? Clamp(hSpeed / 4.3f, 0.0f, 1.0f) : 0.0f;
    if (bobWeight > 0.01f)
        heldBobPhase += dt * (2.2f + hSpeed * 1.1f);

    // View-inertia swing: smooth the per-frame mouse angular velocity.
    const float sens = 0.0024f;
    float yawVel = dt > 1e-3f ? input.mouseDX * sens / dt : 0.0f;   // + = turning right
    float tiltVel = dt > 1e-3f ? -input.mouseDY * sens / dt : 0.0f; // + = looking up
    float k = 1.0f - expf(-dt * 16.0f);
    heldTurnVel += (yawVel - heldTurnVel) * k;
    heldTiltVel += (tiltVel - heldTiltVel) * k;
    heldTurnVel = Clamp(heldTurnVel, -5.0f, 5.0f);
    heldTiltVel = Clamp(heldTiltVel, -5.0f, 5.0f);

    // ---- Compose the camera-space model matrix ----
    const float3 basePos = { 0.34f, -0.34f, 0.82f };
    const float baseYaw = 0.62f;     // show the +X face
    const float basePitch = -0.42f;  // tilt the top toward the camera
    const float baseRoll = 0.10f;

    // Plants (cross blocks) are held as a billboard facing the camera.
    bool cross = BlockDefOf(heldBlockId).cross;

    float3 off = basePos;
    float breathe = sinf(heldBreathTime * 1.4f);

    // Idle breathing (gentle vertical drift) when not walking.
    float breatheAmt = 1.0f - bobWeight;
    off.y += breathe * 0.020f * breatheAmt;

    // Walking bob: a vertical bounce with a slight side-to-side sway.
    off.x += cosf(heldBobPhase) * 0.030f * bobWeight;
    off.y += sinf(heldBobPhase * 2.0f) * 0.045f * bobWeight;

    // View-inertia swing: the item lags behind camera rotation.
    off.x += -heldTurnVel * 0.045f;  // turn right -> item lags left
    off.y += -heldTiltVel * 0.045f;  // look up    -> item lags down

    // Slot-switch raise: the new item rises from below and settles.
    float p = 1.0f - heldSwitchTimer;
    float ease = p * p * (3.0f - 2.0f * p);
    off.y += -(1.0f - ease) * 0.20f + sinf(p * (float)M_PI) * 0.05f;

    float scale = g_heldItemScale * (1.0f + breathe * 0.012f * breatheAmt);

    mat4 Rhold = cross ? mat4::Identity()
                       : MatMul(RotateXMat(basePitch), MatMul(RotateYMat(baseYaw), RotateZMat(baseRoll)));
    mat4 Rswing = MatMul(RotateXMat(heldTiltVel * 0.05f), RotateYMat(-heldTurnVel * 0.05f));

    out.model = MatMul(TranslateMat(off), MatMul(Rswing, MatMul(Rhold, ScaleMat(scale))));
}

float3 App::HeldModelWorldPos(const HeldItemTransform& held) const {
    // All held items are first-person viewmodels now: `held.model` maps the
    // model directly into the main camera's view space, so the model center in
    // world space is simply the inverse view transform applied to that
    // view-space point.
    float3 vm = { held.model.m[3][0], held.model.m[3][1], held.model.m[3][2] };
    return TransformPoint(MatInverse(player.ViewMatrix()), vm);
}

void App::HandleInput() {
    input = InputState();

    // While a UI mode is active (settings, or the perf panel with the cursor
    // visible) the game ignores input. After an outside click the perf panel
    // stays visible but the mouse is captured again, so this branch no longer
    // applies and gameplay continues with the panel as a read-only overlay.
    if (showSettings || (showPerfPanel && perfPanelUiMouse)) {
        auto keyDown = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
        mouseDX = 0; mouseDY = 0;
        wheelDelta = 0;
        prevL = keyDown(VK_LBUTTON);
        prevR = keyDown(VK_RBUTTON);
        prevF = keyDown('F');
        prevG = keyDown('G');
        prevV = keyDown('V');
        prevQ = keyDown('Q');
        return;
    }

    auto keyDown = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
    input.w = keyDown('W'); input.a = keyDown('A');
    input.s = keyDown('S'); input.d = keyDown('D');
    input.space = keyDown(VK_SPACE);
    input.ctrl = keyDown(VK_CONTROL);
    input.shift = keyDown(VK_SHIFT);

    // While the mouse is released (ESC), ignore mouse look and clicks so the
    // free cursor doesn't spin the camera or place/break blocks.
    bool mouseActive = mouseCaptured;
    bool curL = mouseActive && keyDown(VK_LBUTTON);
    bool curR = mouseActive && keyDown(VK_RBUTTON);
    input.breakL = curL && !prevL;
    input.placeR = curR && !prevR;
    prevL = curL; prevR = curR;

    bool curF = keyDown('F');
    input.portalGunToggle = curF && !prevF;
    prevF = curF;

    bool curV = keyDown('V');
    input.flyToggle = curV && !prevV;
    prevV = curV;

    bool curG = keyDown('G');
    input.gravityGunToggle = curG && !prevG;
    prevG = curG;

    bool curQ = keyDown('Q');
    input.grenadeToggle = curQ && !prevQ;
    prevQ = curQ;

    input.mouseDX = mouseCaptured ? mouseDX : 0;
    input.mouseDY = mouseCaptured ? mouseDY : 0;
    mouseDX = 0; mouseDY = 0;

    input.hotbarDelta = wheelDelta;
    wheelDelta = 0;

    // Hotbar selection via number keys. Selecting a block exits grenade mode,
    // mirroring the way the portal/gravity guns are mutually exclusive tools.
    for (int i = 0; i < kHotbarCount; i++) {
        if (keyDown('1' + i)) {
            hotbarSlot = i;
            grenadeMode = false;
        }
    }
}

void App::Tick() {
    // Defensive: keep the cursor confined even if the clip was dropped without a
    // focus/activation message (e.g. another program called ClipCursor).
    if (mouseCaptured) ReclipCursor();

    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    float dt = (float)(now.QuadPart - lastTime.QuadPart) / (float)perfFreq.QuadPart;
    lastTime = now;

    int pcx = (int)floorf(player.pos.x / CHUNK_X);
    int pcz = (int)floorf(player.pos.z / CHUNK_Z);

    // Friendly loading screen: stream the world in the background and show the
    // real generation/meshing progress. Gameplay input is ignored until the
    // world is ready, so the player never acts before the world is loaded.
    if (loading) {
        input = InputState();
        mouseDX = 0; mouseDY = 0; wheelDelta = 0;

        g_gpu.BeginFrame();
        world.Update(pcx, pcz);

        float progress;
        int generated, totalGen, meshed, totalMeshable;
        ComputeLoadingProgress(progress, generated, totalGen, meshed, totalMeshable);
        RenderLoadingFrame(dt, progress, generated, totalGen, meshed, totalMeshable);

        g_gpu.EndFrame();
        if (progress >= 1.0f) loading = false;
        return;
    }

    HandleInput();

    if (input.flyToggle) player.flying = !player.flying;
    if (input.gravityGunToggle) {
        // Mutually exclusive tools: turning one on turns the others off.
        gravityGun = !gravityGun;
        if (gravityGun) {
            portalGun = false;
            grenadeMode = false;
        }
        // Turning the gun off gently releases whatever it was holding.
        if (!gravityGun && grabbedIndex >= 0) {
            physics.EndHold(grabbedIndex, b3Vec3_zero);
            grabbedIndex = -1;
        }
    }
    if (input.portalGunToggle) {
        portalGun = !portalGun;
        if (portalGun) {
            gravityGun = false;
            grenadeMode = false;
            if (grabbedIndex >= 0) {
                physics.EndHold(grabbedIndex, b3Vec3_zero);
                grabbedIndex = -1;
            }
        }
    }
    if (input.grenadeToggle) {
        grenadeMode = !grenadeMode;
        if (grenadeMode) {
            gravityGun = false;
            portalGun = false;
            if (grabbedIndex >= 0) {
                physics.EndHold(grabbedIndex, b3Vec3_zero);
                grabbedIndex = -1;
            }
        }
    }
    if (input.hotbarDelta != 0) {
        hotbarSlot = (hotbarSlot - input.hotbarDelta / 120) % kHotbarCount;
        if (hotbarSlot < 0) hotbarSlot += kHotbarCount;
        grenadeMode = false;
    }

    // Mouse look.
    const float sens = 0.0024f;
    player.yaw += input.mouseDX * sens;
    player.pitch -= input.mouseDY * sens;
    player.pitch = Clamp(player.pitch, -1.55f, 1.55f);

    // Apply any pending render-resolution change (edited in the F1 settings
    // window) before the command list is opened, so the offscreen target can be
    // safely (re)created while no GPU work is in flight.
    {
        float s = Clamp(renderScale, GpuContext::kMinRenderScale, GpuContext::kMaxRenderScale);
        renderScale = s;
        UINT rw = (UINT)std::max(1, (int)lroundf((float)width * s));
        UINT rh = (UINT)std::max(1, (int)lroundf((float)height * s));
        if (rw != g_gpu.sceneWidth || rh != g_gpu.sceneHeight)
            g_gpu.SetRenderScale(s);
    }

    // Apply a pending MSAA change before the command list is opened.
    if ((UINT)msaa != g_gpu.msaaCount) {
        g_gpu.SetMsaa((UINT)msaa);
        msaa = (int)g_gpu.msaaCount;   // may be clamped by hardware support
    }

    g_gpu.BeginFrame();
    world.Update(pcx, pcz);
    physics.Step(dt);
    player.Update(dt, input);

    // Teleport anything that crossed a portal plane this frame (player and
    // falling blocks), preserving momentum.
    portals.UpdatePlayer(player);
    portals.UpdateDynamics(physics);

    // Compute the held-item transform once before interaction so grenade throws
    // and the trajectory preview can originate from the first-person viewmodel.
    uint8_t heldBlockId = grenadeMode ? B_Grenade : hotbar[hotbarSlot];
    HeldItemTransform held;
    ComputeHeldTransform(held, dt, heldBlockId);

    // Block interaction.
    HitResult hit = player.Raycast(6.0f);
    float3 eye = player.EyePos();
    float3 dir = player.Forward();
    DynamicBlockHit dynHit = physics.RaycastDynamic(
        b3Vec3{ eye.x, eye.y, eye.z }, b3Vec3{ dir.x, dir.y, dir.z }, 6.0f);
    bool dynCloser = dynHit.index >= 0 && (!hit.hit || dynHit.dist < hit.dist);
    uint8_t blk = hotbar[hotbarSlot];

    // Grenade launch parameters. The launch point is the held model's screen
    // position, transformed into world space; the launch direction
    // is from that point toward whatever the crosshair is aiming at.
    float3 grenadeMuzzleWorld;
    float3 grenadeThrowVel;
    if (grenadeMode) {
        grenadeMuzzleWorld = HeldModelWorldPos(held);
        float aimDist = hit.hit ? Clamp(hit.dist, 1.0f, 20.0f) : 12.0f;
        float3 target = eye + dir * aimDist;
        float3 toTarget = target - grenadeMuzzleWorld;
        float len = Length(toTarget);
        float3 throwDir = len > 1e-4f ? toTarget / len : dir;
        grenadeThrowVel = throwDir * kGrenadeSpeed;
    }

    if (grenadeMode) {
        // ---- Grenade mode ----
        // Left click throws a grenade from the first-person held model, toward
        // the crosshair. The grenade is a Box3D dynamic body, so gravity,
        // bouncing and collisions are all handled by the physics world.
        if (input.breakL) {
            int idx = physics.SpawnGrenade(
                b3Vec3{ grenadeMuzzleWorld.x, grenadeMuzzleWorld.y, grenadeMuzzleWorld.z },
                b3Vec3{ grenadeThrowVel.x, grenadeThrowVel.y, grenadeThrowVel.z });
            if (idx >= 0) {
                grenades.push_back({ physics.Dynamics()[idx].body, kGrenadeFuse });
            }
        }
    } else if (portalGun) {
        // ---- Portal gun mode ----
        // Left click fires the blue portal, right click the orange one. The shot
        // only supplies the position and orientation: the portal is placed as a
        // free-standing entity a short distance IN FRONT of the hit face (into
        // the air), independent of the block grid behind it.
        const float kLift = 0.05f;   // how far the portal plane sits off the wall face (just enough to avoid z-fighting)
        auto firePortal = [&](int color) {
            if (!hit.hit) return;
            if (!IsSolidBlock(world.GetBlock(hit.x, hit.y, hit.z))) return;
            float3 n = { (float)hit.nx, (float)hit.ny, (float)hit.nz };
            // Face center, pushed out toward the air side by (0.5 + lift).
            float cx = (float)hit.x + 0.5f + n.x * 0.5f + n.x * kLift;
            float cy = (float)hit.y + 0.5f + n.y * 0.5f + n.y * kLift;
            float cz = (float)hit.z + 0.5f + n.z * 0.5f + n.z * kLift;

            // For a WALL portal (horizontal normal), the upright ellipse must not
            // sink below the floor: raise its center so the ellipse's bottom edge
            // rests on the top of the block below the hit block (the ground the
            // wall stands on). The ellipse half-height is 0.9 (see Place).
            if (hit.ny == 0) {
                cy = (float)hit.y + 0.9f;
            }

            float3 center = { cx, cy, cz };
            portals.Place(color, center, n);
        };
        if (input.breakL) firePortal(PC_Blue);
        if (input.placeR) firePortal(PC_Orange);
    } else if (gravityGun) {
        // ---- Gravity gun mode ----
        // Keep the held block floating in front of the eye, a little below the
        // view line so the player can see over it.
        if (grabbedIndex >= 0) {
            float3 fwd = dir;
            float h = sqrtf(fwd.x * fwd.x + fwd.z * fwd.z);
            float3 right = h > 1e-4f ? float3{ fwd.z / h, 0.0f, -fwd.x / h }
                                     : float3{ 1.0f, 0.0f, 0.0f };
            float3 holdAt = {
                eye.x + fwd.x * holdDist + right.x * g_gravityGunHoldOffsetX,
                eye.y + fwd.y * holdDist + g_gravityGunHoldOffsetY,
                eye.z + fwd.z * holdDist + right.z * g_gravityGunHoldOffsetX
            };
            physics.UpdateHold(grabbedIndex,
                b3Vec3{ holdAt.x, holdAt.y, holdAt.z }, dt);
        }

        // Left click: launch the held block, or if nothing is being held, punt
        // the dynamic block under the crosshair away from the player (HL2-style
        // gravity-gun primary fire).
        if (input.breakL) {
            float3 fwd = dir;
            b3Vec3 launchVel = { fwd.x * 30.0f, fwd.y * 30.0f + 2.0f, fwd.z * 30.0f };
            bool launched = false;
            b3BodyId launchedBody = b3_nullBodyId;
            float3 boltFrom = HeldModelWorldPos(held);
            float3 boltTo = eye + fwd * 4.0f;
            if (grabbedIndex >= 0) {
                b3BodyId body = physics.Dynamics()[grabbedIndex].body;
                if (b3Body_IsValid(body)) {
                    b3Vec3 p = b3Body_GetPosition(body);
                    boltTo = { p.x, p.y, p.z };
                    launchedBody = body;
                    launched = true;
                }
                physics.EndHold(grabbedIndex, launchVel);
                grabbedIndex = -1;
            } else if (dynCloser) {
                b3BodyId body = physics.Dynamics()[dynHit.index].body;
                if (b3Body_IsValid(body)) {
                    b3Vec3 p = b3Body_GetPosition(body);
                    boltTo = { p.x, p.y, p.z };
                    physics.LaunchDynamic(dynHit.index, launchVel);
                    launchedBody = body;
                    launched = true;
                }
            }
            if (launched) {
                gravityBolts.push_back({ boltFrom, boltTo, kGravityBoltLife, kGravityBoltLife, launchedBody });
            }
        }
        // Right click: grab the rigid body under the crosshair, or gently set
        // the held block down. If a solid voxel block is targeted instead, pull
        // it out of the grid, turn it into a rigid body, and grab it.
        if (input.placeR) {
            if (grabbedIndex >= 0) {
                physics.EndHold(grabbedIndex, b3Vec3_zero);
                grabbedIndex = -1;
            } else if (dynCloser) {
                physics.BeginHold(dynHit.index);
                grabbedIndex = dynHit.index;
            } else if (hit.hit) {
                uint8_t b = world.GetBlock(hit.x, hit.y, hit.z);
                if (IsSolidBlock(b)) {
                    // Remove the voxel from the grid and let any structure that
                    // just lost its support topple, then spawn the pulled block
                    // as a fresh rigid body (it is the newest, hence the last).
                    world.SetBlock(hit.x, hit.y, hit.z, B_Air);
                    world.AfterBlockEdit(hit.x, hit.y, hit.z);
                    int idx = (int)physics.Dynamics().size();
                    physics.SpawnFallingBlock(hit.x, hit.y, hit.z, b);
                    physics.BeginHold(idx);
                    grabbedIndex = idx;
                }
            }
        }
    } else if (input.breakL) {
        if (dynCloser) {
            // A falling (rigid-body) block wins when it is closer than any
            // voxel block; left-click removes it entirely.
            physics.DestroyDynamic(dynHit.index);
        } else if (hit.hit) {
            int bx = hit.x, by = hit.y, bz = hit.z;
            world.SetBlock(bx, by, bz, B_Air);
            world.AfterBlockEdit(bx, by, bz);
            hit = player.Raycast(6.0f);
        }
    } else if (input.placeR) {
        if (dynCloser) {
            // Right-click on a rigid-body block spawns a new rigid body glued
            // (weld-jointed) to the clicked face, on the air side.
            physics.SpawnGluedBlock(dynHit.index, blk, dynHit.nx, dynHit.ny, dynHit.nz);
        } else if (hit.hit) {
            int px = hit.x + hit.nx, py = hit.y + hit.ny, pz = hit.z + hit.nz;
            // Don't place a solid block intersecting the player.
            float3 pmin = { px - 0.001f, py - 0.001f, pz - 0.001f };
            bool overlap = false;
            {
                float hw = player.width * 0.5f;
                if ((float)px + 1.0f > player.pos.x - hw && (float)px < player.pos.x + hw &&
                    (float)py + 1.0f > player.pos.y && (float)py < player.pos.y + player.height &&
                    (float)pz + 1.0f > player.pos.z - hw && (float)pz < player.pos.z + hw)
                    overlap = true;
            }
            if (!overlap && world.GetBlock(px, py, pz) == B_Air) {
                world.SetBlock(px, py, pz, blk);
                world.AfterBlockEdit(px, py, pz);
            }
        }
    }

    // Update thrown grenades (fuse + detonation) and explosion particles.
    UpdateGrenades(dt);

    // Update gravity-gun launch lightning bolts. While the bolt is alive it
    // tracks the launched body so the connection follows the flying block.
    for (auto& b : gravityBolts) {
        b.life -= dt;
        if (b3Body_IsValid(b.body)) {
            b3Vec3 p = b3Body_GetPosition(b.body);
            b.to = { p.x, p.y, p.z };
        }
    }
    gravityBolts.erase(std::remove_if(gravityBolts.begin(), gravityBolts.end(),
        [](const GravityGunBolt& b) { return b.life <= 0.0f; }), gravityBolts.end());

    // Fill the per-frame grenade visual state (trajectory preview, particles,
    // explosion-position flashes) for the renderer.
    {
        grenadeVis.trajectory.clear();
        if (grenadeMode) {
            // Predict the flight path from the first-person held model, using
            // the same launch point/velocity the actual throw will use, until
            // it hits a solid block or the ground, or until the fuse would
            // detonate anyway.
            float3 o = grenadeMuzzleWorld;
            float3 v0 = grenadeThrowVel;
            const float g = -28.0f;
            const float step = 0.05f;
            for (int i = 1; i <= (int)(kGrenadeFuse / step); i++) {
                float t = i * step;
                float3 p = {
                    o.x + v0.x * t,
                    o.y + v0.y * t + 0.5f * g * t * t,
                    o.z + v0.z * t
                };
                if (p.y < 0.0f) break;
                int bx = (int)floorf(p.x), by = (int)floorf(p.y), bz = (int)floorf(p.z);
                if (IsSolidBlock(world.GetBlock(bx, by, bz))) break;
                grenadeVis.trajectory.push_back(p);
            }
        }
        grenadeVis.particles.clear();
        for (const auto& p : particles) {
            float lifeT = p.life / std::max(1e-4f, p.maxLife);
            ParticleRender pr;
            pr.pos = p.pos;
            pr.size = p.size * (0.4f + 0.6f * lifeT);
            pr.r = p.r;
            pr.g = p.g;
            pr.b = p.b;
            pr.a = Clamp(lifeT, 0.0f, 1.0f);
            grenadeVis.particles.push_back(pr);
        }

        // Explosion flash at the detonation point: an expanding orange glow and
        // a smaller white-hot core. Both fade out over the flash lifetime.
        grenadeVis.flashes.clear();
        for (const auto& f : flashes) {
            float lifeT = f.life / std::max(1e-4f, f.maxLife);
            FlashRender glow;
            glow.pos = f.pos;
            glow.size = 0.9f + (1.0f - lifeT) * 2.6f;
            glow.r = 1.00f; glow.g = 0.72f; glow.b = 0.28f;
            glow.a = lifeT * 0.80f;
            grenadeVis.flashes.push_back(glow);

            FlashRender core;
            core.pos = f.pos;
            core.size = glow.size * 0.42f;
            core.r = 1.00f; core.g = 0.97f; core.b = 0.88f;
            core.a = lifeT;
            grenadeVis.flashes.push_back(core);
        }

        // Gravity-gun launch lightning: a jagged, flickering bolt of small
        // glowing cubes from the gun to the launched block.
        grenadeVis.lightning.clear();
        for (const auto& b : gravityBolts) {
            float lifeT = Clamp(b.life / std::max(1e-4f, b.maxLife), 0.0f, 1.0f);
            float3 a = b.from;
            float3 c = b.to;
            float3 d = c - a;
            float len = Length(d);
            if (len < 1e-4f) continue;
            float3 dir = d / len;

            float3 up = fabsf(dir.y) < 0.98f ? float3{ 0.0f, 1.0f, 0.0f }
                                             : float3{ 1.0f, 0.0f, 0.0f };
            float3 side1 = Normalize(Cross(dir, up));
            float3 side2 = Normalize(Cross(dir, side1));

            const int kSegs = 14;
            float3 prev = a;
            for (int i = 1; i <= kSegs; i++) {
                float t = (float)i / (float)kSegs;
                float3 p = a + d * t;
                if (i < kSegs) {
                    float spread = 0.10f * len * sinf((float)M_PI * t);
                    uint32_t seed = (uint32_t)(b.life * 1000.0f) + (uint32_t)i * 3u;
                    p.x += (HashF(Hash32(seed + 0u)) * 2.0f - 1.0f) * spread;
                    p.y += (HashF(Hash32(seed + 1u)) * 2.0f - 1.0f) * spread;
                    p.z += (HashF(Hash32(seed + 2u)) * 2.0f - 1.0f) * spread;
                }
                for (int j = 0; j < 4; j++) {
                    float s = (float)j / 4.0f;
                    ParticleRender pr;
                    pr.pos = prev + (p - prev) * s;
                    pr.size = 0.05f + 0.07f * lifeT;
                    pr.r = 0.60f; pr.g = 0.85f; pr.b = 1.0f;
                    pr.a = lifeT;
                    grenadeVis.lightning.push_back(pr);
                }
                prev = p;
            }

            ParticleRender impact;
            impact.pos = c;
            impact.size = 0.16f + 0.12f * lifeT;
            impact.r = 0.75f; impact.g = 0.92f; impact.b = 1.0f;
            impact.a = lifeT * 0.9f;
            grenadeVis.lightning.push_back(impact);
        }
    }

    // Day/night cycle (about 2 minutes per full day).
    dayTime += dt / 120.0f;
    if (dayTime >= 1.0f) dayTime -= 1.0f;

    SceneState sc;
    BuildScene(sc);

    renderer.Render(world, sc, hotbarSlot, hotbar, kHotbarCount, held, heldBlockId,
                    gravityGun, portalGun, &grenadeVis, &portals);

    // Dear ImGui performance panel, drawn on top of the scene.
    DebugStats stats;
    GatherStats(stats, dt * 1000.0f);
    debugUI.NewFrame(dt * 1000.0f);
    if (showPerfPanel) debugUI.Draw(stats);
    if (showSettings) debugUI.DrawSettings(renderScale, msaa, g_gravityGunOffsetX, g_gravityGunOffsetY,
                                           g_gravityGunYaw, g_gravityGunPitch, g_gravityGunRoll,
                                           g_gravityGunHoldOffsetX, g_gravityGunHoldOffsetY,
                                           g_portalGunOffsetX, g_portalGunOffsetY,
                                           g_portalGunYaw, g_portalGunPitch, g_portalGunRoll,
                                           g_portalGunScale,
                                           g_heldBlockOffsetX, g_heldBlockOffsetY,
                                           g_heldBlockYaw, g_heldBlockPitch, g_heldBlockRoll,
                                           g_heldBlockScale);
    debugUI.Render();

    g_gpu.EndFrame();
}

void App::ComputeLoadingProgress(float& progress, int& generated, int& totalGen,
                                 int& meshed, int& totalMeshable) {
    int R = world.renderDistance;
    int pcx = (int)floorf(player.pos.x / CHUNK_X);
    int pcz = (int)floorf(player.pos.z / CHUNK_Z);

    generated = 0;
    totalGen = 0;
    meshed = 0;
    totalMeshable = 0;

    // Count real, per-chunk progress against the chunks that belong to the
    // current render distance around the player.
    for (int dz = -R; dz <= R; dz++) {
        for (int dx = -R; dx <= R; dx++) {
            if (dx * dx + dz * dz > R * R) continue;
            totalGen++;

            Chunk* c = world.GetChunk(pcx + dx, pcz + dz);
            bool gen = c && c->generated;
            if (gen) {
                generated++;
                if (c->hasMesh) meshed++;
            }

            // A chunk can only become meshable once all 8 neighbors are inside
            // the generated circle; those are the chunks whose meshes the
            // streaming loader will actually build.
            bool meshable = true;
            for (int ndz = -1; ndz <= 1 && meshable; ndz++) {
                for (int ndx = -1; ndx <= 1; ndx++) {
                    if (ndx == 0 && ndz == 0) continue;
                    int nx = dx + ndx, nz = dz + ndz;
                    if (nx * nx + nz * nz > R * R) {
                        meshable = false;
                        break;
                    }
                }
            }
            if (meshable) totalMeshable++;
        }
    }

    float genP = totalGen > 0 ? (float)generated / (float)totalGen : 0.0f;
    float meshP = totalMeshable > 0 ? (float)meshed / (float)totalMeshable : genP;
    // Terrain generation is the heavier part of the work, so it contributes
    // more to the bar; meshing is the smaller final pass.
    progress = Clamp(genP * 0.65f + meshP * 0.35f, 0.0f, 1.0f);
}

void App::RenderLoadingFrame(float dt, float progress, int generated, int totalGen,
                             int meshed, int totalMeshable) {
    auto* cmd = g_gpu.cmdList.Get();
    int fi = g_gpu.frameIndex;

    // The loading screen renders directly into the back buffer, exactly like
    // the normal scene path does, so ImGui can draw on top of a clean clear.
    D3D12_RESOURCE_BARRIER b = {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = g_gpu.rtv[fi].Get();
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
    cmd->ResourceBarrier(1, &b);

    D3D12_CPU_DESCRIPTOR_HANDLE rtvH = g_gpu.rtvHeap->GetCPUDescriptorHandleForHeapStart();
    rtvH.ptr += (SIZE_T)fi * g_gpu.rtvDescSize;

    D3D12_VIEWPORT vp = { 0.0f, 0.0f, (float)g_gpu.width, (float)g_gpu.height, 0.0f, 1.0f };
    D3D12_RECT sr = { 0, 0, (LONG)g_gpu.width, (LONG)g_gpu.height };
    cmd->RSSetViewports(1, &vp);
    cmd->RSSetScissorRects(1, &sr);
    cmd->OMSetRenderTargets(1, &rtvH, FALSE, nullptr);

    float clear[4] = { 0.05f, 0.07f, 0.10f, 1.0f };
    cmd->ClearRenderTargetView(rtvH, clear, 0, nullptr);

    debugUI.NewFrame(dt * 1000.0f);
    debugUI.DrawLoading(progress, generated, totalGen, meshed, totalMeshable);
    debugUI.Render();
}

void App::GatherStats(DebugStats& s, float dtMs) {
    s = DebugStats{};
    s.frameTimeMs = dtMs;
    s.fps = dtMs > 0.0f ? 1000.0f / dtMs : 0.0f;

    // Draw calls collected by the renderer this frame.
    const RenderStats& rs = renderer.stats;
    s.skyDrawCalls = rs.skyDrawCalls;
    s.worldDrawCalls = rs.worldDrawCalls;
    s.highlightDrawCalls = rs.highlightDrawCalls;
    s.uiDrawCalls = rs.uiDrawCalls;
    s.gameDrawCalls = rs.totalDrawCalls;
    s.imguiDrawCalls = debugUI.LastImguiDrawCalls();
    s.totalDrawCalls = s.gameDrawCalls + s.imguiDrawCalls;

    // World / streaming.
    s.renderDistance = world.renderDistance;
    s.chunksGeneratedThisFrame = world.statChunksGeneratedThisFrame;
    s.meshesBuiltThisFrame = world.statMeshesBuiltThisFrame;
    for (auto& kv : world.chunks) {
        Chunk* c = kv.second.get();
        s.chunksLoaded++;
        if (c->generated) s.chunksGenerated++;
        if (c->hasMesh) {
            s.chunksMeshed++;
            s.totalVertices += c->mesh.vertexCount;
            s.totalIndices += c->mesh.indexCount;
        }
        if (c->dirty) {
            s.chunksDirty++;
            if (world.NeighborsReady(c->cx, c->cz)) s.meshBuildQueue++;
        }
    }

    // Uploads.
    s.uploadsThisFrame = g_gpu.uploadsThisFrame;
    s.bytesUploadedThisFrame = g_gpu.bytesUploadedThisFrame;
    s.totalUploads = g_gpu.totalUploads;
    s.totalBytesUploaded = g_gpu.totalBytesUploaded;

    // Player / scene.
    s.playerX = player.pos.x;
    s.playerY = player.pos.y;
    s.playerZ = player.pos.z;
    s.playerChunkX = (int)floorf(player.pos.x / CHUNK_X);
    s.playerChunkZ = (int)floorf(player.pos.z / CHUNK_Z);
    s.dayTime = dayTime;
}

int App::FindDynamicIndex(b3BodyId body) {
    const auto& dyns = physics.Dynamics();
    for (int i = 0; i < (int)dyns.size(); i++) {
        if (B3_ID_EQUALS(dyns[i].body, body)) return i;
    }
    return -1;
}

void App::UpdateGrenades(float dt) {
    // Fade explosion-position flashes.
    for (auto& f : flashes)
        f.life -= dt;
    flashes.erase(std::remove_if(flashes.begin(), flashes.end(),
        [](const ExplosionFlash& f) { return f.life <= 0.0f; }), flashes.end());

    // Advance explosion particles with simple ballistic motion + drag.
    for (auto& p : particles) {
        p.life -= dt;
        p.pos.x += p.vel.x * dt;
        p.pos.y += p.vel.y * dt;
        p.pos.z += p.vel.z * dt;
        p.vel.y += -9.0f * dt;
        float drag = 1.0f - Clamp(dt * 3.0f, 0.0f, 0.9f);
        p.vel.x *= drag;
        p.vel.y *= drag;
        p.vel.z *= drag;
    }
    particles.erase(std::remove_if(particles.begin(), particles.end(),
        [](const ExplosionParticle& p) { return p.life <= 0.0f; }), particles.end());

    // Tick grenade fuses. Store body ids rather than Dynamics() indices because
    // DestroyDynamic swaps the last element into the destroyed slot.
    for (int i = 0; i < (int)grenades.size(); ) {
        GrenadeEnt& g = grenades[i];
        g.timer -= dt;
        int idx = FindDynamicIndex(g.body);
        if (idx < 0) {
            // The grenade body no longer exists (e.g. it was destroyed by
            // another explosion); drop the tracker without detonating.
            grenades[i] = grenades.back();
            grenades.pop_back();
            continue;
        }
        if (g.timer <= 0.0f) {
            b3Vec3 center = b3Body_GetPosition(g.body);
            physics.DestroyDynamic(idx);
            grenades[i] = grenades.back();
            grenades.pop_back();
            ExplodeGrenade(center);
            continue;
        }
        i++;
    }
}

void App::ExplodeGrenade(const b3Vec3& center) {
    float3 c = { center.x, center.y, center.z };
    const float radius = kExplosionRadius;
    const float radiusSq = radius * radius;
    int r = (int)ceilf(radius);

    // Convert every solid block inside the blast sphere into a rigid body.
    // Bedrock is intentionally indestructible. The voxel grid is edited without
    // syncing the chunk collider, then each touched chunk is synced once below.
    std::unordered_set<uint64_t> touched;
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            for (int dz = -r; dz <= r; dz++) {
                float distSq = (float)(dx * dx + dy * dy + dz * dz);
                if (distSq > radiusSq) continue;
                int x = (int)floorf(c.x) + dx;
                int y = (int)floorf(c.y) + dy;
                int z = (int)floorf(c.z) + dz;
                uint8_t b = world.GetBlock(x, y, z);
                if (!IsSolidBlock(b) || b == B_Bedrock) continue;
                world.SetBlockNoSync(x, y, z, B_Air);
                physics.SpawnFallingBlock(x, y, z, b);

                // Debris should tumble when blasted; remove the axis locks that
                // CreateDynamicCube applies for ordinary support-failure blocks.
                int idx = (int)physics.Dynamics().size() - 1;
                b3BodyId body = physics.Dynamics()[idx].body;
                b3MotionLocks locks = { false, false, false, false, false, false };
                b3Body_SetMotionLocks(body, locks);

                int ccx = (int)floorf((float)x / CHUNK_X);
                int ccz = (int)floorf((float)z / CHUNK_Z);
                touched.insert(World::Key(ccx, ccz));
            }
        }
    }

    // Rebuild the static collider exactly once for every chunk that lost blocks.
    for (uint64_t key : touched) {
        auto it = world.chunks.find(key);
        if (it != world.chunks.end())
            physics.SyncChunk(*it->second);
    }

    // Rebuild the affected chunk meshes immediately so the crater appears this
    // frame. The flying debris is then clearly visible instead of being hidden
    // behind stale voxel geometry until the next incremental mesh rebuild.
    for (uint64_t key : touched) {
        auto it = world.chunks.find(key);
        if (it != world.chunks.end()) {
            Chunk& ch = *it->second;
            if (world.NeighborsReady(ch.cx, ch.cz)) {
                world.BuildChunkMesh(ch);
                ch.dirty = false;
            }
        }
    }
    world.BuildDirtyRegions();

    // Radial blast impulse applied to every dynamic body (including the debris
    // that was just spawned), so blocks are flung away from the explosion
    // center with a visible, chaotic punch. The velocities are deliberately
    // high (40+ m/s) so the debris arcs through the air instead of just
    // crumbling in place.
    const auto& dyns = physics.Dynamics();
    auto rand01 = []() { return (float)rand() / (float)RAND_MAX; };
    for (const auto& d : dyns) {
        b3Vec3 p = b3Body_GetPosition(d.body);
        float dx = p.x - c.x;
        float dy = p.y - c.y;
        float dz = p.z - c.z;
        float dist = sqrtf(dx * dx + dy * dy + dz * dz);
        if (dist > radius * 1.8f) continue;

        float3 dir;
        if (dist < 0.05f) {
            dir = { 0.0f, 1.0f, 0.0f };
        } else {
            dir = { dx / dist, dy / dist, dz / dist };
        }
        float falloff = 1.0f - Clamp(dist / (radius * 1.8f), 0.0f, 1.0f);
        float power = 92.0f;
        float upBias = 36.0f;
        float minUp = 44.0f;
        // Random speed spread so blocks don't all fly in a perfect sphere.
        float spread = 0.8f + 0.4f * rand01();
        b3Vec3 vel = {
            dir.x * power * falloff * spread,
            dir.y * power * falloff * spread + upBias * falloff,
            dir.z * power * falloff * spread
        };
        // The grenade usually explodes on the ground. A purely radial impulse
        // would shove the lower half of the blast sphere DOWN into the ground,
        // which reads as "no explosion". Force every piece to have a strong
        // upward component so the whole debris cloud visibly erupts into the
        // air, then let gravity arc it back down.
        if (vel.y < minUp * falloff)
            vel.y = minUp * falloff;
        // Near-vertical pieces (directly above/below the charge) also need a
        // little random horizontal scatter, otherwise they just pop straight up
        // and fall back into the same hole.
        if (fabsf(dir.x) + fabsf(dir.z) < 0.25f) {
            vel.x += (rand01() - 0.5f) * 28.0f * falloff;
            vel.z += (rand01() - 0.5f) * 28.0f * falloff;
        }
        b3Body_SetLinearVelocity(d.body, vel);

        // Give each piece a strong tumbling spin so the explosion looks chaotic.
        b3Vec3 spin = {
            (dir.z - dir.y + (rand01() - 0.5f)) * 56.0f * falloff,
            (dir.x - dir.z + (rand01() - 0.5f)) * 56.0f * falloff,
            (dir.y - dir.x + (rand01() - 0.5f)) * 56.0f * falloff
        };
        b3Body_SetAngularVelocity(d.body, spin);
        b3Body_SetAwake(d.body, true);
    }

    // A much stronger kick for the player if they are close to the blast.
    {
        float dx = player.pos.x - c.x;
        float dy = (player.pos.y + player.height * 0.5f) - c.y;
        float dz = player.pos.z - c.z;
        float dist = sqrtf(dx * dx + dy * dy + dz * dz);
        if (dist < radius * 1.5f) {
            float falloff = 1.0f - Clamp(dist / (radius * 1.5f), 0.0f, 1.0f);
            player.vel.x += dx / (dist + 1e-4f) * 32.0f * falloff;
            player.vel.z += dz / (dist + 1e-4f) * 32.0f * falloff;
            player.vel.y += 28.0f * falloff;
        }
    }

    // Fire/smoke particles + an explosion-position flash.
    SpawnExplosionParticles(c);
    {
        ExplosionFlash f;
        f.pos = c;
        f.life = f.maxLife = 0.28f;
        if (flashes.size() < 8)
            flashes.push_back(f);
    }
}

void App::SpawnExplosionParticles(const float3& center) {
    // Cap the particle pool so a chain of explosions can never exhaust memory.
    const size_t kMaxParticles = 512;
    if (particles.size() > kMaxParticles)
        particles.resize(kMaxParticles);

    auto rand01 = []() { return (float)rand() / (float)RAND_MAX; };

    for (int i = 0; i < 56; i++) {
        ExplosionParticle p;
        float u = rand01() * 2.0f - 1.0f;
        float phi = rand01() * 2.0f * (float)M_PI;
        float s = sqrtf(std::max(0.0f, 1.0f - u * u));
        float3 dir = { s * cosf(phi), u, s * sinf(phi) };
        float speed = 3.0f + rand01() * 9.0f;
        p.pos = { center.x + dir.x * 0.15f, center.y + dir.y * 0.15f, center.z + dir.z * 0.15f };
        p.vel = { dir.x * speed, dir.y * speed + 3.0f, dir.z * speed };
        p.life = p.maxLife = 0.35f + rand01() * 0.70f;
        p.size = 0.08f + rand01() * 0.20f;

        float t = rand01();
        if (t < 0.35f)      { p.r = 1.00f; p.g = 0.75f + rand01() * 0.25f; p.b = 0.15f; }  // bright fire
        else if (t < 0.70f) { p.r = 1.00f; p.g = 0.35f + rand01() * 0.25f; p.b = 0.02f; }  // deep orange
        else if (t < 0.86f) { p.r = 0.25f; p.g = 0.23f; p.b = 0.22f; }                     // dark smoke
        else                { p.r = 1.00f; p.g = 0.95f; p.b = 0.80f; }                     // white flash

        if (particles.size() < kMaxParticles)
            particles.push_back(p);
    }
}

void App::RunScreenshot() {
    int pcx = (int)floorf(player.pos.x / CHUNK_X);
    int pcz = (int)floorf(player.pos.z / CHUNK_Z);
    g_gpu.BeginFrame();
    world.BuildInitial(pcx, pcz);

    int genCount = 0, meshCount = 0;
    uint64_t triCount = 0, vertCount = 0;
    for (auto& kv : world.chunks) {
        if (kv.second->generated) genCount++;
        if (kv.second->hasMesh) {
            meshCount++;
            triCount += kv.second->mesh.indexCount;
            vertCount += kv.second->mesh.vertexCount;
        }
    }
    fprintf(stdout, "[dbg] chunks gen=%d meshed=%d verts=%llu indices=%llu player=(%.1f,%.1f,%.1f) chunk=(%d,%d)\n",
        genCount, meshCount, (unsigned long long)vertCount, (unsigned long long)triCount,
        player.pos.x, player.pos.y, player.pos.z, pcx, pcz);

    SceneState sc;
    BuildScene(sc);

    HitResult hit;
    hit.hit = false;

    HeldItemTransform held;
    ComputeHeldTransform(held, 0.0f, hotbar[hotbarSlot]);   // static held pose (no motion in screenshots)

    renderer.Render(world, sc, hotbarSlot, hotbar, kHotbarCount, held, hotbar[hotbarSlot],
                    false, false, nullptr, &portals);
    std::vector<uint8_t> rgba;
    if (!g_gpu.ReadBackBuffer(rgba)) {
        fprintf(stderr, "Readback failed\n");
        return;
    }
    if (!WritePNG(screenshotPath.c_str(), rgba.data(), width, height)) {
        fprintf(stderr, "Failed to write %s\n", screenshotPath.c_str());
        return;
    }
    fprintf(stdout, "Wrote screenshot to %s\n", screenshotPath.c_str());
}

void App::RunPortalShot() {
    // Headless portal-rendering verification. Builds two floating walls with a
    // blue portal on wall A and an orange portal on wall B, a floor + a block in
    // front of B, then places the player far from A looking through it.
    // Usage: minecraft.exe --portaltest out.png
    int pcx = 0, pcz = 0;
    g_gpu.BeginFrame();
    world.BuildInitial(pcx, pcz);

    const int gz = 40;
    const int wy = 100;                 // floating, far above terrain
    const int ax = 60, bx2 = 72;        // the two portal walls

    // Floor spanning both walls and the room beyond B (so the player and the
    // block have ground).
    for (int x = ax - 4; x <= bx2 + 7; x++)
        for (int dz = -3; dz <= 3; dz++)
            world.SetBlock(x, wy - 1, gz + dz, B_Stone);

    auto buildWall = [&](int wx) {
        for (int dy = 0; dy <= 2; dy++)
            for (int dz = -1; dz <= 1; dz++)
                world.SetBlock(wx, wy + dy, gz + dz, B_Stone);
    };
    buildWall(ax);
    buildWall(bx2);

    // An enclosed room east of portal B (back wall + side walls), so the far
    // portal's surroundings are clearly visible through the near portal.
    int roomX = bx2 + 6;                 // back wall
    for (int dy = 0; dy <= 2; dy++)
        for (int dz = -2; dz <= 2; dz++)
            world.SetBlock(roomX, wy + dy, gz + dz, B_Stone);
    for (int x = bx2 + 1; x <= roomX - 1; x++)
        for (int dy = 0; dy <= 2; dy++) {
            world.SetBlock(x, wy + dy, gz - 2, B_Stone);   // north side wall
            world.SetBlock(x, wy + dy, gz + 2, B_Stone);   // south side wall
        }

    // A grass block in the middle of the room, one block off the back of portal B
    // (its west face is exposed, so it is clearly visible through the portal).
    world.SetBlock(bx2 + 2, wy, gz, B_Grass);

    // Rebuild the meshes for every dirty chunk touched by the edits above.
    for (auto& kv : world.chunks) {
        Chunk& c = *kv.second;
        if (c.dirty && world.NeighborsReady(c.cx, c.cz)) {
            world.BuildChunkMesh(c);
            c.dirty = false;
        }
    }
    world.BuildDirtyRegions();

    // Blue portal on wall A's west (-X) face, orange on wall B's east (+X) face.
    float3 nBlue = { -1.0f, 0.0f, 0.0f };
    float3 nOrange = { 1.0f, 0.0f, 0.0f };
    portals.Place(PC_Blue,  { (float)ax - 0.05f, (float)wy + 0.9f, (float)gz + 0.5f }, nBlue);
    portals.Place(PC_Orange, { (float)bx2 + 1.0f + 0.05f, (float)wy + 0.9f, (float)gz + 0.5f }, nOrange);

    // Player far west of A (d ~= 30 blocks), eye at portal height, looking +X
    // through the blue portal.
    player.pos = { (float)ax - 30.0f, (float)wy + 0.9f - 1.62f, (float)gz + 0.5f };
    player.yaw = (float)(M_PI / 2.0);
    player.pitch = 0.0f;

    fprintf(stdout, "[portaltest] player=(%.1f,%.1f,%.1f) eye=(%.1f,%.1f,%.1f) blue=(%.1f,%.1f,%.1f) orange=(%.1f,%.1f,%.1f)\n",
        player.pos.x, player.pos.y, player.pos.z,
        player.EyePos().x, player.EyePos().y, player.EyePos().z,
        portals.Get(PC_Blue).center.x, portals.Get(PC_Blue).center.y, portals.Get(PC_Blue).center.z,
        portals.Get(PC_Orange).center.x, portals.Get(PC_Orange).center.y, portals.Get(PC_Orange).center.z);

    SceneState sc;
    BuildScene(sc);

    HeldItemTransform held;
    ComputeHeldTransform(held, 0.0f, hotbar[hotbarSlot]);

    renderer.Render(world, sc, hotbarSlot, hotbar, kHotbarCount, held, hotbar[hotbarSlot],
                    false, false, nullptr, &portals);
    std::vector<uint8_t> rgba;
    if (!g_gpu.ReadBackBuffer(rgba)) {
        fprintf(stderr, "Readback failed\n");
        return;
    }
    if (!WritePNG(screenshotPath.c_str(), rgba.data(), width, height)) {
        fprintf(stderr, "Failed to write %s\n", screenshotPath.c_str());
        return;
    }
    fprintf(stdout, "Wrote portal screenshot to %s\n", screenshotPath.c_str());
}

void App::RunSelfTest() {
    int pcx = (int)floorf(player.pos.x / CHUNK_X);
    int pcz = (int)floorf(player.pos.z / CHUNK_Z);
    world.BuildInitial(pcx, pcz);

    fprintf(stdout, "[selftest] spawn=(%.2f,%.2f,%.2f) chunk=(%d,%d) chunks=%d\n",
            player.pos.x, player.pos.y, player.pos.z, pcx, pcz, (int)world.chunks.size());

    const float dt = 1.0f / 60.0f;
    InputState noInput;

    // 1. Gravity-only player simulation: the capsule should land and stay put
    //    (not fall through the baked chunk colliders).
    float minY = player.pos.y;
    for (int i = 0; i < 240; i++) {
        physics.Step(dt);
        player.Update(dt, noInput);
        if (player.pos.y < minY) minY = player.pos.y;
    }
    fprintf(stdout, "[selftest] player y=%.3f (min %.3f) onGround=%d\n",
            player.pos.y, minY, (int)player.onGround);

    // 2. Structural-support tests:
    //    (a) a grounded column with a block hanging off its side -> should STAY
    //        (its component is connected to the ground);
    //    (b) a 4-block column floating in mid-air -> should ALL fall (the
    //        ">=4 blocks together" case that used to stick);
    //    (c) a floating sand block -> should FALL (gravity rule).
    int fx = (int)floorf(player.pos.x);
    int fz = (int)floorf(player.pos.z);
    int groundY = (int)floorf(player.pos.y) - 1;   // solid block under the feet

    if (groundY + 3 < CHUNK_H) {
        world.SetBlock(fx, groundY + 1, fz, B_Grass);        // column base (on terrain)
        world.SetBlock(fx, groundY + 2, fz, B_Grass);        // column middle
        world.SetBlock(fx, groundY + 3, fz, B_Grass);        // column top
        world.SetBlock(fx + 1, groundY + 3, fz, B_Grass);    // hangs off the top (should stay)
        world.AfterBlockEdit(fx + 1, groundY + 3, fz);
    }
    int gy = groundY + 6;
    if (gy + 3 < CHUNK_H) {
        world.SetBlock(fx + 3, gy, fz, B_Grass);
        world.SetBlock(fx + 3, gy + 1, fz, B_Grass);
        world.SetBlock(fx + 3, gy + 2, fz, B_Grass);
        world.SetBlock(fx + 3, gy + 3, fz, B_Grass);
        world.AfterBlockEdit(fx + 3, gy, fz);
    }
    if (gy + 4 < CHUNK_H) {
        world.SetBlock(fx + 3, gy + 4, fz, B_Sand);
        world.AfterBlockEdit(fx + 3, gy + 4, fz);
    }

    std::vector<DynamicBlockRender> dyn;
    physics.GatherDynamicBlocks(dyn);
    fprintf(stdout, "[selftest] spawned %d dynamic block(s) [expect 5: 4-column + 1 sand]\n", (int)dyn.size());
    fprintf(stdout, "[selftest] column top still in grid: %d\n",
            world.GetBlock(fx, groundY + 3, fz) == B_Grass);
    fprintf(stdout, "[selftest] hanging block still in grid: %d\n",
            world.GetBlock(fx + 1, groundY + 3, fz) == B_Grass);

    for (int i = 0; i < 240; i++) {
        physics.Step(dt);
        player.Update(dt, noInput);
    }
    physics.GatherDynamicBlocks(dyn);
    fprintf(stdout, "[selftest] after 240 steps: %d dynamic block(s)\n", (int)dyn.size());
    for (auto& d : dyn)
        fprintf(stdout, "[selftest]     block=%d pos=(%.2f,%.2f,%.2f)\n", d.blockId, d.x, d.y, d.z);

    // 3. Player / rigid-body collision: a sand block dropped directly onto the
    //    player's head must collide with the kinematic capsule and come to rest
    //    on top of it (or beside it) instead of falling straight through.
    {
        float testX = (float)(fx + 8);
        int gh = world.HeightAt((int)testX, (int)fz);
        player.pos = { testX + 0.5f, (float)gh + 2.0f, (float)fz + 0.5f };
        player.vel = { 0.0f, 0.0f, 0.0f };
        for (int i = 0; i < 120; i++) { physics.Step(dt); player.Update(dt, noInput); }

        float feetY = player.pos.y;
        float headTop = feetY + player.height;
        int bx = (int)floorf(player.pos.x);
        int by = (int)floorf(headTop) + 2;
        int bz = (int)floorf(player.pos.z);
        world.SetBlock(bx, by, bz, B_Sand);
        world.AfterBlockEdit(bx, by, bz);

        float minBottom = 1e9f;
        float finalX = 0.0f, finalY = 0.0f;
        for (int i = 0; i < 300; i++) {
            physics.Step(dt);
            player.Update(dt, noInput);
            physics.GatherDynamicBlocks(dyn);
            for (auto& d : dyn) {
                if (d.blockId == B_Sand && fabsf(d.x - (bx + 0.5f)) < 1.0f && fabsf(d.z - (bz + 0.5f)) < 1.0f) {
                    if (d.y - 0.5f < minBottom) minBottom = d.y - 0.5f;
                    finalX = d.x; finalY = d.y;
                }
            }
        }

        fprintf(stdout, "[selftest] head-drop: feet=%.2f head=%.2f sand-min-bottom=%.2f sand-final=(%.2f,%.2f)\n",
                feetY, headTop, minBottom, finalX, finalY);
        // The block collided (did not pass through) iff its bottom never dropped
        // below the head by a significant margin. On collision it rests at ~head
        // height; pass-through lands it on the ground at ~feet height.
        bool passedThrough = minBottom < headTop - 0.5f;
        fprintf(stdout, "[selftest] head-drop passed-through=%d\n", passedThrough ? 1 : 0);
    }

    // 4. Goal: the player pushes a settled dynamic block by walking into it.
    {
        int sx = 40;
        int sz = (int)fz;
        int gh = world.HeightAt(sx, sz);
        world.SetBlock(sx, gh + 2, sz, B_Sand);
        world.AfterBlockEdit(sx, gh + 2, sz);
        for (int i = 0; i < 120; i++) { physics.Step(dt); player.Update(dt, noInput); }

        // Find the settled sand block near its spawn column.
        b3BodyId blk = b3_nullBodyId;
        for (auto& d : physics.Dynamics()) {
            if (d.blockId == B_Sand) {
                b3Vec3 bp = b3Body_GetPosition(d.body);
                if (fabsf(bp.x - (sx + 0.5f)) < 2.0f && fabsf(bp.z - (sz + 0.5f)) < 2.0f) blk = d.body;
            }
        }
        if (b3Body_IsValid(blk)) {
            // Park the block at a known spot, then stand to its -X side and walk +X.
            b3Body_SetTransform(blk, b3Pos{ (float)sx + 0.5f, (float)gh + 2.0f, (float)sz + 0.5f }, b3Quat_identity);
            b3Body_SetLinearVelocity(blk, b3Vec3_zero);
            for (int i = 0; i < 60; i++) { physics.Step(dt); player.Update(dt, noInput); }
            float startX = b3Body_GetPosition(blk).x;

            player.pos = { (float)sx - 2.0f, (float)gh + 2.0f, (float)sz + 0.5f };
            player.vel = { 0.0f, 0.0f, 0.0f };
            player.yaw = (float)(M_PI / 2.0);
            player.pitch = 0.0f;
            player.flying = false;
            for (int i = 0; i < 30; i++) { physics.Step(dt); player.Update(dt, noInput); }

            InputState walk;
            walk.w = true;
            for (int i = 0; i < 180; i++) { physics.Step(dt); player.Update(dt, walk); }

            float endX = b3Body_GetPosition(blk).x;
            fprintf(stdout, "[selftest] walk-push: sand x %.2f -> %.2f (delta %.2f) player x=%.2f\n",
                    startX, endX, endX - startX, player.pos.x);
        }
    }

    // 5. Portals: build two walls, place free-standing portals a short distance
    //    in front of each wall's -X face (blue on wall A, orange on wall B), then
    //    fly the player through the blue portal and confirm they emerge near the
    //    orange portal. Also launch a sand block through the blue portal.
    {
        int gz = 40;
        int wy = 100;                 // floating, far above terrain
        int ax = 60, bx2 = 72;        // the two walls

        auto buildWall = [&](int wx) {
            for (int dy = -1; dy <= 1; dy++)
                for (int dz = -1; dz <= 1; dz++)
                    world.SetBlock(wx, wy + dy, gz + dz, B_Stone);
        };
        buildWall(ax);
        buildWall(bx2);

        // Place the blue portal on wall A's west (-X) face, and the orange portal
        // on wall B's EAST (+X) face, so the player walks +X through blue and
        // emerges facing +X (out the far side of wall B), walking clear.
        float3 nBlue = { -1.0f, 0.0f, 0.0f };
        float3 nOrange = { 1.0f, 0.0f, 0.0f };
        float3 cBlue   = { (float)ax - 0.05f, (float)wy + 0.9f, (float)gz + 0.5f };
        float3 cOrange = { (float)bx2 + 1.0f + 0.05f, (float)wy + 0.9f, (float)gz + 0.5f };
        bool pb = portals.Place(PC_Blue, cBlue, nBlue);
        bool po = portals.Place(PC_Orange, cOrange, nOrange);
        fprintf(stdout, "[selftest] portal place: blue=%d orange=%d\n", pb ? 1 : 0, po ? 1 : 0);

        // Fly the player into the blue portal.
        player.flying = true;
        player.pos = { (float)ax - 4.0f, (float)wy + 0.5f, (float)gz + 0.5f };
        player.vel = { 0.0f, 0.0f, 0.0f };
        player.yaw = (float)(M_PI / 2.0);   // face +X toward the blue portal
        player.pitch = 0.0f;

        for (int i = 0; i < 5; i++) {
            physics.Step(dt);
            player.Update(dt, noInput);
            portals.UpdatePlayer(player);
            portals.UpdateDynamics(physics);
        }
        float beforeX = player.pos.x;

        InputState walk;
        walk.w = true;
        for (int i = 0; i < 240; i++) {
            physics.Step(dt);
            player.Update(dt, walk);
            portals.UpdatePlayer(player);
            portals.UpdateDynamics(physics);
        }
        float3 fwd = player.Forward();
        fprintf(stdout, "[selftest] portal player: before=%.2f after=%.2f fwd=(%.2f,%.2f,%.2f) [walked +X clear=%d]\n",
                beforeX, player.pos.x, fwd.x, fwd.y, fwd.z, player.pos.x > (float)bx2 + 4.0f ? 1 : 0);

        // Launch a sand block through the blue portal.
        {
            int bx = ax - 2, by = wy, bz = gz;
            world.SetBlock(bx, by, bz, B_Sand);
            world.AfterBlockEdit(bx, by, bz);
            b3BodyId sb = b3_nullBodyId;
            for (auto& d : physics.Dynamics()) {
                b3Vec3 p = b3Body_GetPosition(d.body);
                if (d.blockId == B_Sand && fabsf(p.x - (bx + 0.5f)) < 1.0f) { sb = d.body; break; }
            }
            if (b3Body_IsValid(sb)) {
                b3Body_SetTransform(sb, b3Pos{ (float)bx + 0.5f, (float)by + 0.5f, (float)bz + 0.5f }, b3Quat_identity);
                b3Body_SetLinearVelocity(sb, b3Vec3{ 40.0f, 0.0f, 0.0f });
                b3Body_SetAwake(sb, true);
                bool blockTeleported = false;
                for (int i = 0; i < 30; i++) {
                    physics.Step(dt);
                    player.Update(dt, noInput);
                    portals.UpdatePlayer(player);
                    portals.UpdateDynamics(physics);
                    b3Vec3 p2 = b3Body_GetPosition(sb);
                    if (fabsf(p2.x - (float)bx2) < 3.0f) blockTeleported = true;
                }
                b3Vec3 fbp = b3Body_GetPosition(sb);
                fprintf(stdout, "[selftest] portal block: final=(%.2f,%.2f) teleported=%d\n",
                        fbp.x, fbp.y, blockTeleported ? 1 : 0);
            }
        }
    }

    // 6. Floor portals: two floating platforms, a blue portal on platform A's
    //    top face and an orange one on platform B's top face. The player stands
    //    on A, falls through the blue floor portal, and must emerge STANDING on
    //    platform B (not dropped through/under the floor).
    {
        int gz = 24;
        int wy = 90;                 // floating, far above terrain
        int ax = 40, bx2 = 56;       // the two platform columns

        auto buildPlatform = [&](int wx) {
            for (int dz = -1; dz <= 1; dz++)
                world.SetBlock(wx, wy, gz + dz, B_Stone);   // single-top platform
        };
        buildPlatform(ax);
        buildPlatform(bx2);

        // Floor portals: normal +Y, center flush on the top face.
        float3 nUp = { 0.0f, 1.0f, 0.0f };
        float3 cBlue   = { (float)ax  + 0.5f, (float)wy + 1.0f + 0.05f, (float)gz + 0.5f };
        float3 cOrange = { (float)bx2 + 0.5f, (float)wy + 1.0f + 0.05f, (float)gz + 0.5f };
        portals.ClearAll();
        portals.Place(PC_Blue, cBlue, nUp);
        portals.Place(PC_Orange, cOrange, nUp);

        // Stand the player just above platform A's blue floor portal.
        player.flying = false;
        player.pos = { (float)ax + 0.5f, (float)wy + 2.2f, (float)gz + 0.5f };
        player.vel = { 0.0f, -2.0f, 0.0f };
        player.yaw = (float)(M_PI / 2.0);
        player.pitch = 0.0f;

        for (int i = 0; i < 5; i++) { physics.Step(dt); player.Update(dt, noInput); portals.UpdatePlayer(player); portals.UpdateDynamics(physics); }
        for (int i = 0; i < 120; i++) { physics.Step(dt); player.Update(dt, noInput); portals.UpdatePlayer(player); portals.UpdateDynamics(physics); }

        bool onB = fabsf(player.pos.x - ((float)bx2 + 0.5f)) < 2.0f;
        float feetVsFloor = player.pos.y - (float)(wy + 1);
        fprintf(stdout, "[selftest] portal floor: feet=%.2f vsBfloor=%.2f onB=%d (feet should be ~0, NOT below -0.5)\n",
                player.pos.y, feetVsFloor, onB ? 1 : 0);
    }

    fprintf(stdout, "[selftest] done\n");
}

int App::Run() {
    if (selftestMode) {
        RunSelfTest();
        return 0;
    }
    if (portalShotMode) {
        RunPortalShot();
        return 0;
    }
    if (screenshotMode) {
        RunScreenshot();
        return 0;
    }

    MSG msg = {};
    while (running) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) { running = false; break; }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!running) break;
        Tick();
    }
    return 0;
}

LRESULT CALLBACK App::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    // Give ImGui first chance at the message (mouse/keyboard/cursor handling).
    if (s_app && s_app->debugUI.WndProcHandler(hwnd, msg, wParam, lParam))
        return true;

    switch (msg) {
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    case WM_ACTIVATE:
        if (s_app) {
            if (LOWORD(wParam) != WA_INACTIVE) s_app->CaptureMouse();
            else s_app->ReleaseMouse();
        }
        return 0;
    case WM_SETFOCUS:
        if (s_app) s_app->CaptureMouse();
        return 0;
    case WM_KILLFOCUS:
        if (s_app) s_app->ReleaseMouse();
        return 0;
    case WM_MOVE:
        if (s_app && s_app->mouseCaptured) s_app->ReclipCursor();
        return 0;
    case WM_SIZE:
        if (s_app && g_gpu.device && wParam != SIZE_MINIMIZED) {
            g_gpu.Resize(LOWORD(lParam), HIWORD(lParam));
            s_app->width = LOWORD(lParam);
            s_app->height = HIWORD(lParam);
        }
        if (s_app && s_app->mouseCaptured) s_app->ReclipCursor();
        return 0;
    case WM_INPUT: {
        UINT size = 0;
        GetRawInputData((HRAWINPUT)lParam, RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER));
        if (size > 0 && size <= sizeof(RAWINPUT)) {
            RAWINPUT raw;
            if (GetRawInputData((HRAWINPUT)lParam, RID_INPUT, &raw, &size, sizeof(RAWINPUTHEADER)) == size) {
                if (raw.header.dwType == RIM_TYPEMOUSE && s_app) {
                    s_app->OnRawMouse(raw.data.mouse.lLastX, raw.data.mouse.lLastY);
                }
            }
        }
        return 0;
    }
    case WM_MOUSEWHEEL:
        if (s_app) s_app->OnWheel(GET_WHEEL_DELTA_WPARAM(wParam));
        return 0;
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
        // Perf panel is open with the cursor visible: a click outside ImGui
        // returns the mouse to gameplay while the panel stays on screen.
        // Clicks on the panel itself stay in UI mode (e.g. hovering/clicking
        // the panel keeps the cursor free).
        if (s_app && s_app->showPerfPanel && s_app->perfPanelUiMouse &&
            !s_app->showSettings && !s_app->debugUI.WantCaptureMouse()) {
            s_app->perfPanelUiMouse = false;
            // Consume this click so it doesn't immediately break/place a block
            // on the first frame after the mouse is recaptured.
            s_app->prevL = true;
            s_app->prevR = true;
            s_app->UpdateMouseCapture();
        }
        return 0;
    case WM_KEYDOWN:
        // The loading screen owns the keyboard; ignore gameplay toggles.
        if (s_app && s_app->loading) return 0;
        // Only act on the initial press (ignore key auto-repeat, bit 30).
        if (wParam == VK_ESCAPE && s_app && !(lParam & 0x40000000))
            s_app->TogglePerfPanel();
        else if (wParam == VK_F1 && s_app && !(lParam & 0x40000000))
            s_app->ToggleSettings();
        else if (wParam == VK_RETURN && s_app && !(lParam & 0x40000000))
            s_app->ToggleBorderlessFullscreen();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
