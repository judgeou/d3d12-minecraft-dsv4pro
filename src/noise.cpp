#include "noise.h"

namespace noise {
    static uint32_t g_seed = 1337;

    void SetSeed(uint32_t seed) { g_seed = seed; }

    static inline float GradHash(uint32_t h) {
        return HashF(h) * 2.0f - 1.0f;
    }

    static inline float LerpN(float a, float b, float t) {
        return a + (b - a) * t;
    }

    // 2D value noise in [0,1].
    float Value2(float x, float y) {
        int xi = (int)floorf(x);
        int yi = (int)floorf(y);
        float xf = x - xi;
        float yf = y - yi;
        float u = Smoothstep(xf);
        float v = Smoothstep(yf);

        float n00 = HashF(Hash32_2((uint32_t)(xi + (int)g_seed), (uint32_t)(yi + (int)g_seed)));
        float n10 = HashF(Hash32_2((uint32_t)(xi + 1 + (int)g_seed), (uint32_t)(yi + (int)g_seed)));
        float n01 = HashF(Hash32_2((uint32_t)(xi + (int)g_seed), (uint32_t)(yi + 1 + (int)g_seed)));
        float n11 = HashF(Hash32_2((uint32_t)(xi + 1 + (int)g_seed), (uint32_t)(yi + 1 + (int)g_seed)));

        return LerpN(LerpN(n00, n10, u), LerpN(n01, n11, u), v);
    }

    float Value3(float x, float y, float z) {
        int xi = (int)floorf(x);
        int yi = (int)floorf(y);
        int zi = (int)floorf(z);
        float xf = x - xi;
        float yf = y - yi;
        float zf = z - zi;
        float u = Smoothstep(xf);
        float v = Smoothstep(yf);
        float w = Smoothstep(zf);

        int sx = (int)g_seed;
        float c000 = HashF(Hash32_3((uint32_t)(xi + sx), (uint32_t)(yi + sx), (uint32_t)(zi + sx)));
        float c100 = HashF(Hash32_3((uint32_t)(xi + 1 + sx), (uint32_t)(yi + sx), (uint32_t)(zi + sx)));
        float c010 = HashF(Hash32_3((uint32_t)(xi + sx), (uint32_t)(yi + 1 + sx), (uint32_t)(zi + sx)));
        float c110 = HashF(Hash32_3((uint32_t)(xi + 1 + sx), (uint32_t)(yi + 1 + sx), (uint32_t)(zi + sx)));
        float c001 = HashF(Hash32_3((uint32_t)(xi + sx), (uint32_t)(yi + sx), (uint32_t)(zi + 1 + sx)));
        float c101 = HashF(Hash32_3((uint32_t)(xi + 1 + sx), (uint32_t)(yi + sx), (uint32_t)(zi + 1 + sx)));
        float c011 = HashF(Hash32_3((uint32_t)(xi + sx), (uint32_t)(yi + 1 + sx), (uint32_t)(zi + 1 + sx)));
        float c111 = HashF(Hash32_3((uint32_t)(xi + 1 + sx), (uint32_t)(yi + 1 + sx), (uint32_t)(zi + 1 + sx)));

        float x00 = LerpN(c000, c100, u);
        float x10 = LerpN(c010, c110, u);
        float x01 = LerpN(c001, c101, u);
        float x11 = LerpN(c011, c111, u);
        float y0 = LerpN(x00, x10, v);
        float y1 = LerpN(x01, x11, v);
        return LerpN(y0, y1, w);
    }

    float Fbm2(float x, float y, int octaves) {
        float sum = 0.0f;
        float amp = 0.5f;
        float freq = 1.0f;
        float norm = 0.0f;
        for (int i = 0; i < octaves; i++) {
            sum += amp * Value2(x * freq, y * freq);
            norm += amp;
            amp *= 0.5f;
            freq *= 2.0f;
        }
        return sum / norm;
    }

    float Fbm3(float x, float y, float z, int octaves) {
        float sum = 0.0f;
        float amp = 0.5f;
        float freq = 1.0f;
        float norm = 0.0f;
        for (int i = 0; i < octaves; i++) {
            sum += amp * Value3(x * freq, y * freq, z * freq);
            norm += amp;
            amp *= 0.5f;
            freq *= 2.0f;
        }
        return sum / norm;
    }
}
