#include "texture_atlas.h"
#include "block.h"

TextureAtlas g_atlas;

namespace {

// A small RGBA image helper used to paint each 16x16 tile.
struct Image {
    int w = 0, h = 0;
    std::vector<uint8_t> px; // RGBA

    Image() = default;
    Image(int w_, int h_) : w(w_), h(h_), px((size_t)w * h * 4, 0) {}

    void Set(int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        size_t i = ((size_t)y * w + x) * 4;
        px[i + 0] = r; px[i + 1] = g; px[i + 2] = b; px[i + 3] = a;
    }
    void Blend(int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        size_t i = ((size_t)y * w + x) * 4;
        float sa = a / 255.0f;
        float da = px[i + 3] / 255.0f;
        float outA = sa + da * (1 - sa);
        if (outA <= 0.0f) { px[i + 0] = px[i + 1] = px[i + 2] = px[i + 3] = 0; return; }
        px[i + 0] = (uint8_t)((r * sa + px[i + 0] * da * (1 - sa)) / outA);
        px[i + 1] = (uint8_t)((g * sa + px[i + 1] * da * (1 - sa)) / outA);
        px[i + 2] = (uint8_t)((b * sa + px[i + 2] * da * (1 - sa)) / outA);
        px[i + 3] = (uint8_t)(outA * 255.0f);
    }
    void Fill(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) Set(x, y, r, g, b, a);
    }
    void Clear() { std::fill(px.begin(), px.end(), 0); }
};

// Per-pixel deterministic noise for tile painting.
inline float PNoise(int x, int y, uint32_t seed) {
    return HashF(Hash32_3((uint32_t)x, (uint32_t)y, seed));
}

// Paint a speckled base color, like Minecraft's dithered noise.
void Speckle(Image& img, uint8_t r, uint8_t g, uint8_t b, uint32_t seed, float var) {
    for (int y = 0; y < img.h; y++)
        for (int x = 0; x < img.w; x++) {
            float n = (PNoise(x, y, seed) - 0.5f) * var;
            img.Set(x, y,
                (uint8_t)Clamp((int)(r + n), 0, 255),
                (uint8_t)Clamp((int)(g + n), 0, 255),
                (uint8_t)Clamp((int)(b + n), 0, 255));
        }
}

void MakeGrassTop(Image& img) {
    Speckle(img, 104, 168, 70, 101, 42);
    // Subtle darker patches.
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++) {
            float n = PNoise(x, y, 777);
            if (n > 0.72f) { uint8_t* p = &img.px[((size_t)y * 16 + x) * 4]; p[0] = (uint8_t)(p[0] * 0.82f); p[1] = (uint8_t)(p[1] * 0.82f); p[2] = (uint8_t)(p[2] * 0.82f); }
        }
}

void MakeDirt(Image& img) {
    Speckle(img, 134, 96, 67, 202, 40);
    // Dark specks.
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++)
            if (PNoise(x, y, 555) > 0.80f)
                img.Set(x, y, 90, 62, 42);
}

void MakeGrassSide(Image& img) {
    MakeDirt(img);
    // Green top strip with a ragged lower edge.
    for (int x = 0; x < 16; x++) {
        int depth = 2 + (int)(PNoise(x, 0, 313) * 2.0f);
        for (int y = 0; y <= depth; y++)
            img.Set(x, y, 104, 168, 70);
        // occasional grass blade hanging down
        if (PNoise(x, 0, 414) > 0.75f)
            img.Set(x, depth + 1, 104, 168, 70);
    }
}

void MakeStone(Image& img) {
    Speckle(img, 128, 128, 128, 303, 34);
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++)
            if (PNoise(x, y, 666) > 0.78f)
                img.Set(x, y, 100, 100, 100);
            else if (PNoise(x, y, 667) > 0.88f)
                img.Set(x, y, 145, 145, 145);
}

void MakeCobblestone(Image& img) {
    img.Fill(128, 128, 128);
    // Draw a few rounded "stones".
    struct Stone { int x, y, r, shade; };
    Stone s[] = {
        {4,4,3,0},{11,3,3,1},{3,11,3,1},{12,12,3,0},{8,7,2,1}
    };
    for (auto& st : s) {
        for (int y = 0; y < 16; y++)
            for (int x = 0; x < 16; x++) {
                int dx = x - st.x, dy = y - st.y;
                if (dx * dx + dy * dy <= st.r * st.r) {
                    uint8_t v = (uint8_t)(st.shade ? 118 : 140);
                    img.Set(x, y, v, v, v);
                }
            }
    }
    // Dark mortar lines between stones.
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++) {
            if (PNoise(x, y, 901) < 0.12f) img.Set(x, y, 90, 90, 90);
        }
    // Highlights.
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++)
            if (PNoise(x, y, 902) > 0.86f) img.Set(x, y, 158, 158, 158);
}

void MakeBedrock(Image& img) {
    Speckle(img, 70, 70, 70, 404, 40);
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++)
            if (PNoise(x, y, 111) > 0.70f) img.Set(x, y, 40, 40, 40);
            else if (PNoise(x, y, 112) > 0.85f) img.Set(x, y, 95, 95, 95);
}

void MakeSand(Image& img) {
    Speckle(img, 219, 208, 160, 505, 26);
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++)
            if (PNoise(x, y, 606) > 0.86f) img.Set(x, y, 200, 190, 140);
}

void MakeGravel(Image& img) {
    Speckle(img, 130, 123, 116, 707, 46);
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++) {
            if (PNoise(x, y, 808) > 0.80f) img.Set(x, y, 70, 65, 60);
            else if (PNoise(x, y, 809) > 0.86f) img.Set(x, y, 165, 158, 150);
        }
}

void MakeSandstone(Image& img) {
    img.Fill(216, 203, 155);
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++) {
            float n = PNoise(x, y, 909);
            uint8_t v = (uint8_t)(200 + n * 36);
            img.Set(x, y, v, (uint8_t)(v * 0.94f), (uint8_t)(v * 0.7f));
            if (y == 0 || y == 15) img.Set(x, y, 190, 178, 130);
        }
}

void MakeLogSide(Image& img) {
    img.Fill(104, 84, 55);
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++) {
            float n = PNoise(x, y, 121);
            uint8_t v = (uint8_t)(88 + n * 30);
            img.Set(x, y, v, (uint8_t)(v * 0.8f), (uint8_t)(v * 0.5f));
        }
    // Vertical darker bark streaks.
    for (int y = 0; y < 16; y++) {
        int streak = (int)(PNoise(0, y, 122) * 8.0f);
        for (int x = 0; x < 16; x++)
            if (PNoise(x, y, 123) > 0.78f) img.Set(x, y, 62, 48, 32);
    }
}

void MakeLogTop(Image& img) {
    img.Fill(180, 150, 100);
    int cx = 8, cy = 8;
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++) {
            int dx = x - cx, dy = y - cy;
            int d = (int)sqrtf((float)(dx * dx + dy * dy));
            if (d % 2 == 0) img.Set(x, y, 150, 122, 80);
        }
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++)
            if (PNoise(x, y, 124) > 0.85f) img.Set(x, y, 160, 132, 90);
    img.Set(cx, cy, 120, 95, 60);
}

void MakeLeaves(Image& img) {
    img.Fill(52, 116, 40);
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++) {
            float n = PNoise(x, y, 131);
            if (n > 0.70f) img.Set(x, y, 40, 92, 32);     // dark leaves
            else if (n < 0.18f) img.Set(x, y, 78, 148, 52); // light leaves
        }
}

void MakePlanks(Image& img) {
    img.Fill(162, 130, 78);
    // Horizontal plank seams every 4 px.
    for (int y = 0; y < 16; y++) {
        if (y % 4 == 3) {
            for (int x = 0; x < 16; x++) img.Set(x, y, 120, 95, 55);
        }
    }
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++) {
            float n = PNoise(x, y, 141);
            uint8_t* p = &img.px[((size_t)y * 16 + x) * 4];
            if (n > 0.8f) { p[0] = (uint8_t)(p[0] * 0.85f); p[1] = (uint8_t)(p[1] * 0.85f); p[2] = (uint8_t)(p[2] * 0.85f); }
        }
}

void MakeWater(Image& img) {
    img.Fill(40, 90, 200, 160);
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++) {
            float n = PNoise(x, y, 151);
            if (n > 0.6f) img.Set(x, y, 48, 105, 220, 170);
            if (n < 0.25f) img.Set(x, y, 32, 74, 172, 150);
        }
}

void MakeSnow(Image& img) {
    img.Fill(246, 248, 250);
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++)
            if (PNoise(x, y, 161) > 0.8f) img.Set(x, y, 226, 232, 240);
}

void MakeIce(Image& img) {
    img.Fill(150, 190, 240, 180);
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++)
            if (PNoise(x, y, 171) > 0.7f) img.Set(x, y, 175, 210, 250, 190);
    // Cracks.
    for (int i = 0; i < 6; i++) {
        int x = (int)(PNoise(i, 0, 172) * 16);
        int y = (int)(PNoise(0, i, 173) * 16);
        for (int k = 0; k < 5; k++) img.Set((x + k) % 16, (y + k / 2) % 16, 210, 230, 255, 200);
    }
}

void MakeGlass(Image& img) {
    img.Fill(220, 240, 245, 30);
    for (int i = 0; i < 16; i++) {
        img.Set(i, 0, 220, 240, 245, 200);
        img.Set(i, 15, 220, 240, 245, 200);
        img.Set(0, i, 220, 240, 245, 200);
        img.Set(15, i, 220, 240, 245, 200);
    }
    // A couple of diagonal streaks.
    for (int i = 0; i < 8; i++) img.Set(i, 8 - i, 255, 255, 255, 120);
}

void OreBase(Image& img, uint8_t cr, uint8_t cg, uint8_t cb, uint32_t seed) {
    MakeStone(img);
    for (int i = 0; i < 6; i++) {
        int cx = 2 + (int)(PNoise(i, 0, seed) * 11.0f);
        int cy = 2 + (int)(PNoise(0, i, seed + 1) * 11.0f);
        int r = 1 + (int)(PNoise(i, i, seed + 2) * 2.0f);
        for (int y = 0; y < 16; y++)
            for (int x = 0; x < 16; x++) {
                int dx = x - cx, dy = y - cy;
                if (dx * dx + dy * dy <= r * r)
                    img.Set(x, y, cr, cg, cb);
            }
    }
}

void MakeBrick(Image& img) {
    img.Fill(150, 105, 92);
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++) {
            if (y % 4 == 0) { img.Set(x, y, 170, 172, 172); continue; }
            if (x % 8 == 0) img.Set(x, y, 170, 172, 172);
        }
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++)
            if (PNoise(x, y, 181) > 0.85f) img.Set(x, y, 128, 90, 78);
}

void MakeTallGrass(Image& img) {
    img.Clear();
    for (int x = 0; x < 16; x++) {
        int h = 5 + (int)(PNoise(x, 0, 191) * 10.0f);
        for (int y = 0; y < h; y++) {
            int g = 110 + (int)(PNoise(x, y, 192) * 60.0f);
            img.Set(x, 15 - y, 40, (uint8_t)g, 60);
        }
    }
}

void MakeFlower(Image& img, uint8_t r, uint8_t g, uint8_t b, uint32_t seed) {
    img.Clear();
    int cx = 8, cy = 10;
    // stem
    for (int y = 0; y < 8; y++) img.Set(cx, 15 - y, 40, 140, 60);
    // petals
    for (int i = 0; i < 8; i++) {
        float a = i * (M_PI / 4.0f);
        int px = cx + (int)roundf(cosf(a) * 3.0f);
        int py = cy + (int)roundf(sinf(a) * 3.0f);
        img.Set(px, py, r, g, b);
        img.Set(cx + (int)roundf(cosf(a) * 1.5f), cy + (int)roundf(sinf(a) * 1.5f), r, g, b);
    }
    img.Set(cx, cy, 240, 220, 80); // center
}

void MakeMushroom(Image& img) {
    img.Clear();
    // stem
    for (int y = 7; y < 16; y++)
        for (int x = 6; x <= 9; x++) img.Set(x, y, 220, 214, 200);
    // cap (red with white spots)
    for (int y = 4; y <= 9; y++)
        for (int x = 3; x <= 12; x++) {
            int dx = x - 8, dy = y - 7;
            if (dx * dx + dy * dy <= 25) img.Set(x, y, 196, 44, 44);
        }
    for (int y = 5; y <= 7; y++)
        for (int x = 5; x <= 10; x++) {
            if (PNoise(x, y, 211) > 0.6f) img.Set(x, y, 240, 240, 240);
        }
}

void MakeGrenade(Image& img) {
    // Dark olive-green grenade body with a highlight, plus a black cross/band
    // so it reads clearly as a grenade even at 16x16.
    img.Clear();
    // Body: rounded-ish diamond silhouette with an olive speckle.
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++) {
            int dx = x - 8, dy = y - 8;
            int d2 = dx * dx + dy * dy;
            if (d2 <= 52) {
                float n = (PNoise(x, y, 331) - 0.5f) * 40.0f;
                img.Set(x, y,
                    (uint8_t)Clamp((int)(72 + n), 0, 255),
                    (uint8_t)Clamp((int)(96 + n), 0, 255),
                    (uint8_t)Clamp((int)(46 + n), 0, 255));
            }
        }
    // Darker cross bands (vertical and horizontal).
    for (int y = 4; y <= 11; y++) {
        for (int x = 3; x <= 12; x++) {
            int dx = x - 8, dy = y - 8;
            if (dx * dx + dy * dy > 52) continue;
            if (x == 8 || y == 8) img.Set(x, y, 28, 34, 18);
        }
    }
    // Horizontal band lines.
    for (int x = 3; x <= 12; x++) {
        if ((x - 8) * (x - 8) + (4 - 8) * (4 - 8) <= 52) img.Set(x, 4, 28, 34, 18);
        if ((x - 8) * (x - 8) + (11 - 8) * (11 - 8) <= 52) img.Set(x, 11, 28, 34, 18);
    }
    // Top highlight.
    for (int y = 2; y <= 6; y++)
        for (int x = 4; x <= 11; x++) {
            int dx = x - 8, dy = y - 8;
            if (dx * dx + dy * dy <= 52 && PNoise(x, y, 332) > 0.72f)
                img.Set(x, y, 110, 140, 70);
        }
}

typedef void (*TileFn)(Image&);

void GenerateTiles(std::vector<Image>& tiles) {
    tiles.resize(T_Count);
    for (auto& t : tiles) t = Image(16, 16);

    // White
    tiles[T_White].Fill(255, 255, 255);
    MakeGrassTop(tiles[T_GrassTop]);
    MakeGrassSide(tiles[T_GrassSide]);
    MakeDirt(tiles[T_Dirt]);
    MakeStone(tiles[T_Stone]);
    MakeCobblestone(tiles[T_Cobblestone]);
    MakeBedrock(tiles[T_Bedrock]);
    MakeSand(tiles[T_Sand]);
    MakeGravel(tiles[T_Gravel]);
    MakeSandstone(tiles[T_Sandstone]);
    MakeLogSide(tiles[T_LogSide]);
    MakeLogTop(tiles[T_LogTop]);
    MakeLeaves(tiles[T_Leaves]);
    MakePlanks(tiles[T_Planks]);
    MakeWater(tiles[T_Water]);
    MakeSnow(tiles[T_Snow]);
    MakeIce(tiles[T_Ice]);
    MakeGlass(tiles[T_Glass]);
    OreBase(tiles[T_CoalOre], 48, 48, 48, 231);
    OreBase(tiles[T_IronOre], 216, 175, 147, 232);
    OreBase(tiles[T_GoldOre], 250, 215, 60, 233);
    OreBase(tiles[T_DiamondOre], 120, 220, 220, 234);
    MakeBrick(tiles[T_Brick]);
    MakeTallGrass(tiles[T_TallGrass]);
    MakeFlower(tiles[T_FlowerRed], 220, 40, 40, 241);
    MakeFlower(tiles[T_FlowerYellow], 235, 220, 60, 242);
    MakeMushroom(tiles[T_Mushroom]);
    MakeGrenade(tiles[T_Grenade]);
}

// 2x2 box filter downscale, alpha-weighted for RGB.
void Downscale(const std::vector<uint8_t>& src, int sw, int sh, std::vector<uint8_t>& dst) {
    int dw = std::max(1, sw / 2);
    int dh = std::max(1, sh / 2);
    dst.assign((size_t)dw * dh * 4, 0);
    for (int y = 0; y < dh; y++)
        for (int x = 0; x < dw; x++) {
            int r = 0, g = 0, b = 0, a = 0;
            for (int dy = 0; dy < 2; dy++)
                for (int dx = 0; dx < 2; dx++) {
                    int sx = std::min(x * 2 + dx, sw - 1);
                    int sy = std::min(y * 2 + dy, sh - 1);
                    const uint8_t* p = &src[((size_t)sy * sw + sx) * 4];
                    r += p[0]; g += p[1]; b += p[2]; a += p[3];
                }
            size_t i = ((size_t)y * dw + x) * 4;
            dst[i + 0] = (uint8_t)(r / 4);
            dst[i + 1] = (uint8_t)(g / 4);
            dst[i + 2] = (uint8_t)(b / 4);
            dst[i + 3] = (uint8_t)(a / 4);
        }
}

} // namespace

void TextureAtlas::Generate() {
    std::vector<Image> tiles;
    GenerateTiles(tiles);

    pixels.assign((size_t)WIDTH * HEIGHT * 4, 0);

    // Pack tiles into the atlas.
    for (int t = 0; t < T_Count; t++) {
        int tx = t % COLS;
        int ty = t / COLS;
        for (int y = 0; y < TILE_PX; y++)
            for (int x = 0; x < TILE_PX; x++) {
                int dx = tx * TILE_PX + x;
                int dy = ty * TILE_PX + y;
                size_t di = ((size_t)dy * WIDTH + dx) * 4;
                size_t si = ((size_t)y * TILE_PX + x) * 4;
                for (int c = 0; c < 4; c++) pixels[di + c] = tiles[t].px[si + c];
            }
    }

    // Build CPU mip chain.
    mips.clear();
    mips.push_back(pixels);
    int w = WIDTH, h = HEIGHT;
    while (w > 1 || h > 1) {
        std::vector<uint8_t> next;
        Downscale(mips.back(), w, h, next);
        mips.push_back(next);
        w = std::max(1, w / 2);
        h = std::max(1, h / 2);
    }
}
