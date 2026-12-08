#include "soft_render.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace sb::ui {
namespace {

struct Level {
    int w = 0, h = 0;
    std::vector<uint32_t> px;
};

struct Texture {
    bool alphaOnly = false;      // police : blanc + transparence
    int w = 0, h = 0;
    std::vector<uint8_t> alpha;  // si alphaOnly
    std::vector<Level> levels;   // sinon : niveaux de détail (le 0 est l'image d'origine)
};

Texture* asTexture(ImTextureID id) { return reinterpret_cast<Texture*>(static_cast<uintptr_t>(id)); }
ImTextureID asId(Texture* t) { return static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(t)); }

inline uint32_t mul255(uint32_t x, uint32_t y) {
    const uint32_t t = x * y + 128;
    return (t + (t >> 8)) >> 8;
}

inline uint32_t chR(uint32_t c) { return (c >> IM_COL32_R_SHIFT) & 0xFF; }
inline uint32_t chG(uint32_t c) { return (c >> IM_COL32_G_SHIFT) & 0xFF; }
inline uint32_t chB(uint32_t c) { return (c >> IM_COL32_B_SHIFT) & 0xFF; }
inline uint32_t chA(uint32_t c) { return (c >> IM_COL32_A_SHIFT) & 0xFF; }
inline uint32_t pack(uint32_t r, uint32_t g, uint32_t b, uint32_t a) {
    return (r << IM_COL32_R_SHIFT) | (g << IM_COL32_G_SHIFT) | (b << IM_COL32_B_SHIFT) | (a << IM_COL32_A_SHIFT);
}

// Mélange une couleur (non prémultipliée) sur le pixel ; l'image reste opaque.
inline void blend(uint32_t& dst, uint32_t r, uint32_t g, uint32_t b, uint32_t a) {
    if (a == 0) return;
    if (a >= 255) {
        dst = pack(r, g, b, 255);
        return;
    }
    const uint32_t d = dst;
    const uint32_t ia = 255 - a;
    dst = pack(mul255(r, a) + mul255(chR(d), ia), mul255(g, a) + mul255(chG(d), ia), mul255(b, a) + mul255(chB(d), ia),
               255);
}

inline void blendColor(uint32_t& dst, uint32_t c) { blend(dst, chR(c), chG(c), chB(c), chA(c)); }

// Couleur du sommet x texel.
inline uint32_t modulate(uint32_t c, uint32_t t) {
    return pack(mul255(chR(c), chR(t)), mul255(chG(c), chG(t)), mul255(chB(c), chB(t)), mul255(chA(c), chA(t)));
}

uint32_t sampleNearest(const Level& l, float u, float v) {
    const int x = std::clamp(static_cast<int>(u * l.w), 0, l.w - 1);
    const int y = std::clamp(static_cast<int>(v * l.h), 0, l.h - 1);
    return l.px[static_cast<size_t>(y) * l.w + x];
}

uint32_t sampleBilinear(const Level& l, float u, float v) {
    const float fx = u * l.w - 0.5f;
    const float fy = v * l.h - 0.5f;
    const float flx = std::floor(fx), fly = std::floor(fy);
    const int x0 = static_cast<int>(flx), y0 = static_cast<int>(fly);
    const uint32_t tx = static_cast<uint32_t>((fx - flx) * 256.0f);
    const uint32_t ty = static_cast<uint32_t>((fy - fly) * 256.0f);
    auto at = [&](int x, int y) {
        x = std::clamp(x, 0, l.w - 1);
        y = std::clamp(y, 0, l.h - 1);
        return l.px[static_cast<size_t>(y) * l.w + x];
    };
    const uint32_t a = at(x0, y0), b = at(x0 + 1, y0), c = at(x0, y0 + 1), d = at(x0 + 1, y0 + 1);
    auto mix = [&](uint32_t (*ch)(uint32_t)) {
        const uint32_t top = ch(a) * (256 - tx) + ch(b) * tx;
        const uint32_t bottom = ch(c) * (256 - tx) + ch(d) * tx;
        return (top * (256 - ty) + bottom * ty + 32768) >> 16;
    };
    return pack(mix(chR), mix(chG), mix(chB), mix(chA));
}

inline uint8_t sampleAlpha(const Texture& t, float u, float v) {
    const int x = std::clamp(static_cast<int>(u * t.w), 0, t.w - 1);
    const int y = std::clamp(static_cast<int>(v * t.h), 0, t.h - 1);
    return t.alpha[static_cast<size_t>(y) * t.w + x];
}

// Niveau de détail adapté à la réduction (texels par pixel).
const Level& pickLevel(const Texture& t, float texelsPerPixel) {
    int level = 0;
    float rho = texelsPerPixel;
    while (rho >= 2.0f && level + 1 < static_cast<int>(t.levels.size())) {
        rho *= 0.5f;
        ++level;
    }
    return t.levels[static_cast<size_t>(level)];
}

void buildLevels(Texture& t) {
    while (t.levels.size() < 7) {
        const Level& src = t.levels.back();
        if (src.w < 8 || src.h < 8) break;
        Level dst;
        dst.w = src.w / 2;
        dst.h = src.h / 2;
        dst.px.resize(static_cast<size_t>(dst.w) * dst.h);
        for (int y = 0; y < dst.h; ++y) {
            for (int x = 0; x < dst.w; ++x) {
                const uint32_t* p = &src.px[static_cast<size_t>(y * 2) * src.w + x * 2];
                const uint32_t a = p[0], b = p[1], c = p[src.w], d = p[src.w + 1];
                auto avg = [&](uint32_t (*ch)(uint32_t)) { return (ch(a) + ch(b) + ch(c) + ch(d) + 2) >> 2; };
                dst.px[static_cast<size_t>(y) * dst.w + x] = pack(avg(chR), avg(chG), avg(chB), avg(chA));
            }
        }
        t.levels.push_back(std::move(dst));
    }
}

struct Clip {
    int x0, y0, x1, y1;  // x1, y1 exclus
};

struct Target {
    uint32_t* px;
    int stride;
};

// ---------------------------------------------------------------- Rectangle aligné (texte, fonds)

// v0 = haut gauche, v1 = haut droit, v2 = bas droit, v3 = bas gauche (ordre d'ImDrawList::PrimRect).
bool isAxisQuad(const ImDrawVert& v0, const ImDrawVert& v1, const ImDrawVert& v2, const ImDrawVert& v3) {
    return v0.pos.y == v1.pos.y && v1.pos.x == v2.pos.x && v2.pos.y == v3.pos.y && v3.pos.x == v0.pos.x &&
           v0.uv.y == v1.uv.y && v1.uv.x == v2.uv.x && v2.uv.y == v3.uv.y && v3.uv.x == v0.uv.x && v0.col == v1.col &&
           v1.col == v2.col && v2.col == v3.col && v0.pos.x != v1.pos.x && v0.pos.y != v3.pos.y;
}

