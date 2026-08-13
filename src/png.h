#pragma once
#include "common.h"

// Minimal PNG writer (RGBA8, uncompressed deflate). No external dependencies.
bool WritePNG(const char* path, const uint8_t* rgba, int width, int height);
