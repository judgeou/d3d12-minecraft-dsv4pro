#pragma once
#include "common.h"

// Deterministic value-noise + fractal brownian motion. Pure functions of
// their inputs (plus a global seed), so terrain is reproducible.
namespace noise {
    void SetSeed(uint32_t seed);
    float Value2(float x, float y);
    float Value3(float x, float y, float z);
    float Fbm2(float x, float y, int octaves);
    float Fbm3(float x, float y, float z, int octaves);
}
