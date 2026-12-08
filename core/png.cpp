#include "png.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "miniz.h"

namespace sb::png {
namespace {

constexpr int kMaxSide = 4096;

uint32_t be32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) << 24 | static_cast<uint32_t>(p[1]) << 16 | static_cast<uint32_t>(p[2]) << 8 | p[3];
}

uint8_t paeth(int a, int b, int c) {
    const int p = a + b - c;
    const int pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
    if (pa <= pb && pa <= pc) return static_cast<uint8_t>(a);
    return static_cast<uint8_t>(pb <= pc ? b : c);
}

}  // namespace

bool encode(int width, int height, const uint8_t* rgba, std::string& out) {
    if (!rgba || width <= 0 || height <= 0 || width > kMaxSide || height > kMaxSide) return false;
    size_t len = 0;
    void* file = tdefl_write_image_to_png_file_in_memory_ex(rgba, width, height, 4, &len, MZ_BEST_COMPRESSION, MZ_FALSE);
    if (!file) return false;
    out.assign(static_cast<const char*>(file), len);
    mz_free(file);
    return true;
}

bool decode(const std::string& data, int maxSide, int& width, int& height, std::vector<uint8_t>& rgba) {
    static const uint8_t kSignature[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    const uint8_t* bytes = reinterpret_cast<const uint8_t*>(data.data());
    if (data.size() < 8 || std::memcmp(bytes, kSignature, 8) != 0) return false;
    maxSide = std::min(maxSide, kMaxSide);

    bool header = false, end = false;
    uint32_t w = 0, h = 0;
    int channels = 0;
    std::string packed;  // contenu des blocs IDAT, mis bout à bout
    size_t pos = 8;
    while (!end && pos + 12 <= data.size()) {
        const uint32_t len = be32(bytes + pos);
        if (len > data.size() - pos - 12) return false;
        const char* type = data.data() + pos + 4;
        const uint8_t* body = bytes + pos + 8;
        if (std::memcmp(type, "IHDR", 4) == 0) {
            if (header || len != 13) return false;
            w = be32(body);
            h = be32(body + 4);
            const uint8_t depth = body[8], color = body[9];
            if (w == 0 || h == 0 || w > static_cast<uint32_t>(maxSide) || h > static_cast<uint32_t>(maxSide)) return false;
            if (depth != 8 || (color != 2 && color != 6) || body[10] != 0 || body[11] != 0 || body[12] != 0) return false;
            channels = color == 6 ? 4 : 3;
            header = true;
        } else if (std::memcmp(type, "IDAT", 4) == 0) {
            if (!header) return false;
            packed.append(reinterpret_cast<const char*>(body), len);
        } else if (std::memcmp(type, "IEND", 4) == 0) {
            end = true;
        } else if ((type[0] & 0x20) == 0) {
            return false;  // bloc indispensable inconnu (palette...) : pas un PNG de MistyFile
        }
        pos += 12 + static_cast<size_t>(len);
    }
    if (!header || !end || packed.empty()) return false;

    // Décompression dans un tampon de la taille exacte attendue : rien de plus n'est accepté.
    const size_t stride = static_cast<size_t>(w) * static_cast<size_t>(channels);
    const size_t rawSize = (stride + 1) * h;
    std::vector<uint8_t> raw(rawSize);
    mz_ulong outLen = static_cast<mz_ulong>(rawSize);
    mz_ulong inLen = static_cast<mz_ulong>(packed.size());
    if (mz_uncompress2(raw.data(), &outLen, reinterpret_cast<const unsigned char*>(packed.data()), &inLen) != MZ_OK ||
        outLen != rawSize) {
        return false;
    }

    std::vector<uint8_t> prev(stride, 0), cur(stride, 0);
    std::vector<uint8_t> pixels(static_cast<size_t>(w) * h * 4);
    const size_t bpp = static_cast<size_t>(channels);
    for (uint32_t y = 0; y < h; ++y) {
        const uint8_t* line = &raw[y * (stride + 1)];
        const uint8_t filter = line[0];
        if (filter > 4) return false;
        for (size_t i = 0; i < stride; ++i) {
            const int a = i >= bpp ? cur[i - bpp] : 0;
            const int b = prev[i];
            const int c = i >= bpp ? prev[i - bpp] : 0;
            int predictor = 0;
            switch (filter) {
                case 1: predictor = a; break;
                case 2: predictor = b; break;
                case 3: predictor = (a + b) / 2; break;
                case 4: predictor = paeth(a, b, c); break;
                default: break;
            }
            cur[i] = static_cast<uint8_t>(line[1 + i] + predictor);
        }
        uint8_t* dst = &pixels[static_cast<size_t>(y) * w * 4];
        for (uint32_t x = 0; x < w; ++x) {
            const uint8_t* src = &cur[x * bpp];
            dst[x * 4 + 0] = src[0];
            dst[x * 4 + 1] = src[1];
            dst[x * 4 + 2] = src[2];
            dst[x * 4 + 3] = channels == 4 ? src[3] : 255;
        }
        prev.swap(cur);
    }
    width = static_cast<int>(w);
    height = static_cast<int>(h);
    rgba = std::move(pixels);
    return true;
}

void shrink(int& width, int& height, std::vector<uint8_t>& rgba, int maxSide) {
    if (maxSide <= 0 || width <= 0 || height <= 0) return;
    const int f = std::max((width + maxSide - 1) / maxSide, (height + maxSide - 1) / maxSide);
    if (f <= 1 || rgba.size() < static_cast<size_t>(width) * height * 4) return;
    const int w = std::max(1, width / f), h = std::max(1, height / f);
    std::vector<uint8_t> out(static_cast<size_t>(w) * h * 4);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            uint64_t r = 0, g = 0, b = 0, a = 0;
            for (int dy = 0; dy < f; ++dy) {
                const uint8_t* p = &rgba[(static_cast<size_t>(y * f + dy) * width + static_cast<size_t>(x * f)) * 4];
                for (int dx = 0; dx < f; ++dx, p += 4) {
                    r += uint64_t(p[0]) * p[3];
                    g += uint64_t(p[1]) * p[3];
                    b += uint64_t(p[2]) * p[3];
                    a += p[3];
                }
            }
            uint8_t* o = &out[(static_cast<size_t>(y) * w + x) * 4];
            o[0] = a ? static_cast<uint8_t>(r / a) : 0;
            o[1] = a ? static_cast<uint8_t>(g / a) : 0;
            o[2] = a ? static_cast<uint8_t>(b / a) : 0;
            o[3] = static_cast<uint8_t>(a / (static_cast<uint64_t>(f) * f));
        }
    }
    width = w;
    height = h;
    rgba = std::move(out);
}

}  // namespace sb::png
