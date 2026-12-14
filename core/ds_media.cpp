#include "ds_media.hpp"

#include <algorithm>
#include <cstring>

namespace sb::dsmedia {
namespace {

constexpr size_t kTitles = 0x8, kTitleSize = 0x200, kShort = 0x80, kLong = 0x100, kLanguages = 16;
constexpr size_t kLargeIcon = 0x24C0;

uint16_t le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t le32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

bool isSmdh(const uint8_t* data, size_t size) { return size >= kSmdhSize && std::memcmp(data, "SMDH", 4) == 0; }

// Texte d'une case du SMDH, sur une seule ligne et sans espaces en trop.
std::string textAt(const uint8_t* p, size_t bytes) {
    std::vector<uint16_t> units(bytes / 2);
    for (size_t i = 0; i < units.size(); ++i) units[i] = le16(p + i * 2);
    const std::string raw = utf16ToUtf8(units.data(), units.size());
    std::string out;
    for (char c : raw) {
        if (static_cast<unsigned char>(c) < 0x20) c = ' ';
        if (c == ' ' && (out.empty() || out.back() == ' ')) continue;
        out += c;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

// Rang d'un pixel dans une tuile de 8 x 8 (bits de x et de y entrelacés).
size_t morton(size_t x, size_t y) {
    size_t out = 0;
    for (size_t i = 0; i < 3; ++i) out |= ((x >> i) & 1) << (2 * i) | ((y >> i) & 1) << (2 * i + 1);
    return out;
}

void appendUtf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 63));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 63));
        out += static_cast<char>(0x80 | (cp & 63));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 63));
        out += static_cast<char>(0x80 | ((cp >> 6) & 63));
        out += static_cast<char>(0x80 | (cp & 63));
    }
}

}  // namespace

std::string utf16ToUtf8(const uint16_t* text, size_t max) {
    std::string out;
    for (size_t i = 0; i < max && text[i]; ++i) {
        uint32_t cp = text[i];
        if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < max && text[i + 1] >= 0xDC00 && text[i + 1] < 0xE000) {
            cp = 0x10000 + ((cp - 0xD800) << 10) + (text[++i] - 0xDC00u);
        } else if (cp >= 0xD800 && cp < 0xE000) {
            cp = 0xFFFD;  // moitié de caractère seule
        }
        appendUtf8(out, cp);
    }
    return out;
}

std::u16string utf8ToUtf16(const std::string& text) {
    std::u16string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size();) {
        const auto c = static_cast<unsigned char>(text[i++]);
        uint32_t cp = c;
        int more = 0;
        if (c >= 0xF0) {
            cp = c & 7u;
            more = 3;
        } else if (c >= 0xE0) {
            cp = c & 15u;
            more = 2;
        } else if (c >= 0xC0) {
            cp = c & 31u;
            more = 1;
        } else if (c >= 0x80) {
            cp = 0xFFFD;
        }
        for (; more > 0; --more, ++i) {
            if (i >= text.size() || (static_cast<unsigned char>(text[i]) & 0xC0) != 0x80) {
                cp = 0xFFFD;
                break;
            }
            cp = (cp << 6) | (static_cast<unsigned char>(text[i]) & 63u);
        }
        if (cp >= 0x10000 && cp < 0x110000) {
            out += static_cast<char16_t>(0xD800 + ((cp - 0x10000) >> 10));
            out += static_cast<char16_t>(0xDC00 + ((cp - 0x10000) & 0x3FF));
        } else {
            out += static_cast<char16_t>(cp >= 0x110000 || (cp >= 0xD800 && cp < 0xE000) ? 0xFFFD : cp);
        }
    }
    return out;
}

std::string smdhName(const uint8_t* data, size_t size, int language) {
    if (!isSmdh(data, size)) return "";
    const auto name = [data](size_t lang) {
        const uint8_t* title = data + kTitles + lang * kTitleSize;
        const std::string text = textAt(title, kShort);
        return text.empty() ? textAt(title + kShort, kLong) : text;
    };
    if (language >= 0 && static_cast<size_t>(language) < kLanguages) {
        const std::string text = name(static_cast<size_t>(language));
        if (!text.empty()) return text;
    }
    std::string text = name(1);
    for (size_t i = 0; i < kLanguages && text.empty(); ++i) text = name(i);
    return text;
}

