#include "jpeg.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace sb::jpeg {

namespace {

// Ordre des coefficients dans le fichier (zigzag) -> position dans le bloc 8 x 8.
constexpr uint8_t kZigzag[64] = {0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,
                                 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
                                 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
                                 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};

constexpr int kMaxPadding = 64;  // octets nuls ajoutés au-delà des données (fichier coupé) : refusé

struct Huffman {
    bool defined = false;
    int total = 0;
    int maxcode[17] = {};  // plus grand code de chaque longueur (-1 : aucun)
    int mincode[17] = {};
    int valptr[17] = {};
    uint8_t values[256] = {};
};

struct Component {
    int id = 0, h = 1, v = 1, tq = 0;
    int td = 0, ta = 0;
    int pred = 0;
    int planeW = 0, planeH = 0;
    std::vector<uint8_t> plane;
    bool seen = false;
};

// IDCT : kCos[x][u] = C(u) cos((2x + 1) u pi / 16), C(0) = 1 / racine de 2.
struct CosTable {
    float c[8][8];
    CosTable() {
        for (int x = 0; x < 8; ++x) {
            for (int u = 0; u < 8; ++u) {
                const double cu = u == 0 ? 1.0 / std::sqrt(2.0) : 1.0;
                c[x][u] = static_cast<float>(cu * std::cos((2 * x + 1) * u * 3.14159265358979323846 / 16.0));
            }
        }
    }
};

const CosTable& cosTable() {
    static const CosTable table;
    return table;
}

uint8_t toByte(float v) {
    const int i = static_cast<int>(v + (v >= 0.0f ? 0.5f : -0.5f));
    return static_cast<uint8_t>(std::clamp(i, 0, 255));
}

int clampCoef(long long v) { return static_cast<int>(std::clamp<long long>(v, -(1 << 24), 1 << 24)); }

void idct(const int* coef, uint8_t* out, int stride) {
    const auto& t = cosTable().c;
    float tmp[64];
    for (int v = 0; v < 8; ++v) {
        const int* row = coef + v * 8;
        for (int x = 0; x < 8; ++x) {
            float s = 0.0f;
            for (int u = 0; u < 8; ++u) s += t[x][u] * static_cast<float>(row[u]);
            tmp[v * 8 + x] = s;
        }
    }
    for (int x = 0; x < 8; ++x) {
        for (int y = 0; y < 8; ++y) {
            float s = 0.0f;
            for (int v = 0; v < 8; ++v) s += t[y][v] * tmp[v * 8 + x];
            out[y * stride + x] = toByte(s * 0.25f + 128.0f);
        }
    }
}

class Decoder {
public:
    Decoder(const std::string& data, int maxSide)
        : p_(reinterpret_cast<const uint8_t*>(data.data())), n_(data.size()), maxSide_(maxSide) {}

    bool run(int& width, int& height, std::vector<uint8_t>& rgba) {
        if (n_ < 4 || p_[0] != 0xFF || p_[1] != 0xD8) return false;
        pos_ = 2;
        for (;;) {
            uint8_t m = 0;
            if (!nextMarker(m) || m == 0xD9) break;  // fin (EOI, ou fichier fini juste après l'image)
            if ((m >= 0xD0 && m <= 0xD7) || m == 0x01) continue;  // sans longueur
            if (n_ - pos_ < 2) return false;
            const size_t len = (static_cast<size_t>(p_[pos_]) << 8) | p_[pos_ + 1];
            if (len < 2 || len - 2 > n_ - pos_ - 2) return false;
            pos_ += 2;
            const size_t end = pos_ + len - 2;
            bool ok = true;
            switch (m) {
                case 0xC0:  // baseline
                case 0xC1:  // séquentiel étendu (8 bits seulement)
                    ok = readFrame(end);
                    break;
                case 0xC4: ok = readHuffman(end); break;
                case 0xDB: ok = readQuant(end); break;
                case 0xDD:
                    ok = end - pos_ == 2;
                    if (ok) restart_ = (p_[pos_] << 8) | p_[pos_ + 1];
                    break;
                case 0xDA:
                    if (!readScan(end)) return false;
                    continue;  // pos_ est après les données de l'image
                case 0xEE: readAdobe(end); break;
                default:
                    // Progressif, sans perte, arithmétique... : pas lu.
                    if (m >= 0xC2 && m <= 0xCF && m != 0xC8 && m != 0xCC) return false;
                    break;
            }
            if (!ok) return false;
            pos_ = end;
        }
        if (!frame_ || !scanned_) return false;
        for (int i = 0; i < ncomp_; ++i) {
            if (!comp_[i].seen) return false;
        }
        toRgba(rgba);
        width = width_;
        height = height_;
        return true;
    }

private:
    const uint8_t* p_;
    size_t n_;
    size_t pos_ = 0;
    int maxSide_;
    uint16_t qt_[4][64] = {};
    bool qtDefined_[4] = {};
    Huffman dc_[4], ac_[4];
    Component comp_[3];
    int ncomp_ = 0;
    int width_ = 0, height_ = 0, hmax_ = 1, vmax_ = 1, mcusX_ = 0, mcusY_ = 0;
    int restart_ = 0;
    int adobeTransform_ = -1;
    bool frame_ = false, scanned_ = false;
    // Lecture des bits des données de l'image.
    uint32_t bits_ = 0;
    int count_ = 0;
    bool marker_ = false;
    int padding_ = 0;

