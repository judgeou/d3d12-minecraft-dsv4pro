#include "debug_ui.h"
#include "d3d12_core.h"

#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx12.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace {

void FormatBytes(uint64_t bytes, char* buf, size_t bufSize) {
    if (bytes >= 1024ull * 1024 * 1024)
        snprintf(buf, bufSize, "%.2f GB", (double)bytes / (1024.0 * 1024.0 * 1024.0));
    else if (bytes >= 1024ull * 1024)
        snprintf(buf, bufSize, "%.2f MB", (double)bytes / (1024.0 * 1024.0));
    else if (bytes >= 1024ull)
        snprintf(buf, bufSize, "%.2f KB", (double)bytes / 1024.0);
    else
        snprintf(buf, bufSize, "%llu B", (unsigned long long)bytes);
}

} // namespace

void DebugUI::SrvAlloc(ImGui_ImplDX12_InitInfo* info,
                       D3D12_CPU_DESCRIPTOR_HANDLE* outCpu,
                       D3D12_GPU_DESCRIPTOR_HANDLE* outGpu) {
    DebugUI* self = (DebugUI*)info->UserData;
    int idx;
    if (!self->srvFreeList.empty()) {
        idx = self->srvFreeList.back();
        self->srvFreeList.pop_back();
    } else {
        idx = self->srvNextIndex++;
        if (idx >= kSrvHeapSize) idx = 0;   // exhaustively reused; never expected with a single font atlas
    }
    outCpu->ptr = self->srvCpuStart.ptr + (SIZE_T)idx * self->srvDescSize;
    outGpu->ptr = self->srvGpuStart.ptr + (UINT64)idx * self->srvDescSize;
}

void DebugUI::SrvFree(ImGui_ImplDX12_InitInfo* info,
                      D3D12_CPU_DESCRIPTOR_HANDLE cpu,
                      D3D12_GPU_DESCRIPTOR_HANDLE gpu) {
    DebugUI* self = (DebugUI*)info->UserData;
    int idx = (int)((cpu.ptr - self->srvCpuStart.ptr) / self->srvDescSize);
    if (idx >= 0 && idx < kSrvHeapSize) self->srvFreeList.push_back(idx);
}

bool DebugUI::Init(HWND hwnd) {
    if (initialized) return true;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;   // don't write/read imgui.ini

    // Load a CJK-capable system font so the Chinese labels render correctly.
    // Falls back to the embedded font if none of the usual candidates exist.
    {
        const char* candidates[] = {
            "C:/Windows/Fonts/msyh.ttc",
            "C:/Windows/Fonts/msyh.ttf",
            "C:/Windows/Fonts/simhei.ttf",
            "C:/Windows/Fonts/simsun.ttc",
            "C:/Windows/Fonts/Deng.ttf",
        };
        for (const char* path : candidates) {
            if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) continue;
            if (io.Fonts->AddFontFromFileTTF(path, 16.0f)) break;
        }
    }

    ImGui::StyleColorsDark();

    if (!ImGui_ImplWin32_Init(hwnd)) {
        ImGui::DestroyContext();
        return false;
    }

    // Shader-visible descriptor heap for ImGui's font/atlas SRV(s).
    D3D12_DESCRIPTOR_HEAP_DESC heapDesc = {};
    heapDesc.NumDescriptors = kSrvHeapSize;
    heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    heapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (FAILED(g_gpu.device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&srvHeap)))) {
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        return false;
    }
    srvDescSize = g_gpu.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    srvCpuStart = srvHeap->GetCPUDescriptorHandleForHeapStart();
    srvGpuStart = srvHeap->GetGPUDescriptorHandleForHeapStart();
    srvNextIndex = 0;
    srvFreeList.clear();

    ImGui_ImplDX12_InitInfo initInfo = {};
    initInfo.Device = g_gpu.device.Get();
    initInfo.CommandQueue = g_gpu.queue.Get();
    initInfo.NumFramesInFlight = g_gpu.frameCount;
    initInfo.RTVFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
    initInfo.DSVFormat = DXGI_FORMAT_D32_FLOAT;
    initInfo.SrvDescriptorHeap = srvHeap.Get();
    initInfo.SrvDescriptorAllocFn = &DebugUI::SrvAlloc;
    initInfo.SrvDescriptorFreeFn = &DebugUI::SrvFree;
    initInfo.UserData = this;

    if (!ImGui_ImplDX12_Init(&initInfo)) {
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        return false;
    }

    initialized = true;
    return true;
}

