#include "canvas_ctr.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace ctr {
namespace {

using sb::compact::Color;

constexpr int kLetters = 512;  // côté de l'image des lettres
constexpr int kPhases = 4;     // positions possibles d'une lettre dans un pixel
constexpr float kBoost = 1.2f;  // un peu plus de contraste pour les petites lettres
constexpr size_t kCachedWidths = 0x250;

// La puce graphique lit des images de côtés 8, 16, 32... rangées par tuiles de 8 x 8.
int powerOfTwo(int n) {
    int size = 8;
    while (size < n) size *= 2;
    return size;
}

size_t tiled(int x, int y, int width) {
    size_t out = static_cast<size_t>(y / 8 * (width / 8) + x / 8) * 64;
    for (int i = 0; i < 3; ++i) {
        out += static_cast<size_t>(((x >> i) & 1) << (2 * i) | ((y >> i) & 1) << (2 * i + 1));
    }
    return out;
}

uint32_t nextCodepoint(const std::string& s, size_t& i) {
    uint32_t cp = 0;
    const ssize_t n = decode_utf8(&cp, reinterpret_cast<const uint8_t*>(s.c_str()) + i);
    i += n > 0 ? static_cast<size_t>(n) : 1;
    return n > 0 ? cp : '?';
}

// Caractères absents de la police de la console.
std::string printable(const std::string& text) {
    if (std::none_of(text.begin(), text.end(), [](char c) { return c == '\xC2' || c == '\xE2' || c == '\n'; })) return text;
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text.compare(i, 2, "\xC2\xA0") == 0) {  // espace insécable
            out += ' ';
            i += 1;
        } else if (text.compare(i, 3, "\xE2\x80\xAF") == 0) {  // espace fine insécable
            out += ' ';
            i += 2;
        } else {
            out += text[i] == '\n' ? ' ' : text[i];
        }
    }
    return out;
}

}  // namespace

CtrCanvas::Texture::~Texture() {
    if (ok) C3D_TexDelete(&tex);
}