bool smdhIcon(const uint8_t* data, size_t size, std::vector<uint16_t>& tiled) {
    if (!isSmdh(data, size)) return false;
    tiled.resize(static_cast<size_t>(kSmdhIcon * kSmdhIcon));
    for (size_t i = 0; i < tiled.size(); ++i) tiled[i] = le16(data + kLargeIcon + i * 2);
    return true;
}

std::vector<uint8_t> iconToRgba(const std::vector<uint16_t>& tiled, int side) {
    const auto n = static_cast<size_t>(side);
    if (side <= 0 || n % 8 != 0 || tiled.size() != n * n) return {};
    std::vector<uint8_t> out(n * n * 4);
    for (size_t y = 0; y < n; ++y) {
        for (size_t x = 0; x < n; ++x) {
            const uint16_t c = tiled[(y / 8 * (n / 8) + x / 8) * 64 + morton(x % 8, y % 8)];
            uint8_t* p = &out[(y * n + x) * 4];
            const int r = c >> 11, g = (c >> 5) & 63, b = c & 31;
            p[0] = static_cast<uint8_t>((r << 3) | (r >> 2));
            p[1] = static_cast<uint8_t>((g << 2) | (g >> 4));
            p[2] = static_cast<uint8_t>((b << 3) | (b >> 2));
            p[3] = 255;
        }
    }
    return out;
}

bool ndsIcon(const ReadAt& read, uint64_t romSize, std::vector<uint8_t>& rgba) {
    constexpr size_t kBanner = 0x240, kBitmap = 0x20, kPalette = 0x220;
    uint8_t field[4];
    if (romSize < 0x200 || !read(0x68, sizeof(field), field)) return false;
    const uint64_t offset = le32(field);
    if (offset < 0x200 || offset + kBanner > romSize) return false;  // pas de bannière
    std::vector<uint8_t> banner(kBanner);
    if (!read(offset, banner.size(), banner.data())) return false;
    const uint16_t version = le16(banner.data());
    if (version == 0 || (version & 0xFF) > 3) return false;

    constexpr size_t n = 32, big = kNdsIcon;
    rgba.assign(big * big * 4, 0);
    bool any = false;
    for (size_t y = 0; y < big; ++y) {
        for (size_t x = 0; x < big; ++x) {
            const size_t sx = x * n / big, sy = y * n / big;
            const uint8_t pair = banner[kBitmap + (sy / 8 * 4 + sx / 8) * 32 + sy % 8 * 4 + sx % 8 / 2];
            const size_t index = sx % 2 ? pair >> 4 : pair & 15;
            if (index == 0) continue;  // couleur 0 : transparent
            const uint16_t c = le16(&banner[kPalette + index * 2]);
            uint8_t* p = &rgba[(y * big + x) * 4];
            for (int i = 0; i < 3; ++i) {
                const int v = (c >> (5 * i)) & 31;
                p[i] = static_cast<uint8_t>((v << 3) | (v >> 2));
            }
            p[3] = 255;
            any = true;
        }
    }
    return any;
}

std::vector<std::string> ndsRomPaths(const std::string& savePath) {
    std::vector<std::string> out;
    const size_t slash = savePath.find_last_of('/');
    const size_t dot = savePath.find_last_of('.');
    if (slash == std::string::npos || dot == std::string::npos || dot <= slash + 1) return out;
    const std::string dir = savePath.substr(0, slash);  // "sdmc:" à la racine
    const std::string name = savePath.substr(slash, dot - slash);
    std::vector<std::string> dirs;
    const size_t up = dir.find_last_of('/');
    if (up != std::string::npos) dirs.push_back(dir.substr(0, up));
    dirs.push_back(dir);
    for (const auto& d : dirs) {
        for (const char* ext : {".nds", ".dsi", ".srl"}) out.push_back(d + name + ext);
    }
    return out;
}

}  // namespace sb::dsmedia
