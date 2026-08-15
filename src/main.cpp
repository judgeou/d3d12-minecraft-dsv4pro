#include "app.h"

// Command line: [--screenshot out.png] [--selftest] [--width N] [--height N] [--seed N] [--opacity F] [--render-scale F]
int main() {
    HINSTANCE hInst = GetModuleHandleW(nullptr);
    int nCmdShow = SW_SHOW;
    int width = 1280, height = 720;
    uint32_t seed = 1337;
    bool screenshot = false;
    bool selftest = false;
    bool portaltest = false;
    const char* shotPath = nullptr;
    float opacity = 1.0f;   // default opaque (same as before); --opacity 0.0=transparent .. 1.0=opaque
    float renderScale = 1.0f;   // 0.25 .. 2.0 of the window resolution

    std::string cmd = GetCommandLineA();
    // Tokenize.
    std::vector<std::string> args;
    size_t i = 0;
    while (i < cmd.size()) {
        while (i < cmd.size() && cmd[i] == ' ') i++;
        size_t start = i;
        while (i < cmd.size() && cmd[i] != ' ') i++;
        if (i > start) args.push_back(cmd.substr(start, i - start));
    }

    for (size_t a = 1; a < args.size(); a++) {
        if (args[a] == "--screenshot" && a + 1 < args.size()) {
            screenshot = true;
            shotPath = args[++a].c_str();
        } else if (args[a] == "--selftest") {
            selftest = true;
        } else if (args[a] == "--portaltest" && a + 1 < args.size()) {
            portaltest = true;
            shotPath = args[++a].c_str();
        } else if (args[a] == "--width" && a + 1 < args.size()) {
            width = atoi(args[++a].c_str());
        } else if (args[a] == "--height" && a + 1 < args.size()) {
            height = atoi(args[++a].c_str());
        } else if (args[a] == "--seed" && a + 1 < args.size()) {
            seed = (uint32_t)strtoul(args[++a].c_str(), nullptr, 10);
        } else if (args[a] == "--opacity" && a + 1 < args.size()) {
            opacity = (float)atof(args[++a].c_str());
        } else if (args[a] == "--render-scale" && a + 1 < args.size()) {
            renderScale = (float)atof(args[++a].c_str());
        }
    }

    App app;
    if (!app.Init(hInst, nCmdShow, width, height, screenshot, shotPath, seed, opacity, renderScale, selftest, portaltest)) {
        LogError("App::Init failed (see earlier entries for the specific cause)");
        MessageBoxA(nullptr, "Failed to initialize the application.", "Error", MB_ICONERROR);
        return 1;
    }
    int rc = app.Run();
    app.Shutdown();
    return rc;
}