bool CtrCanvas::init() {
    if (!C3D_Init(C3D_DEFAULT_CMDBUF_SIZE)) return false;
    if (!C2D_Init(C2D_DEFAULT_MAX_OBJECTS * 3 / 2)) {
        C3D_Fini();
        return false;
    }
    C2D_Prepare();
    fontEnsureMapped();  // police de la console
    ready_ = true;
    top_ = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
    bottom_ = C2D_CreateScreenTarget(GFX_BOTTOM, GFX_LEFT);
    widths_.assign(kCachedWidths, -1.0f);
    letters_.ok = C3D_TexInit(&letters_.tex, kLetters, kLetters, GPU_A8);
    if (!top_ || !bottom_ || !letters_.ok) return false;
    C3D_TexSetFilter(&letters_.tex, GPU_NEAREST, GPU_NEAREST);  // un pixel de lettre = un pixel d'écran
    C3D_TexSetWrap(&letters_.tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    return true;
}

void CtrCanvas::exit() {
    if (!ready_) return;
    ready_ = false;
    // Surtout pas C3D_FrameSync() : fermée par le menu HOME ou l'extinction, l'app n'a plus l'écran,
    // et l'image attendue ne viendrait jamais. C3D_Fini() attend la fin du dernier dessin ; les
    // images ne sont libérées qu'après.
    C2D_Fini();
    C3D_Fini();
    images_.clear();
    rounds_.clear();
    retired_.clear();
    if (letters_.ok) C3D_TexDelete(&letters_.tex);
    letters_.ok = false;
}

bool CtrCanvas::startFrame() {
    // Fermeture demandée par la console : l'écran n'est plus à nous, dessiner bloquerait sans fin.
    if (!ready_ || inFrame_ || aptShouldClose() || !C3D_FrameBegin(C3D_FRAME_SYNCDRAW)) return false;
    inFrame_ = true;
    retired_.clear();  // l'image précédente est finie : plus rien ne les lit
    if (lettersFull_) {
        glyphs_.clear();
        penX_ = penY_ = rowH_ = 0;
        lettersFull_ = false;
    }
    return true;
}

void CtrCanvas::endFrame() {
    if (lettersChanged_) C3D_TexFlush(&letters_.tex);
    lettersChanged_ = false;
    C3D_FrameEnd(0);
    inFrame_ = false;
}

void CtrCanvas::begin(sb::compact::Screen screen, Color background) {
    C3D_RenderTarget* target = screen == sb::compact::Screen::Top ? top_ : bottom_;
    C2D_TargetClear(target, background);
    C2D_SceneBegin(target);
}

void CtrCanvas::rect(float x, float y, float w, float h, Color color) {
    if (w > 0 && h > 0) C2D_DrawRectSolid(x, y, 0, w, h, color);
}

void CtrCanvas::part(Texture& t, float sx, float sy, float sw, float sh, float x, float y, float w, float h,
                     const Color* color) {
    const auto tw = static_cast<float>(t.tex.width), th = static_cast<float>(t.tex.height);
    Tex3DS_SubTexture sub{};
    sub.width = static_cast<u16>(std::max(1.0f, sw));
    sub.height = static_cast<u16>(std::max(1.0f, sh));
    sub.left = sx / tw;
    sub.right = (sx + sw) / tw;
    sub.top = 1.0f - sy / th;  // v va du bas vers le haut
    sub.bottom = 1.0f - (sy + sh) / th;
    C2D_ImageTint tint;
    if (color) C2D_PlainImageTint(&tint, *color, 1.0f);
    C2D_DrawImageAt({&t.tex, &sub}, x, y, 0, color ? &tint : nullptr, w / static_cast<float>(sub.width),
                    h / static_cast<float>(sub.height));
}

CtrCanvas::Texture* CtrCanvas::round(float radius) {
    const int key = std::max(1, static_cast<int>(std::lround(radius * 2.0f)));
    auto& slot = rounds_[key];
    if (slot) return slot->ok ? slot.get() : nullptr;
    slot = std::make_unique<Texture>();
    const float r = static_cast<float>(key) / 2.0f;
    slot->w = slot->h = key;
    const int side = powerOfTwo(key);
    if (!C3D_TexInit(&slot->tex, static_cast<u16>(side), static_cast<u16>(side), GPU_A8)) return nullptr;
    slot->ok = true;
    auto* out = static_cast<uint8_t*>(slot->tex.data);
    for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
            const float far = std::hypot(static_cast<float>(x) + 0.5f - r, static_cast<float>(y) + 0.5f - r);
            out[tiled(x, y, side)] = static_cast<uint8_t>(std::clamp(r + 0.5f - far, 0.0f, 1.0f) * 255.0f);
        }
    }
    C3D_TexSetFilter(&slot->tex, GPU_LINEAR, GPU_LINEAR);
    C3D_TexSetWrap(&slot->tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    C3D_TexFlush(&slot->tex);
    return slot.get();
}

void CtrCanvas::disc(float cx, float cy, float radius, Color color) {
    Texture* t = round(radius);
    if (!t) return rect(cx - radius, cy - radius, radius * 2, radius * 2, color);
    const auto side = static_cast<float>(t->w);
    part(*t, 0, 0, side, side, cx - side / 2, cy - side / 2, side, side, &color);
}

void CtrCanvas::corner(float x, float y, float r, int quarter, Color color) {
    Texture* t = round(r);
    if (!t) return rect(x, y, r, r, color);
    const float half = static_cast<float>(t->w) / 2.0f;
    part(*t, quarter % 2 == 0 ? 0 : half, quarter < 2 ? 0 : half, half, half, x, y, r, r, &color);
}

// Largeur d'une lettre, en parts de la hauteur d'une ligne.
float CtrCanvas::advance(uint32_t cp) {
    if (cp < widths_.size() && widths_[cp] >= 0.0f) return widths_[cp];
    const charWidthInfo_s* info = fontGetCharWidthInfo(nullptr, fontGlyphIndexFromCodePoint(nullptr, cp));
    const float w = info ? static_cast<float>(info->charWidth) / static_cast<float>(fontGetGlyphInfo(nullptr)->cellHeight) : 0.0f;
    if (cp < widths_.size()) widths_[cp] = w;
    return w;
}

