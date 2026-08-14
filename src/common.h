#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <wrl/client.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <d3dcompiler.h>
#include <dxgiformat.h>
#include <dcomp.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdarg>
#include <math.h>
#include <vector>
#include <string>
#include <unordered_map>
#include <algorithm>
#include <memory>
#include <functional>

using Microsoft::WRL::ComPtr;

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// Append one line to error.log in the current working directory.
inline void LogError(const char* fmt, ...) {
    FILE* f = nullptr;
    if (fopen_s(&f, "error.log", "a") != 0 || !f) return;
    SYSTEMTIME st;
    GetLocalTime(&st);
    fprintf(f, "[%04d-%02d-%02d %02d:%02d:%02d] ",
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fflush(f);
    fclose(f);
}

inline void ThrowIfFailed(HRESULT hr, const char* what) {
    if (FAILED(hr)) {
        char sys[512] = "";
        FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                       nullptr, (DWORD)hr, 0, sys, sizeof(sys), nullptr);
        LogError("HRESULT 0x%08X failed at %s | %s",
                 (unsigned)hr, what, sys[0] ? sys : "(no system message)");
        char buf[512];
        snprintf(buf, sizeof(buf), "HRESULT 0x%08X failed at %s", (unsigned)hr, what);
        MessageBoxA(nullptr, buf, "Fatal error", MB_ICONERROR);
        ExitProcess(1);
    }
}

#define CHECK_HR(x) ThrowIfFailed((x), #x)

// Deterministic integer hash used by noise and world generation.
inline uint32_t Hash32(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}

inline uint32_t Hash32_2(uint32_t x, uint32_t y) {
    return Hash32(x * 0x9e3779b1U + y);
}

inline uint32_t Hash32_3(uint32_t x, uint32_t y, uint32_t z) {
    return Hash32(x * 0x9e3779b1U + y * 0x85ebca6bU + z);
}

// Convert integer lattice hash to a [0,1) float.
inline float HashF(uint32_t h) {
    return (float)(h & 0x00FFFFFFu) / (float)0x01000000;
}

template <typename T>
inline T Clamp(T v, T lo, T hi) { return v < lo ? lo : (v > hi ? hi : v); }

inline float Smoothstep(float t) { t = Clamp(t, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }
