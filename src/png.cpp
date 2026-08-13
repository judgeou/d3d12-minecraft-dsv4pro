#include "png.h"

namespace {

uint32_t g_crcTable[256];
bool g_crcInit = false;

void InitCRC() {
    if (g_crcInit) return;
    for (uint32_t n = 0; n < 256; n++) {
        uint32_t c = n;
        for (int k = 0; k < 8; k++)
            c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        g_crcTable[n] = c;
    }
    g_crcInit = true;
}

uint32_t CRC32(const uint8_t* data, size_t len, uint32_t crc = 0xFFFFFFFFu) {
    InitCRC();
    for (size_t i = 0; i < len; i++)
        crc = g_crcTable[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

uint32_t Adler32(const uint8_t* data, size_t len) {
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < len; i++) {
        a = (a + data[i]) % 65521;
        b = (b + a) % 65521;
    }
    return (b << 16) | a;
}

void PutBE32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back((uint8_t)(v >> 24));
    out.push_back((uint8_t)(v >> 16));
    out.push_back((uint8_t)(v >> 8));
    out.push_back((uint8_t)(v));
}

void PutChunk(std::vector<uint8_t>& out, const char* type, const uint8_t* data, size_t len) {
    PutBE32(out, (uint32_t)len);
    size_t typePos = out.size();
    for (int i = 0; i < 4; i++) out.push_back((uint8_t)type[i]);
    out.insert(out.end(), data, data + len);
    uint32_t crc = CRC32(&out[typePos], len + 4);
    PutBE32(out, crc);
}

} // namespace

bool WritePNG(const char* path, const uint8_t* rgba, int width, int height) {
    InitCRC();
    std::vector<uint8_t> out;

    // PNG signature.
    const uint8_t sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    out.insert(out.end(), sig, sig + 8);

    // IHDR.
    std::vector<uint8_t> ihdr;
    PutBE32(ihdr, (uint32_t)width);
    PutBE32(ihdr, (uint32_t)height);
    ihdr.push_back(8);  // bit depth
    ihdr.push_back(6);  // color type RGBA
    ihdr.push_back(0);  // compression
    ihdr.push_back(0);  // filter
    ihdr.push_back(0);  // interlace
    PutChunk(out, "IHDR", ihdr.data(), ihdr.size());

    // Build filtered scanlines (filter 0 per row).
    size_t rowBytes = (size_t)width * 4;
    std::vector<uint8_t> raw((size_t)(rowBytes + 1) * height);
    for (int y = 0; y < height; y++) {
        raw[(size_t)y * (rowBytes + 1)] = 0;
        memcpy(&raw[(size_t)y * (rowBytes + 1) + 1], &rgba[(size_t)y * rowBytes], rowBytes);
    }

    // Zlib stream: header + stored deflate blocks + adler32.
    std::vector<uint8_t> zlib;
    zlib.push_back(0x78);
    zlib.push_back(0x01);

    size_t pos = 0;
    size_t total = raw.size();
    while (pos < total) {
        size_t blockLen = std::min<size_t>(65535, total - pos);
        bool final = (pos + blockLen == total);
        zlib.push_back(final ? 0x01 : 0x00); // BFINAL=1/0, BTYPE=00 (stored)
        uint16_t len16 = (uint16_t)blockLen;
        uint16_t nlen16 = (uint16_t)(~len16);
        zlib.push_back((uint8_t)(len16 & 0xFF));
        zlib.push_back((uint8_t)(len16 >> 8));
        zlib.push_back((uint8_t)(nlen16 & 0xFF));
        zlib.push_back((uint8_t)(nlen16 >> 8));
        zlib.insert(zlib.end(), raw.begin() + pos, raw.begin() + pos + blockLen);
        pos += blockLen;
    }

    uint32_t adler = Adler32(raw.data(), raw.size());
    PutBE32(zlib, adler);
    PutChunk(out, "IDAT", zlib.data(), zlib.size());

    PutChunk(out, "IEND", nullptr, 0);

    FILE* f = nullptr;
    if (fopen_s(&f, path, "wb") != 0 || !f) return false;
    fwrite(out.data(), 1, out.size(), f);
    fclose(f);
    return true;
}