    // Prochain marqueur (0xFF xx) ; les octets 0xFF de remplissage sont sautés.
    bool nextMarker(uint8_t& m) {
        while (pos_ < n_) {
            if (p_[pos_] != 0xFF) {
                ++pos_;
                continue;
            }
            while (pos_ < n_ && p_[pos_] == 0xFF) ++pos_;
            if (pos_ >= n_) return false;
            m = p_[pos_++];
            if (m != 0x00) return true;
        }
        return false;
    }

    bool readQuant(size_t end) {
        while (pos_ < end) {
            const int pq = p_[pos_] >> 4, tq = p_[pos_] & 15;
            ++pos_;
            if (pq > 1 || tq > 3 || end - pos_ < static_cast<size_t>(pq ? 128 : 64)) return false;
            for (int k = 0; k < 64; ++k) {
                if (pq) {
                    qt_[tq][k] = static_cast<uint16_t>((p_[pos_] << 8) | p_[pos_ + 1]);
                    pos_ += 2;
                } else {
                    qt_[tq][k] = p_[pos_++];
                }
            }
            qtDefined_[tq] = true;
        }
        return pos_ == end;
    }

    bool readHuffman(size_t end) {
        while (pos_ < end) {
            const int tc = p_[pos_] >> 4, th = p_[pos_] & 15;
            ++pos_;
            if (tc > 1 || th > 3 || end - pos_ < 16) return false;
            int counts[17] = {};
            int total = 0;
            for (int len = 1; len <= 16; ++len) total += counts[len] = p_[pos_++];
            if (total > 256 || end - pos_ < static_cast<size_t>(total)) return false;
            Huffman& h = tc ? ac_[th] : dc_[th];
            h = Huffman();
            std::memcpy(h.values, p_ + pos_, static_cast<size_t>(total));
            pos_ += static_cast<size_t>(total);
            int code = 0, k = 0;
            for (int len = 1; len <= 16; ++len) {
                h.valptr[len] = k;
                h.mincode[len] = code;
                code += counts[len];
                k += counts[len];
                h.maxcode[len] = counts[len] ? code - 1 : -1;
                if (code > (1 << len)) return false;  // plus de codes que de place : table fausse
                code <<= 1;
            }
            h.total = total;
            h.defined = true;
        }
        return pos_ == end;
    }

    bool readFrame(size_t end) {
        if (frame_ || end - pos_ < 6) return false;
        const int precision = p_[pos_];
        height_ = (p_[pos_ + 1] << 8) | p_[pos_ + 2];
        width_ = (p_[pos_ + 3] << 8) | p_[pos_ + 4];
        ncomp_ = p_[pos_ + 5];
        pos_ += 6;
        if (precision != 8 || width_ <= 0 || height_ <= 0 || width_ > maxSide_ || height_ > maxSide_) return false;
        if ((ncomp_ != 1 && ncomp_ != 3) || end - pos_ != static_cast<size_t>(ncomp_) * 3) return false;
        for (int i = 0; i < ncomp_; ++i) {
            Component& c = comp_[i];
            c.id = p_[pos_];
            c.h = p_[pos_ + 1] >> 4;
            c.v = p_[pos_ + 1] & 15;
            c.tq = p_[pos_ + 2];
            pos_ += 3;
            if (c.h < 1 || c.h > 4 || c.v < 1 || c.v > 4 || c.tq > 3) return false;
            for (int j = 0; j < i; ++j) {
                if (comp_[j].id == c.id) return false;
            }
            hmax_ = std::max(hmax_, c.h);
            vmax_ = std::max(vmax_, c.v);
        }
        mcusX_ = (width_ + 8 * hmax_ - 1) / (8 * hmax_);
        mcusY_ = (height_ + 8 * vmax_ - 1) / (8 * vmax_);
        for (int i = 0; i < ncomp_; ++i) {
            Component& c = comp_[i];
            c.planeW = mcusX_ * c.h * 8;
            c.planeH = mcusY_ * c.v * 8;
            c.plane.assign(static_cast<size_t>(c.planeW) * static_cast<size_t>(c.planeH), 0);
        }
        frame_ = true;
        return true;
    }

