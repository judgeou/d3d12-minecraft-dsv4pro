#include "app.h"
#include "noise.h"
#include "png.h"

static App* s_app = nullptr;

bool App::Init(HINSTANCE hInst, int nCmdShow, int width_, int height_,
               bool screenshotMode_, const char* screenshotPath_, uint32_t seed,
               float opacity, float renderScale_) {
    width = width_;
    height = height_;
    screenshotMode = screenshotMode_;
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
// While any UI window is open the cursor is released; closing the last one
// re-captures the mouse and resumes gameplay.
void App::TogglePerfPanel() {
    showPerfPanel = !showPerfPanel;
    UpdateMouseCapture();
    if (showPerfPanel) CenterCursor();   // cursor reappears at the window center
}

void App::ToggleSettings() {
    showSettings = !showSettings;
    UpdateMouseCapture();
    if (showSettings) CenterCursor();
}

void App::UpdateMouseCapture() {
    if (showPerfPanel || showSettings) {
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
    ComputeSky(dayTime, sc);
    sc.fogEnd = (world.renderDistance - 1) * CHUNK_X * 0.85f;
    sc.fogStart = sc.fogEnd * 0.25f;
}

void App::HandleInput() {
    input = InputState();

    // While a UI window (perf panel / settings) is open the cursor is free and
    // the game ignores input (the world keeps streaming, so panels read live values).
    if (showPerfPanel || showSettings) {
        auto keyDown = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
        mouseDX = 0; mouseDY = 0;
        wheelDelta = 0;
        prevL = keyDown(VK_LBUTTON);
        prevR = keyDown(VK_RBUTTON);
        prevF = keyDown('F');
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
    input.flyToggle = curF && !prevF;
    prevF = curF;

    input.mouseDX = mouseCaptured ? mouseDX : 0;
    input.mouseDY = mouseCaptured ? mouseDY : 0;
    mouseDX = 0; mouseDY = 0;

    input.hotbarDelta = wheelDelta;
    wheelDelta = 0;

    // Hotbar selection via number keys.
    for (int i = 0; i < 9; i++) {
        if (keyDown('1' + i)) hotbarSlot = i;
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

    HandleInput();

    if (input.flyToggle) player.flying = !player.flying;
    if (input.hotbarDelta != 0) {
        hotbarSlot = (hotbarSlot - input.hotbarDelta / 120) % 9;
        if (hotbarSlot < 0) hotbarSlot += 9;
    }

    // Mouse look.
    const float sens = 0.0024f;
    player.yaw += input.mouseDX * sens;
    player.pitch -= input.mouseDY * sens;
    player.pitch = Clamp(player.pitch, -1.55f, 1.55f);

    player.Update(dt, input);

    int pcx = (int)floorf(player.pos.x / CHUNK_X);
    int pcz = (int)floorf(player.pos.z / CHUNK_Z);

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

    g_gpu.BeginFrame();
    world.Update(pcx, pcz);

    // Block interaction.
    HitResult hit = player.Raycast(6.0f);
    if (input.breakL && hit.hit) {
        world.SetBlock(hit.x, hit.y, hit.z, B_Air);
        hit = player.Raycast(6.0f);
    }
    if (input.placeR && hit.hit) {
        int px = hit.x + hit.nx, py = hit.y + hit.ny, pz = hit.z + hit.nz;
        uint8_t blk = hotbar[hotbarSlot];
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
        }
    }

    // Day/night cycle (about 2 minutes per full day).
    dayTime += dt / 120.0f;
    if (dayTime >= 1.0f) dayTime -= 1.0f;

    SceneState sc;
    BuildScene(sc);

    renderer.Render(world, sc, hit, hotbarSlot, hotbar, 9);

    // Dear ImGui performance panel, drawn on top of the scene.
    DebugStats stats;
    GatherStats(stats, dt * 1000.0f);
    debugUI.NewFrame(dt * 1000.0f);
    if (showPerfPanel) debugUI.Draw(stats);
    if (showSettings) debugUI.DrawSettings(renderScale);
    debugUI.Render();

    g_gpu.EndFrame();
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

    renderer.Render(world, sc, hit, hotbarSlot, hotbar, 9);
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

int App::Run() {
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
    case WM_KEYDOWN:
        // Only act on the initial press (ignore key auto-repeat, bit 30).
        if (wParam == VK_ESCAPE && s_app && !(lParam & 0x40000000))
            s_app->TogglePerfPanel();
        else if (wParam == VK_F1 && s_app && !(lParam & 0x40000000))
            s_app->ToggleSettings();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
