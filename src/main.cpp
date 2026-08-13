#include "app.h"

// Command line: [--screenshot out.png] [--width N] [--height N] [--seed N]
int main() {
    HINSTANCE hInst = GetModuleHandleW(nullptr);
    int nCmdShow = SW_SHOW;
    int width = 1280, height = 720;
    uint32_t seed = 1337;
    bool screenshot = false;
    const char* shotPath = nullptr;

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
        } else if (args[a] == "--width" && a + 1 < args.size()) {
            width = atoi(args[++a].c_str());
        } else if (args[a] == "--height" && a + 1 < args.size()) {
            height = atoi(args[++a].c_str());
        } else if (args[a] == "--seed" && a + 1 < args.size()) {
            seed = (uint32_t)strtoul(args[++a].c_str(), nullptr, 10);
        }
    }

    App app;
    if (!app.Init(hInst, nCmdShow, width, height, screenshot, shotPath, seed)) {
        MessageBoxA(nullptr, "Failed to initialize the application.", "Error", MB_ICONERROR);
        return 1;
    }
    int rc = app.Run();
    app.Shutdown();
    return rc;
}