    // Marqueur Adobe : transform 0 = composantes RVB (pas YCbCr).
    void readAdobe(size_t end) {
        if (end - pos_ >= 12 && std::memcmp(p_ + pos_, "Adobe", 5) == 0) adobeTransform_ = p_[pos_ + 11];
    }

    bool readScan(size_t end) {
        if (!frame_ || end - pos_ < 1) return false;
        const int ns = p_[pos_++];
        if (ns < 1 || ns > ncomp_ || end - pos_ != static_cast<size_t>(ns) * 2 + 3) return false;
        Component* sc[3] = {};
        int blocks = 0;
        for (int i = 0; i < ns; ++i) {
            const int id = p_[pos_], td = p_[pos_ + 1] >> 4, ta = p_[pos_ + 1] & 15;
            pos_ += 2;
            Component* c = nullptr;
            for (int j = 0; j < ncomp_; ++j) {
                if (comp_[j].id == id) c = &comp_[j];
            }
            // Séquentiel : chaque composante dans un seul passage (sinon, travail sans fin borné que par la taille).
            if (!c || c->seen || td > 3 || ta > 3 || !dc_[td].defined || !ac_[ta].defined || !qtDefined_[c->tq]) {
                return false;
            }
            for (int j = 0; j < i; ++j) {
                if (sc[j] == c) return false;
            }
            c->td = td;
            c->ta = ta;
            sc[i] = c;
            blocks += c->h * c->v;
        }
        const int ss = p_[pos_], se = p_[pos_ + 1], a = p_[pos_ + 2];
        pos_ += 3;
        if (ss != 0 || se != 63 || a != 0 || (ns > 1 && blocks > 10)) return false;
        return decodeScan(sc, ns);
    }

    void fill() {
        while (count_ <= 24) {
            uint32_t b = 0;
            if (!marker_ && pos_ < n_) {
                const uint8_t c = p_[pos_];
                if (c != 0xFF) {
                    b = c;
                    ++pos_;
                } else if (pos_ + 1 < n_ && p_[pos_ + 1] == 0x00) {
                    b = 0xFF;
                    pos_ += 2;
                } else {
                    marker_ = true;  // fin des données : des zéros ensuite
                    ++padding_;
                }
            } else {
                ++padding_;
            }
            bits_ |= b << (24 - count_);
            count_ += 8;
        }
    }

    int bits(int n) {  // 1 à 16 bits
        if (count_ < n) fill();
        const int v = static_cast<int>(bits_ >> (32 - n));
        bits_ <<= n;
        count_ -= n;
        return v;
    }

    int huffman(const Huffman& h) {
        int code = 0;
        for (int len = 1; len <= 16; ++len) {
            code = (code << 1) | bits(1);
            if (h.maxcode[len] >= 0 && code <= h.maxcode[len]) {
                const int i = h.valptr[len] + code - h.mincode[len];
                return i >= 0 && i < h.total ? h.values[i] : -1;
            }
        }
        return -1;
    }

    int extend(int s) {
        if (s == 0) return 0;
        int v = bits(s);
        if (v < (1 << (s - 1))) v -= (1 << s) - 1;
        return v;
    }

    bool block(Component& c, int* coef) {
        std::fill(coef, coef + 64, 0);
        const int t = huffman(dc_[c.td]);
        if (t < 0 || t > 11) return false;
        c.pred = std::clamp(c.pred + extend(t), -65535, 65535);
        const uint16_t* q = qt_[c.tq];
        coef[0] = clampCoef(static_cast<long long>(c.pred) * q[0]);
        const Huffman& ac = ac_[c.ta];
        for (int k = 1; k < 64;) {
            const int rs = huffman(ac);
            if (rs < 0) return false;
            const int r = rs >> 4, s = rs & 15;
            if (s == 0) {
                if (r != 15) break;  // fin du bloc
                k += 16;
                continue;
            }
            k += r;
            if (k > 63) return false;
            coef[kZigzag[k]] = clampCoef(static_cast<long long>(extend(s)) * q[k]);
            ++k;
        }
        return padding_ <= kMaxPadding;
    }