float CtrCanvas::textWidth(float size, const std::string& text) {
    const std::string shown = printable(text);
    float w = 0.0f;
    for (size_t i = 0; i < shown.size();) w += advance(nextCodepoint(shown, i));
    return w * size;
}

const CtrCanvas::Glyph* CtrCanvas::glyph(uint32_t cp, int size4, int phase) {
    const uint32_t key = cp | static_cast<uint32_t>(phase) << 21 | static_cast<uint32_t>(size4) << 23;
    const auto it = glyphs_.find(key);
    if (it != glyphs_.end()) return &it->second;

    const TGLP_s* sheets = fontGetGlyphInfo(nullptr);
    const int index = fontGlyphIndexFromCodePoint(nullptr, cp);
    const charWidthInfo_s* info = fontGetCharWidthInfo(nullptr, index);
    if (!info || info->glyphWidth == 0 || sheets->sheetFmt != GPU_A4) return &(glyphs_[key] = Glyph());

    fontGlyphPos_s pos;
    fontCalcGlyphPos(&pos, nullptr, index, 0, 1.0f, 1.0f);
    const int sw = info->glyphWidth, sh = sheets->cellHeight;
    const int sx = static_cast<int>(std::lround(pos.texcoord.left * sheets->sheetWidth));
    const int sy = static_cast<int>(std::lround((1.0f - pos.texcoord.top) * sheets->sheetHeight));
    const auto* sheet = static_cast<const uint8_t*>(fontGetGlyphSheetTex(nullptr, pos.sheetIndex));
    const auto level = [&](int x, int y) -> float {  // 0 à 15
        if (sx + x >= sheets->sheetWidth || sy + y >= sheets->sheetHeight) return 0.0f;
        const size_t at = tiled(sx + x, sy + y, sheets->sheetWidth);
        return static_cast<float>(at % 2 ? sheet[at / 2] >> 4 : sheet[at / 2] & 15);
    };

    // La lettre, agrandie de `scale`, couvre [left, left + sw * scale[ x [top, top + sh * scale[. Ligne
    // de base posée sur un pixel entier : le bas des lettres reste net.
    const float scale = static_cast<float>(size4) / 4.0f / static_cast<float>(sh);
    const float base = static_cast<float>(sheets->baselinePos) * scale;
    const float left = static_cast<float>(info->left) * scale + static_cast<float>(phase) / kPhases;
    const float top = std::floor(base + 0.5f) - base;
    const int x0 = static_cast<int>(std::floor(left)), y0 = static_cast<int>(std::floor(top));
    const int w = static_cast<int>(std::ceil(left + static_cast<float>(sw) * scale)) - x0;
    const int h = static_cast<int>(std::ceil(top + static_cast<float>(sh) * scale)) - y0;

    if (penX_ + w > kLetters) {
        penX_ = 0;
        penY_ += rowH_;
        rowH_ = 0;
    }
    if (w > 255 || penY_ + h > kLetters) {
        lettersFull_ = true;
        return nullptr;
    }
    Glyph g;
    g.x = static_cast<uint16_t>(penX_);
    g.y = static_cast<uint16_t>(penY_);
    g.w = static_cast<uint8_t>(w);
    g.h = static_cast<uint8_t>(h);
    g.dx = static_cast<int8_t>(x0);
    g.dy = static_cast<int8_t>(y0);
    penX_ += w;
    rowH_ = std::max(rowH_, h);

    // Part de chaque pixel de la police dans un pixel de l'écran, en largeur puis en hauteur.
    const auto overlap = [scale](int src, float from, float to) {
        const float a = std::max(from, static_cast<float>(src) * scale), b = std::min(to, static_cast<float>(src + 1) * scale);
        return std::max(0.0f, b - a);
    };
    auto* out = static_cast<uint8_t*>(letters_.tex.data);
    for (int y = 0; y < h; ++y) {
        const float fromY = static_cast<float>(y + y0) - top;
        const int firstY = std::max(0, static_cast<int>(fromY / scale)), endY = std::min(sh, static_cast<int>((fromY + 1.0f) / scale) + 1);
        for (int x = 0; x < w; ++x) {
            const float fromX = static_cast<float>(x + x0) - left;
            const int firstX = std::max(0, static_cast<int>(fromX / scale)), endX = std::min(sw, static_cast<int>((fromX + 1.0f) / scale) + 1);
            float sum = 0.0f;
            for (int v = firstY; v < endY; ++v) {
                const float part = overlap(v, fromY, fromY + 1.0f);
                for (int u = firstX; u < endX; ++u) sum += level(u, v) * part * overlap(u, fromX, fromX + 1.0f);
            }
            out[tiled(g.x + x, g.y + y, kLetters)] = static_cast<uint8_t>(std::min(255.0f, sum * (255.0f / 15.0f) * kBoost));
        }
    }
    lettersChanged_ = true;
    return &(glyphs_[key] = g);
}

