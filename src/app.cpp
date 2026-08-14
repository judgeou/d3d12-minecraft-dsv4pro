#include "app.h"
#include "noise.h"
#include "png.h"

static App* s_app = nullptr;

bool App::Init(HINSTANCE hInst, int nCmdShow, int width_, int height_,
               bool screenshotMode_, const char* screenshotPath_, uint32_t seed,
               float opacity) {
    width = width_;
    height = height_;
    screenshotMode = screenshotMode_;
    if (screenshotPath_) screenshotPath = screenshotPath_;
    s_app = this;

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

// ESC: release the mouse instead of quitting; press ESC again to re-capture.
void App::ToggleMouseCapture() {
    if (mouseCaptured) {
        mouseWanted = false;
        ReleaseMouse();
        CenterCursor();   // cursor reappears at the window center
    } else {
        mouseWanted = true;
        CaptureMouse();
    }
}

void App::Shutdown() {
    ReleaseMouse();
    if (g_gpu.device) g_gpu.WaitForGpuIdle();
}

void App::BuildScene(SceneState& sc) {
    mat4 view = player.ViewMatrix();
    float aspect = (float)width / (float)height;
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
    g_gpu.EndFrame();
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
            s_app->ToggleMouseCapture();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}