void DebugUI::Shutdown() {
    if (!initialized) return;
    ImGui_ImplDX12_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    srvHeap.Reset();
    initialized = false;
}

bool DebugUI::WndProcHandler(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (!initialized) return false;
    return ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam) != 0;
}

bool DebugUI::WantCaptureMouse() const {
    if (!initialized || ImGui::GetCurrentContext() == nullptr) return false;
    return ImGui::GetIO().WantCaptureMouse;
}

void DebugUI::NewFrame(float frameTimeMs) {
    if (!initialized) return;
    ImGui_ImplWin32_NewFrame();
    ImGui_ImplDX12_NewFrame();
    ImGui::NewFrame();

    history.push_back(frameTimeMs);
    if ((int)history.size() > kHistorySize) history.erase(history.begin());
}

void DebugUI::DrawLoading(float progress, int generated, int totalGen,
                          int meshed, int totalMeshable) {
    if (!initialized) return;

    ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::Begin("##LoadingScreen", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                 ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
                 ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoInputs |
                 ImGuiWindowFlags_NoBackground);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 pos = ImGui::GetWindowPos();
    ImVec2 size = ImGui::GetWindowSize();
    ImVec2 center(pos.x + size.x * 0.5f, pos.y + size.y * 0.5f);

    // Friendly dark-blue background with a subtle center glow.
    dl->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), IM_COL32(12, 16, 24, 255));
    dl->AddCircleFilled(center, size.y * 0.42f, IM_COL32(34, 44, 64, 255), 96);
    dl->AddCircleFilled(center, size.y * 0.30f, IM_COL32(26, 34, 50, 255), 96);

    const char* title = "Minecraft (D3D12)";
    ImVec2 titleSize = ImGui::CalcTextSize(title);
    dl->AddText(ImVec2(center.x - titleSize.x * 0.5f, pos.y + size.y * 0.30f),
                IM_COL32(240, 240, 245, 255), title);

    const char* subtitle = "\xe6\xad\xa3\xe5\x9c\xa8\xe7\x94\x9f\xe6\x88\x90\xe4\xb8\x96\xe7\x95\x8c\xef\xbc\x8c\xe8\xaf\xb7\xe7\xa8\x8d\xe5\x80\x99..."; // UTF-8 "正在生成世界，请稍候..."
    ImVec2 subSize = ImGui::CalcTextSize(subtitle);
    dl->AddText(ImVec2(center.x - subSize.x * 0.5f, pos.y + size.y * 0.40f),
                IM_COL32(180, 190, 205, 255), subtitle);

    // Progress bar.
    float barW = size.x * 0.56f;
    float barH = 16.0f;
    if (barW < 120.0f) barW = 120.0f;
    ImVec2 barMin(center.x - barW * 0.5f, pos.y + size.y * 0.53f);
    ImVec2 barMax(center.x + barW * 0.5f, barMin.y + barH);
    float p = progress < 0.0f ? 0.0f : (progress > 1.0f ? 1.0f : progress);
    dl->AddRectFilled(barMin, barMax, IM_COL32(255, 255, 255, 22), 8.0f);
    dl->AddRectFilled(barMin, ImVec2(barMin.x + barW * p, barMax.y), IM_COL32(94, 190, 94, 255), 8.0f);
    dl->AddRect(barMin, barMax, IM_COL32(255, 255, 255, 46), 8.0f, 0, 1.0f);

    char pct[32];
    snprintf(pct, sizeof(pct), "%.0f%%", p * 100.0f);
    ImVec2 pctSize = ImGui::CalcTextSize(pct);
    dl->AddText(ImVec2(center.x - pctSize.x * 0.5f, barMin.y + barH + 10.0f),
                IM_COL32(235, 235, 240, 255), pct);

    char counts[160];
    snprintf(counts, sizeof(counts), "\xe5\x9c\xb0\xe5\xbd\xa2  %d / %d      \xe7\xbd\x91\xe6\xa0\xbc  %d / %d",
             generated, totalGen, meshed, totalMeshable);
    ImVec2 countsSize = ImGui::CalcTextSize(counts);
    dl->AddText(ImVec2(center.x - countsSize.x * 0.5f, barMin.y + barH + 36.0f),
                IM_COL32(165, 175, 190, 255), counts);

    ImGui::End();
}