void drawQuad(const Target& t, const Clip& clip, const ImVec2& off, const ImDrawVert& v0, const ImDrawVert& v2,
              const Texture* tex) {
    float xa = v0.pos.x - off.x, xb = v2.pos.x - off.x;
    float ya = v0.pos.y - off.y, yb = v2.pos.y - off.y;
    float ua = v0.uv.x, ub = v2.uv.x, va = v0.uv.y, vb = v2.uv.y;
    if (xa > xb) {
        std::swap(xa, xb);
        std::swap(ua, ub);
    }
    if (ya > yb) {
        std::swap(ya, yb);
        std::swap(va, vb);
    }
    const int xs = std::max(clip.x0, static_cast<int>(std::ceil(xa - 0.5f)));
    const int xe = std::min(clip.x1 - 1, static_cast<int>(std::ceil(xb - 0.5f)) - 1);
    const int ys = std::max(clip.y0, static_cast<int>(std::ceil(ya - 0.5f)));
    const int ye = std::min(clip.y1 - 1, static_cast<int>(std::ceil(yb - 0.5f)) - 1);
    if (xs > xe || ys > ye) return;

    const uint32_t col = v0.col;
    const float dudx = (ub - ua) / (xb - xa);
    const float dvdy = (vb - va) / (yb - ya);
    const bool constUv = ua == ub && va == vb;

    // Couleur unie (pas de texture ou texel unique).
    if (!tex || constUv) {
        uint32_t c = col;
        if (tex) {
            if (tex->alphaOnly) c = pack(chR(col), chG(col), chB(col), mul255(chA(col), sampleAlpha(*tex, ua, va)));
            else c = modulate(col, sampleNearest(tex->levels[0], ua, va));
        }
        const uint32_t a = chA(c);
        if (a == 0) return;
        for (int y = ys; y <= ye; ++y) {
            uint32_t* row = t.px + static_cast<size_t>(y) * t.stride;
            if (a == 255) {
                std::fill(row + xs, row + xe + 1, pack(chR(c), chG(c), chB(c), 255));
            } else {
                for (int x = xs; x <= xe; ++x) blendColor(row[x], c);
            }
        }
        return;
    }

    const uint32_t cr = chR(col), cg = chG(col), cb = chB(col), ca = chA(col);
    if (tex->alphaOnly) {
        // Texte : un texel par pixel en général.
        for (int y = ys; y <= ye; ++y) {
            const float v = va + (static_cast<float>(y) + 0.5f - ya) * dvdy;
            const int ty = std::clamp(static_cast<int>(v * tex->h), 0, tex->h - 1);
            const uint8_t* src = &tex->alpha[static_cast<size_t>(ty) * tex->w];
            uint32_t* row = t.px + static_cast<size_t>(y) * t.stride;
            float u = ua + (static_cast<float>(xs) + 0.5f - xa) * dudx;
            for (int x = xs; x <= xe; ++x, u += dudx) {
                const int tx = std::clamp(static_cast<int>(u * tex->w), 0, tex->w - 1);
                const uint32_t a = src[tx];
                if (a) blend(row[x], cr, cg, cb, mul255(ca, a));
            }
        }
        return;
    }

    const float rho = std::max(std::fabs(dudx) * tex->levels[0].w, std::fabs(dvdy) * tex->levels[0].h);
    const Level& level = pickLevel(*tex, rho);
    const bool exact = std::fabs(rho - 1.0f) < 0.01f;
    for (int y = ys; y <= ye; ++y) {
        const float v = va + (static_cast<float>(y) + 0.5f - ya) * dvdy;
        uint32_t* row = t.px + static_cast<size_t>(y) * t.stride;
        float u = ua + (static_cast<float>(xs) + 0.5f - xa) * dudx;
        for (int x = xs; x <= xe; ++x, u += dudx) {
            const uint32_t texel = exact ? sampleNearest(level, u, v) : sampleBilinear(level, u, v);
            const uint32_t a = mul255(ca, chA(texel));
            if (a) blend(row[x], mul255(cr, chR(texel)), mul255(cg, chG(texel)), mul255(cb, chB(texel)), a);
        }
    }
}

// ---------------------------------------------------------------- Triangle quelconque

void drawTriangle(const Target& t, const Clip& clip, const ImVec2& off, const ImDrawVert* a, const ImDrawVert* b,
                  const ImDrawVert* c, const Texture* tex) {
    float x0 = a->pos.x - off.x, y0 = a->pos.y - off.y;
    float x1 = b->pos.x - off.x, y1 = b->pos.y - off.y;
    float x2 = c->pos.x - off.x, y2 = c->pos.y - off.y;
    float area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0);
    if (std::fabs(area) < 1e-6f) return;
    if (area < 0.0f) {
        std::swap(b, c);
        std::swap(x1, x2);
        std::swap(y1, y2);
        area = -area;
    }

    const int bx0 = std::max(clip.x0, static_cast<int>(std::floor(std::min({x0, x1, x2}))));
    const int bx1 = std::min(clip.x1 - 1, static_cast<int>(std::ceil(std::max({x0, x1, x2}))));
    const int by0 = std::max(clip.y0, static_cast<int>(std::floor(std::min({y0, y1, y2}))));
    const int by1 = std::min(clip.y1 - 1, static_cast<int>(std::ceil(std::max({y0, y1, y2}))));
    if (bx0 > bx1 || by0 > by1) return;

    // Arêtes : E(p) = A*x + B*y + C >= 0 à l'intérieur. Arête i = opposée au sommet i.
    struct Edge {
        float A, B, C;
        bool topLeft;
    };
    auto edge = [](float ax, float ay, float bx, float by) {
        Edge e;
        e.A = ay - by;
        e.B = bx - ax;
        e.C = -e.A * ax - e.B * ay;
        e.topLeft = e.A > 0.0f || (e.A == 0.0f && e.B > 0.0f);
        return e;
    };
    const Edge e[3] = {edge(x1, y1, x2, y2), edge(x2, y2, x0, y0), edge(x0, y0, x1, y1)};

    // Interpolation linéaire : attr(x, y) = gx*x + gy*y + g0.
    struct Plane {
        float gx, gy, g0;
        float at(float x, float y) const { return gx * x + gy * y + g0; }
    };
    const float inv = 1.0f / area;
    auto plane = [&](float v0, float v1, float v2) {
        Plane p;
        p.gx = (e[0].A * v0 + e[1].A * v1 + e[2].A * v2) * inv;
        p.gy = (e[0].B * v0 + e[1].B * v1 + e[2].B * v2) * inv;
        p.g0 = (e[0].C * v0 + e[1].C * v1 + e[2].C * v2) * inv;
        return p;
    };

    const bool constCol = a->col == b->col && b->col == c->col;
    const bool constUv = a->uv.x == b->uv.x && b->uv.x == c->uv.x && a->uv.y == b->uv.y && b->uv.y == c->uv.y;

    // Cas le plus courant : couleur unie (formes pleines, sans texture réelle).
    bool solid = false;
    uint32_t solidColor = a->col;
    if (constCol && (constUv || !tex)) {
        solid = true;
        if (tex) {
            if (tex->alphaOnly) {
                solidColor = pack(chR(a->col), chG(a->col), chB(a->col),
                                  mul255(chA(a->col), sampleAlpha(*tex, a->uv.x, a->uv.y)));
            } else {
                solidColor = modulate(a->col, sampleNearest(tex->levels[0], a->uv.x, a->uv.y));
            }
        }
        if (chA(solidColor) == 0) return;
    }

    Plane pr{}, pg{}, pb{}, pa{}, pu{}, pv{};
    if (!solid) {
        if (!constCol) {
            pr = plane(chR(a->col), chR(b->col), chR(c->col));
            pg = plane(chG(a->col), chG(b->col), chG(c->col));
            pb = plane(chB(a->col), chB(b->col), chB(c->col));
            pa = plane(chA(a->col), chA(b->col), chA(c->col));
        }
        if (tex && !constUv) {
            pu = plane(a->uv.x, b->uv.x, c->uv.x);
            pv = plane(a->uv.y, b->uv.y, c->uv.y);
        }
    }
    const Level* level = nullptr;
    if (!solid && tex && !tex->alphaOnly) {
        const float w = static_cast<float>(tex->levels[0].w), h = static_cast<float>(tex->levels[0].h);
        const float rho = std::max(std::hypot(pu.gx * w, pv.gx * h), std::hypot(pu.gy * w, pv.gy * h));
        level = &pickLevel(*tex, rho);
    }
    const uint32_t cc = a->col;

    for (int y = by0; y <= by1; ++y) {
        const float py = static_cast<float>(y) + 0.5f;
        int xl = bx0, xr = bx1;
        bool empty = false;
        for (const Edge& ed : e) {
            const float k = ed.B * py + ed.C;
            if (ed.A > 0.0f) {
                const float bound = -k / ed.A - 0.5f;
                const int xs = ed.topLeft ? static_cast<int>(std::ceil(bound)) : static_cast<int>(std::floor(bound)) + 1;
                xl = std::max(xl, xs);
            } else if (ed.A < 0.0f) {
                const float bound = -k / ed.A - 0.5f;
                const int xe = ed.topLeft ? static_cast<int>(std::floor(bound)) : static_cast<int>(std::ceil(bound)) - 1;
                xr = std::min(xr, xe);
            } else if (ed.topLeft ? k < 0.0f : k <= 0.0f) {
                empty = true;
            }
        }
        if (empty || xl > xr) continue;
        uint32_t* row = t.px + static_cast<size_t>(y) * t.stride;

        if (solid) {
            if (chA(solidColor) == 255) {
                std::fill(row + xl, row + xr + 1, solidColor);
            } else {
                for (int x = xl; x <= xr; ++x) blendColor(row[x], solidColor);
            }
            continue;
        }

        const float px0 = static_cast<float>(xl) + 0.5f;
        float r = 0, g = 0, bl = 0, al = 0, u = a->uv.x, v = a->uv.y;
        if (!constCol) {
            r = pr.at(px0, py);
            g = pg.at(px0, py);
            bl = pb.at(px0, py);
            al = pa.at(px0, py);
        }
        if (tex && !constUv) {
            u = pu.at(px0, py);
            v = pv.at(px0, py);
        }
        for (int x = xl; x <= xr; ++x) {
            uint32_t sr, sg, sb, sa;
            if (constCol) {
                sr = chR(cc);
                sg = chG(cc);
                sb = chB(cc);
                sa = chA(cc);
            } else {
                sr = static_cast<uint32_t>(std::clamp(r, 0.0f, 255.0f) + 0.5f);
                sg = static_cast<uint32_t>(std::clamp(g, 0.0f, 255.0f) + 0.5f);
                sb = static_cast<uint32_t>(std::clamp(bl, 0.0f, 255.0f) + 0.5f);
                sa = static_cast<uint32_t>(std::clamp(al, 0.0f, 255.0f) + 0.5f);
                r += pr.gx;
                g += pg.gx;
                bl += pb.gx;
                al += pa.gx;
            }
            if (tex) {
                if (tex->alphaOnly) {
                    sa = mul255(sa, sampleAlpha(*tex, u, v));
                } else {
                    const uint32_t texel = sampleBilinear(*level, u, v);
                    sr = mul255(sr, chR(texel));
                    sg = mul255(sg, chG(texel));
                    sb = mul255(sb, chB(texel));
                    sa = mul255(sa, chA(texel));
                }
                if (!constUv) {
                    u += pu.gx;
                    v += pv.gx;
                }
            }
            blend(row[x], sr, sg, sb, sa);
        }
    }
}