    // Marqueur de reprise RSTn : les données repartent sur un octet entier, prédictions à zéro.
    bool nextRestart() {
        bits_ = 0;
        count_ = 0;
        for (int skipped = 0; pos_ + 1 < n_ && skipped < 8; ++skipped, ++pos_) {
            if (p_[pos_] == 0xFF && p_[pos_ + 1] >= 0xD0 && p_[pos_ + 1] <= 0xD7) {
                pos_ += 2;
                marker_ = false;
                padding_ = 0;
                return true;
            }
        }
        return false;
    }

    bool decodeScan(Component* const* sc, int ns) {
        bits_ = 0;
        count_ = 0;
        marker_ = false;
        padding_ = 0;
        for (int i = 0; i < ns; ++i) sc[i]->pred = 0;
        int coef[64];
        // Une seule composante : ses blocs l'un après l'autre ; sinon par groupes (MCU).
        int bw = mcusX_, total = mcusX_ * mcusY_;
        if (ns == 1) {
            const Component& c = *sc[0];
            const int cw = (width_ * c.h + hmax_ - 1) / hmax_, ch = (height_ * c.v + vmax_ - 1) / vmax_;
            bw = (cw + 7) / 8;
            total = bw * ((ch + 7) / 8);
        }
        for (int m = 0; m < total; ++m) {
            if (restart_ > 0 && m > 0 && m % restart_ == 0) {
                if (!nextRestart()) return false;
                for (int i = 0; i < ns; ++i) sc[i]->pred = 0;
            }
            const int mx = m % bw, my = m / bw;
            if (ns == 1) {
                Component& c = *sc[0];
                if (!block(c, coef)) return false;
                idct(coef, &c.plane[static_cast<size_t>(my * 8) * c.planeW + mx * 8], c.planeW);
                continue;
            }
            for (int i = 0; i < ns; ++i) {
                Component& c = *sc[i];
                for (int v = 0; v < c.v; ++v) {
                    for (int h = 0; h < c.h; ++h) {
                        if (!block(c, coef)) return false;
                        const size_t y = static_cast<size_t>((my * c.v + v) * 8), x = static_cast<size_t>((mx * c.h + h) * 8);
                        idct(coef, &c.plane[y * c.planeW + x], c.planeW);
                    }
                }
            }
        }
        for (int i = 0; i < ns; ++i) sc[i]->seen = true;
        scanned_ = true;
        return true;
    }

    uint8_t sample(const Component& c, int x, int y) const {
        return c.plane[static_cast<size_t>(y * c.v / vmax_) * c.planeW + static_cast<size_t>(x * c.h / hmax_)];
    }

    void toRgba(std::vector<uint8_t>& rgba) const {
        rgba.assign(static_cast<size_t>(width_) * height_ * 4, 255);
        const bool rgb = ncomp_ == 3 && (adobeTransform_ == 0 || (comp_[0].id == 'R' && comp_[1].id == 'G' && comp_[2].id == 'B'));
        uint8_t* out = rgba.data();
        for (int y = 0; y < height_; ++y) {
            for (int x = 0; x < width_; ++x, out += 4) {
                if (ncomp_ == 1) {
                    out[0] = out[1] = out[2] = sample(comp_[0], x, y);
                    continue;
                }
                const float a = sample(comp_[0], x, y), b = sample(comp_[1], x, y), c = sample(comp_[2], x, y);
                if (rgb) {
                    out[0] = static_cast<uint8_t>(a);
                    out[1] = static_cast<uint8_t>(b);
                    out[2] = static_cast<uint8_t>(c);
                } else {  // YCbCr (JFIF)
                    out[0] = toByte(a + 1.402f * (c - 128.0f));
                    out[1] = toByte(a - 0.344136f * (b - 128.0f) - 0.714136f * (c - 128.0f));
                    out[2] = toByte(a + 1.772f * (b - 128.0f));
                }
            }
        }
    }
};

}  // namespace

bool decode(const std::string& data, int maxSide, int& width, int& height, std::vector<uint8_t>& rgba) {
    if (maxSide <= 0 || data.size() > 64u * 1024 * 1024) return false;
    Decoder d(data, maxSide);
    std::vector<uint8_t> out;
    int w = 0, h = 0;
    if (!d.run(w, h, out)) return false;
    width = w;
    height = h;
    rgba = std::move(out);
    return true;
}

}  // namespace sb::jpeg