void DebugUI::Draw(const DebugStats& s) {
    if (!initialized) return;

    ImGui::SetNextWindowPos(ImVec2(10.0f, 10.0f), ImGuiCond_FirstUseEver);
    ImGui::Begin("性能面板 Performance", nullptr,
                 ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize |
                 ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize);

    ImGui::Text("点击面板外恢复游戏控制");
    ImGui::Text("ESC: 切换鼠标 / 关闭面板");
    ImGui::Separator();

    // --- Timing ---
    ImGui::TextColored(ImVec4(0.4f, 0.9f, 1.0f, 1.0f), "帧时间 / 帧率");
    ImGui::Text("帧率 FPS:      %.1f", s.fps);
    ImGui::Text("帧时间:        %.3f ms", s.frameTimeMs);

    float mn = 1e9f, mx = 0.0f, sum = 0.0f;
    for (float v : history) {
        if (v < mn) mn = v;
        if (v > mx) mx = v;
        sum += v;
    }
    if (history.empty()) mn = mx = 0.0f;
    float avg = history.empty() ? 0.0f : sum / (float)history.size();
    ImGui::Text("平均/最小/最大: %.2f / %.2f / %.2f ms", avg, mn, mx);

    char overlay[32];
    snprintf(overlay, sizeof(overlay), "%.2f ms", s.frameTimeMs);
    float plotMax = mx * 1.2f;
    if (plotMax < 2.0f) plotMax = 2.0f;
    ImGui::PlotLines("##frameTime", history.data(), (int)history.size(), 0,
                     overlay, 0.0f, plotMax, ImVec2(0.0f, 64.0f));

    ImGui::Separator();

    // --- Draw calls ---
    ImGui::TextColored(ImVec4(0.4f, 0.9f, 1.0f, 1.0f), "绘制调用 Draw Calls");
    ImGui::Text("天空:          %d", s.skyDrawCalls);
    ImGui::Text("世界(区块):    %d", s.worldDrawCalls);
    ImGui::Text("方块高亮:      %d", s.highlightDrawCalls);
    ImGui::Text("UI(准星/快捷栏): %d", s.uiDrawCalls);
    ImGui::Text("ImGui:         %d", s.imguiDrawCalls);
    ImGui::Text("总计:          %d", s.totalDrawCalls);

    ImGui::Separator();

    // --- Streaming ---
    ImGui::TextColored(ImVec4(0.4f, 0.9f, 1.0f, 1.0f), "流送队列 Streaming");
    ImGui::Text("渲染距离:      %d 区块", s.renderDistance);
    ImGui::Text("已加载区块:    %d", s.chunksLoaded);
    ImGui::Text("已生成地形:    %d", s.chunksGenerated);
    ImGui::Text("已构建网格:    %d", s.chunksMeshed);
    ImGui::Text("待构建(脏):    %d", s.chunksDirty);
    ImGui::Text("构建队列(就绪): %d", s.meshBuildQueue);
    ImGui::Text("本帧生成:      %d", s.chunksGeneratedThisFrame);
    ImGui::Text("本帧构建网格:  %d", s.meshesBuiltThisFrame);

    ImGui::Separator();

    // --- Uploads ---
    char buf[64];
    ImGui::TextColored(ImVec4(0.4f, 0.9f, 1.0f, 1.0f), "上传统计 Upload");
    ImGui::Text("本帧上传:      %u 次", s.uploadsThisFrame);
    FormatBytes(s.bytesUploadedThisFrame, buf, sizeof(buf));
    ImGui::Text("本帧字节:      %s", buf);
    ImGui::Text("累计上传:      %llu 次", (unsigned long long)s.totalUploads);
    FormatBytes(s.totalBytesUploaded, buf, sizeof(buf));
    ImGui::Text("累计字节:      %s", buf);

    ImGui::Separator();

    // --- Geometry ---
    ImGui::TextColored(ImVec4(0.4f, 0.9f, 1.0f, 1.0f), "几何 Geometry");
    ImGui::Text("总顶点:        %llu", (unsigned long long)s.totalVertices);
    ImGui::Text("总索引:        %llu", (unsigned long long)s.totalIndices);

    ImGui::Separator();

    // --- Player ---
    ImGui::TextColored(ImVec4(0.4f, 0.9f, 1.0f, 1.0f), "玩家 Player");
    ImGui::Text("位置:          (%.1f, %.1f, %.1f)", s.playerX, s.playerY, s.playerZ);
    ImGui::Text("区块:          (%d, %d)", s.playerChunkX, s.playerChunkZ);
    ImGui::Text("昼夜时间:      %.2f", s.dayTime);

    ImGui::End();
}