void copyRect(Texture& t, ImTextureData* tex, int x, int y, int w, int h) {
    for (int j = y; j < y + h; ++j) {
        const unsigned char* src = static_cast<const unsigned char*>(tex->GetPixelsAt(x, j));
        if (t.alphaOnly) {
            uint8_t* dst = &t.alpha[static_cast<size_t>(j) * t.w + x];
            if (tex->Format == ImTextureFormat_Alpha8) {
                std::memcpy(dst, src, static_cast<size_t>(w));
            } else {
                for (int i = 0; i < w; ++i) dst[i] = src[i * 4 + 3];
            }
        } else {
            uint32_t* dst = &t.levels[0].px[static_cast<size_t>(j) * t.w + x];
            if (tex->Format == ImTextureFormat_Alpha8) {
                for (int i = 0; i < w; ++i) dst[i] = pack(255, 255, 255, src[i]);
            } else {
                std::memcpy(dst, src, static_cast<size_t>(w) * 4);
            }
        }
    }
}

void updateTexture(ImTextureData* tex) {
    if (tex->Status == ImTextureStatus_WantCreate) {
        auto* t = new Texture();
        t->w = tex->Width;
        t->h = tex->Height;
        t->alphaOnly = tex->Format == ImTextureFormat_Alpha8 || !tex->UseColors;
        if (t->alphaOnly) {
            t->alpha.assign(static_cast<size_t>(t->w) * t->h, 0);
        } else {
            Level l;
            l.w = t->w;
            l.h = t->h;
            l.px.assign(static_cast<size_t>(t->w) * t->h, 0);
            t->levels.push_back(std::move(l));
        }
        copyRect(*t, tex, 0, 0, tex->Width, tex->Height);
        tex->SetTexID(asId(t));
        tex->BackendUserData = t;
        tex->SetStatus(ImTextureStatus_OK);
    } else if (tex->Status == ImTextureStatus_WantUpdates) {
        auto* t = static_cast<Texture*>(tex->BackendUserData);
        if (t) {
            for (const ImTextureRect& r : tex->Updates) copyRect(*t, tex, r.x, r.y, r.w, r.h);
        }
        tex->SetStatus(ImTextureStatus_OK);
    } else if (tex->Status == ImTextureStatus_WantDestroy && tex->UnusedFrames > 0) {
        delete static_cast<Texture*>(tex->BackendUserData);
        tex->BackendUserData = nullptr;
        tex->SetTexID(ImTextureID_Invalid);
        tex->SetStatus(ImTextureStatus_Destroyed);
    }
}

}  // namespace