void CtrCanvas::text(float x, float y, float size, Color color, const std::string& text) {
    const std::string shown = printable(text);
    const int size4 = static_cast<int>(std::lround(size * 4.0f));
    const float top = std::floor(y + 0.5f);
    float pen = x;
    for (size_t i = 0; i < shown.size();) {
        const uint32_t cp = nextCodepoint(shown, i);
        const int at = static_cast<int>(std::floor(pen * kPhases + 0.5f));
        const int phase = ((at % kPhases) + kPhases) % kPhases;
        if (const Glyph* g = glyph(cp, size4, phase); g && g->w > 0) {
            const auto gw = static_cast<float>(g->w), gh = static_cast<float>(g->h);
            part(letters_, g->x, g->y, gw, gh, static_cast<float>((at - phase) / kPhases + g->dx), top + g->dy, gw, gh, &color);
        }
        pen += advance(cp) * size;
    }
}

void CtrCanvas::image(int id, float x, float y, float w, float h) {
    const auto it = images_.find(id);
    if (it == images_.end()) return;
    Texture& t = *it->second;
    part(t, 0, 0, static_cast<float>(t.w), static_cast<float>(t.h), x, y, w, h, nullptr);
}

int CtrCanvas::createImage(int w, int h, const uint8_t* rgba) {
    if (!ready_ || w <= 0 || h <= 0 || w > 128 || h > 128) return -1;
    auto t = std::make_unique<Texture>();
    t->w = w;
    t->h = h;
    const int tw = powerOfTwo(w), th = powerOfTwo(h);
    if (!C3D_TexInit(&t->tex, static_cast<u16>(tw), static_cast<u16>(th), GPU_RGBA8)) return -1;
    t->ok = true;
    auto* out = static_cast<uint32_t*>(t->tex.data);
    for (int y = 0; y < th; ++y) {
        for (int x = 0; x < tw; ++x) {
            // Bords répétés : sans eux, le lissage y mêlerait du noir.
            const uint8_t* p = rgba + (static_cast<size_t>(std::min(y, h - 1)) * static_cast<size_t>(w) + static_cast<size_t>(std::min(x, w - 1))) * 4;
            out[tiled(x, y, tw)] = static_cast<uint32_t>(p[0]) << 24 | static_cast<uint32_t>(p[1]) << 16 |
                                   static_cast<uint32_t>(p[2]) << 8 | p[3];
        }
    }
    C3D_TexSetFilter(&t->tex, GPU_LINEAR, GPU_LINEAR);
    C3D_TexSetWrap(&t->tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
    C3D_TexFlush(&t->tex);
    images_[nextId_] = std::move(t);
    return nextId_++;
}

void CtrCanvas::destroyImage(int id) {
    const auto it = images_.find(id);
    if (it == images_.end()) return;
    retired_.push_back(std::move(it->second));
    images_.erase(it);
}

}  // namespace ctr