void DebugUI::DrawSettings(float& renderScale, int& msaa, float& gravityGunOffsetX, float& gravityGunOffsetY,
                           float& gravityGunYaw, float& gravityGunPitch, float& gravityGunRoll,
                           float& gravityGunHoldOffsetX, float& gravityGunHoldOffsetY,
                           float& portalGunOffsetX, float& portalGunOffsetY,
                           float& portalGunYaw, float& portalGunPitch, float& portalGunRoll,
                           float& portalGunScale,
                           float& heldBlockOffsetX, float& heldBlockOffsetY,
                           float& heldBlockYaw, float& heldBlockPitch, float& heldBlockRoll,
                           float& heldBlockScale) {
    if (!initialized) return;

    ImGui::SetNextWindowPos(ImVec2(10.0f, 10.0f), ImGuiCond_FirstUseEver);
    ImGui::Begin("游戏设置 Settings", nullptr,
                 ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_AlwaysAutoResize);

    ImGui::Text("按 F1 关闭设置");
    ImGui::Separator();

    ImGui::TextColored(ImVec4(0.4f, 0.9f, 1.0f, 1.0f), "渲染分辨率 Render Resolution");

    float scalePct = renderScale * 100.0f;
    if (ImGui::SliderFloat("渲染缩放", &scalePct, 25.0f, 200.0f, "%.0f%%"))
        renderScale = scalePct / 100.0f;

    UINT w = g_gpu.width, h = g_gpu.height;
    UINT rw = (UINT)std::max(1, (int)lroundf((float)w * renderScale));
    UINT rh = (UINT)std::max(1, (int)lroundf((float)h * renderScale));
    ImGui::Text("窗口分辨率: %u x %u", w, h);
    ImGui::Text("渲染分辨率: %u x %u", rw, rh);

    const char* mode = renderScale > 1.0001f ? "超采样 (高于窗口)"
                     : (renderScale < 0.9999f ? "降采样 (低于窗口)" : "原生");
    ImGui::Text("模式: %s", mode);

    if (ImGui::Button("重置为 100%")) renderScale = 1.0f;

    ImGui::Separator();
    ImGui::TextColored(ImVec4(0.4f, 0.9f, 1.0f, 1.0f), "MSAA 抗锯齿");
    const char* msaaItems[] = { "关闭 (1x)", "2x MSAA", "4x MSAA", "8x MSAA" };
    int msaaIndex = (msaa >= 8) ? 3 : (msaa >= 4) ? 2 : (msaa >= 2) ? 1 : 0;
    if (ImGui::Combo("MSAA", &msaaIndex, msaaItems, 4)) {
        msaa = (msaaIndex == 3) ? 8 : (msaaIndex == 2) ? 4 : (msaaIndex == 1) ? 2 : 1;
    }
    if (msaa > 1 && (UINT)msaa != g_gpu.msaaCount)
        ImGui::TextColored(ImVec4(1.0f, 0.7f, 0.3f, 1.0f), "应用后将在下一帧生效");
    ImGui::TextWrapped("MSAA 在渲染分辨率基础上进行多重采样，边缘更平滑。");

    ImGui::Separator();
    ImGui::TextWrapped("渲染分辨率独立于窗口分辨率：低于 100%% 可提升帧率，高于 100%% 进行超采样以提升画质。");

    ImGui::Separator();
    ImGui::TextColored(ImVec4(0.4f, 0.9f, 1.0f, 1.0f), "重力枪模型 Gravity Gun");
    ImGui::SliderFloat("左右位置", &gravityGunOffsetX, -3.00f, 3.00f, "%.2f");
    ImGui::SliderFloat("上下位置", &gravityGunOffsetY, -3.00f, 3.00f, "%.2f");
    ImGui::Separator();
    ImGui::SliderFloat("旋转 偏航 Yaw", &gravityGunYaw, -360.0f, 360.0f, "%.1f");
    ImGui::SliderFloat("旋转 俯仰 Pitch", &gravityGunPitch, -180.0f, 180.0f, "%.1f");
    ImGui::SliderFloat("旋转 翻滚 Roll", &gravityGunRoll, -360.0f, 360.0f, "%.1f");
    ImGui::Separator();
    ImGui::TextColored(ImVec4(0.4f, 0.9f, 1.0f, 1.0f), "吸取方块 Hold Offset");
    ImGui::SliderFloat("吸取方块左右", &gravityGunHoldOffsetX, -3.00f, 3.00f, "%.2f");
    ImGui::SliderFloat("吸取方块上下", &gravityGunHoldOffsetY, -3.00f, 3.00f, "%.2f");
    if (ImGui::Button("重置重力枪位置/旋转/吸取偏移")) {
        gravityGunOffsetX = 0.0f;
        gravityGunOffsetY = 0.0f;
        gravityGunYaw = 0.0f;
        gravityGunPitch = 0.0f;
        gravityGunRoll = 0.0f;
        gravityGunHoldOffsetX = 0.69f;
        gravityGunHoldOffsetY = -0.34f;
    }

    ImGui::Separator();
    ImGui::TextColored(ImVec4(0.4f, 0.9f, 1.0f, 1.0f), "传送门枪模型 Portal Gun");
    ImGui::SliderFloat("传送门枪左右", &portalGunOffsetX, -3.00f, 3.00f, "%.2f");
    ImGui::SliderFloat("传送门枪上下", &portalGunOffsetY, -3.00f, 3.00f, "%.2f");
    ImGui::Separator();
    ImGui::SliderFloat("传送门枪 Yaw", &portalGunYaw, -360.0f, 360.0f, "%.1f");
    ImGui::SliderFloat("传送门枪 Pitch", &portalGunPitch, -180.0f, 180.0f, "%.1f");
    ImGui::SliderFloat("传送门枪 Roll", &portalGunRoll, -360.0f, 360.0f, "%.1f");
    ImGui::Separator();
    ImGui::SliderFloat("传送门枪 Scale", &portalGunScale, 0.10f, 5.00f, "%.2f");
    if (ImGui::Button("重置传送门枪位置/旋转/缩放")) {
        portalGunOffsetX = 0.43f;
        portalGunOffsetY = -0.04f;
        portalGunYaw = 63.0f;
        portalGunPitch = 18.0f;
        portalGunRoll = 0.0f;
        portalGunScale = 0.5f;
    }

    ImGui::Separator();
    ImGui::TextColored(ImVec4(0.4f, 0.9f, 1.0f, 1.0f), "手持方块模型 Block");
    ImGui::SliderFloat("方块左右", &heldBlockOffsetX, -3.00f, 3.00f, "%.2f");
    ImGui::SliderFloat("方块上下", &heldBlockOffsetY, -3.00f, 3.00f, "%.2f");
    ImGui::Separator();
    ImGui::SliderFloat("方块 Yaw", &heldBlockYaw, -360.0f, 360.0f, "%.1f");
    ImGui::SliderFloat("方块 Pitch", &heldBlockPitch, -180.0f, 180.0f, "%.1f");
    ImGui::SliderFloat("方块 Roll", &heldBlockRoll, -360.0f, 360.0f, "%.1f");
    ImGui::Separator();
    ImGui::SliderFloat("方块 Scale", &heldBlockScale, 0.10f, 5.00f, "%.2f");
    if (ImGui::Button("重置方块位置/旋转/缩放")) {
        heldBlockOffsetX = 0.45f;
        heldBlockOffsetY = -0.12f;
        heldBlockYaw = 0.0f;
        heldBlockPitch = 0.0f;
        heldBlockRoll = 0.0f;
        heldBlockScale = 0.3f;
    }
    ImGui::TextWrapped("左右：负 = 左，正 = 右；上下：负 = 下，正 = 上。旋转单位：度。Scale: 1.0 = 默认。");
    ImGui::End();
}

void DebugUI::Render() {
    if (!initialized) return;
    ImGui::Render();

    ImDrawData* dd = ImGui::GetDrawData();
    lastImguiDrawCalls = 0;
    if (dd) {
        for (int i = 0; i < dd->CmdLists.Size; i++)
            lastImguiDrawCalls += dd->CmdLists[i]->CmdBuffer.Size;
    }
    if (!dd || dd->DisplaySize.x <= 0.0f || dd->DisplaySize.y <= 0.0f) return;

    ID3D12DescriptorHeap* heaps[] = { srvHeap.Get() };
    g_gpu.cmdList->SetDescriptorHeaps(1, heaps);
    ImGui_ImplDX12_RenderDrawData(dd, g_gpu.cmdList.Get());
}