void SoftRenderer::init() {
    ImGuiIO& io = ImGui::GetIO();
    io.BackendRendererName = "sb_soft";
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    // Image des polices en Alpha8 (4 fois moins de mémoire). Si une police a déjà été ajoutée,
    // son image existe déjà : on garde son format. Sinon ImGui s'arrête au premier agrandissement,
    // en recopiant l'ancienne image dans la nouvelle (formats différents) : plantage vu sur la Switch.
    ImFontAtlas* atlas = io.Fonts;
    atlas->TexDesiredFormat = atlas->TexData ? atlas->TexData->Format : ImTextureFormat_Alpha8;
}

void SoftRenderer::shutdown() {
    for (ImTextureData* tex : ImGui::GetPlatformIO().Textures) {
        if (tex->RefCount == 1 && tex->BackendUserData) {
            delete static_cast<Texture*>(tex->BackendUserData);
            tex->BackendUserData = nullptr;
            tex->SetTexID(ImTextureID_Invalid);
            tex->SetStatus(ImTextureStatus_Destroyed);
        }
    }
    ImGuiIO& io = ImGui::GetIO();
    io.BackendRendererName = nullptr;
    io.BackendFlags &= ~ImGuiBackendFlags_RendererHasTextures;
}

void SoftRenderer::render(ImDrawData* dd, uint32_t* pixels, int width, int height, int stride) {
    if (!dd) return;
    if (dd->Textures) {
        for (ImTextureData* tex : *dd->Textures) {
            if (tex->Status != ImTextureStatus_OK) updateTexture(tex);
        }
    }
    const Target target{pixels, stride};
    const ImVec2 off = dd->DisplayPos;
    for (const ImDrawList* list : dd->CmdLists) {
        const ImDrawVert* vtxBase = list->VtxBuffer.Data;
        const ImDrawIdx* idxBase = list->IdxBuffer.Data;
        for (const ImDrawCmd& cmd : list->CmdBuffer) {
            if (cmd.UserCallback) {
                if (cmd.UserCallback != ImGui::GetPlatformIO().DrawCallback_ResetRenderState) cmd.UserCallback(list, &cmd);
                continue;
            }
            Clip clip;
            clip.x0 = std::max(0, static_cast<int>(cmd.ClipRect.x - off.x));
            clip.y0 = std::max(0, static_cast<int>(cmd.ClipRect.y - off.y));
            clip.x1 = std::min(width, static_cast<int>(cmd.ClipRect.z - off.x));
            clip.y1 = std::min(height, static_cast<int>(cmd.ClipRect.w - off.y));
            if (clip.x0 >= clip.x1 || clip.y0 >= clip.y1) continue;
            const Texture* tex = asTexture(cmd.GetTexID());
            const ImDrawVert* vtx = vtxBase + cmd.VtxOffset;
            const ImDrawIdx* idx = idxBase + cmd.IdxOffset;
            const unsigned n = cmd.ElemCount;
            unsigned i = 0;
            while (i + 3 <= n) {
                if (i + 6 <= n && idx[i + 3] == idx[i] && idx[i + 4] == idx[i + 2]) {
                    const ImDrawVert& v0 = vtx[idx[i]];
                    const ImDrawVert& v1 = vtx[idx[i + 1]];
                    const ImDrawVert& v2 = vtx[idx[i + 2]];
                    const ImDrawVert& v3 = vtx[idx[i + 5]];
                    if (isAxisQuad(v0, v1, v2, v3)) {
                        drawQuad(target, clip, off, v0, v2, tex);
                        i += 6;
                        continue;
                    }
                }
                drawTriangle(target, clip, off, &vtx[idx[i]], &vtx[idx[i + 1]], &vtx[idx[i + 2]], tex);
                i += 3;
            }
        }
    }
}

ImTextureID SoftRenderer::createTexture(int width, int height, const uint8_t* rgba) {
    if (width <= 0 || height <= 0 || !rgba) return ImTextureID_Invalid;
    auto* t = new Texture();
    t->w = width;
    t->h = height;
    Level l;
    l.w = width;
    l.h = height;
    l.px.resize(static_cast<size_t>(width) * height);
    std::memcpy(l.px.data(), rgba, l.px.size() * 4);
    t->levels.push_back(std::move(l));
    buildLevels(*t);
    return asId(t);
}

void SoftRenderer::destroyTexture(ImTextureID id) { delete asTexture(id); }

}  // namespace sb::ui
