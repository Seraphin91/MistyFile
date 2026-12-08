#include "qr.hpp"

#include <algorithm>
#include <cstdlib>

namespace sb::qr {
namespace {

constexpr int kMaxVersion = 10;
// Correction M, versions 1 à 10 (index 0 inutilisé) : octets de correction par bloc, nombre de blocs.
constexpr int kEccPerBlock[kMaxVersion + 1] = {0, 10, 16, 26, 18, 24, 16, 18, 22, 22, 26};
constexpr int kBlocks[kMaxVersion + 1] = {0, 1, 1, 1, 2, 2, 4, 4, 4, 5, 5};
constexpr int kLevelM = 0;  // bits du niveau M dans le format

// Modules qui portent des données (motifs fixes retirés).
int rawDataModules(int ver) {
    int result = (16 * ver + 128) * ver + 64;
    if (ver >= 2) {
        const int align = ver / 7 + 2;
        result -= (25 * align - 10) * align - 55;
        if (ver >= 7) result -= 36;
    }
    return result;
}

// Multiplication dans GF(256), polynôme 0x11D.
uint8_t gfMul(uint8_t x, uint8_t y) {
    int z = 0;
    for (int i = 7; i >= 0; --i) {
        z = (z << 1) ^ ((z >> 7) * 0x11D);
        z ^= ((y >> i) & 1) * x;
    }
    return static_cast<uint8_t>(z);
}

std::vector<uint8_t> rsDivisor(int degree) {
    std::vector<uint8_t> result(static_cast<size_t>(degree), 0);
    result.back() = 1;
    uint8_t root = 1;
    for (int i = 0; i < degree; ++i) {
        for (size_t j = 0; j < result.size(); ++j) {
            result[j] = gfMul(result[j], root);
            if (j + 1 < result.size()) result[j] ^= result[j + 1];
        }
        root = gfMul(root, 0x02);
    }
    return result;
}

std::vector<uint8_t> rsRemainder(const std::vector<uint8_t>& data, const std::vector<uint8_t>& divisor) {
    std::vector<uint8_t> result(divisor.size(), 0);
    for (uint8_t b : data) {
        const uint8_t factor = b ^ result.front();
        result.erase(result.begin());
        result.push_back(0);
        for (size_t i = 0; i < result.size(); ++i) result[i] ^= gfMul(divisor[i], factor);
    }
    return result;
}

std::vector<int> alignmentPositions(int ver, int size) {
    if (ver == 1) return {};
    const int count = ver / 7 + 2;
    const int step = (ver * 4 + count * 2 + 1) / (count * 2 - 2) * 2;
    std::vector<int> result = {6};
    for (int pos = size - 7; static_cast<int>(result.size()) < count; pos -= step) result.insert(result.begin() + 1, pos);
    return result;
}

class Grid {
public:
    explicit Grid(int ver) : ver_(ver), size_(ver * 4 + 17), dark_(cells(), 0), fixed_(cells(), 0) {}

    int size() const { return size_; }
    std::vector<uint8_t>& modules() { return dark_; }

    void drawFixedPatterns() {
        for (int i = 0; i < size_; ++i) {  // lignes de synchronisation
            setFixed(6, i, i % 2 == 0);
            setFixed(i, 6, i % 2 == 0);
        }
        finder(3, 3);
        finder(size_ - 4, 3);
        finder(3, size_ - 4);
        const std::vector<int> pos = alignmentPositions(ver_, size_);
        const size_t n = pos.size();
        for (size_t i = 0; i < n; ++i) {
            for (size_t j = 0; j < n; ++j) {
                if ((i == 0 && j == 0) || (i == 0 && j == n - 1) || (i == n - 1 && j == 0)) continue;  // repères
                for (int dy = -2; dy <= 2; ++dy) {
                    for (int dx = -2; dx <= 2; ++dx) {
                        setFixed(pos[i] + dx, pos[j] + dy, std::max(std::abs(dx), std::abs(dy)) != 1);
                    }
                }
            }
        }
        drawFormat(0);  // réserve la place ; les vrais bits une fois le masque choisi
        drawVersion();
    }

    void drawFormat(int mask) {
        const uint32_t bits = formatBits(kLevelM, mask);
        auto bit = [bits](int i) { return ((bits >> i) & 1) != 0; };
        for (int i = 0; i <= 5; ++i) setFixed(8, i, bit(i));
        setFixed(8, 7, bit(6));
        setFixed(8, 8, bit(7));
        setFixed(7, 8, bit(8));
        for (int i = 9; i < 15; ++i) setFixed(14 - i, 8, bit(i));
        for (int i = 0; i < 8; ++i) setFixed(size_ - 1 - i, 8, bit(i));
        for (int i = 8; i < 15; ++i) setFixed(8, size_ - 15 + i, bit(i));
        setFixed(8, size_ - 8, true);  // module toujours foncé
    }

    // Données en zigzag, deux colonnes à la fois, de droite à gauche.
    void drawCodewords(const std::vector<uint8_t>& data) {
        size_t i = 0;
        const size_t total = data.size() * 8;
        for (int right = size_ - 1; right >= 1; right -= 2) {
            if (right == 6) right = 5;  // la colonne de synchronisation est sautée
            for (int vert = 0; vert < size_; ++vert) {
                for (int j = 0; j < 2; ++j) {
                    const int x = right - j;
                    const bool upward = ((right + 1) & 2) == 0;
                    const int y = upward ? size_ - 1 - vert : vert;
                    if (!fixed_[at(x, y)] && i < total) {
                        dark_[at(x, y)] = (data[i >> 3] >> (7 - (i & 7))) & 1;
                        ++i;
                    }
                }
            }
        }
    }

    void applyMask(int mask) {  // deux fois de suite : rien n'a changé
        for (int y = 0; y < size_; ++y) {
            for (int x = 0; x < size_; ++x) {
                bool invert = false;
                switch (mask) {
                    case 0: invert = (x + y) % 2 == 0; break;
                    case 1: invert = y % 2 == 0; break;
                    case 2: invert = x % 3 == 0; break;
                    case 3: invert = (x + y) % 3 == 0; break;
                    case 4: invert = (x / 3 + y / 2) % 2 == 0; break;
                    case 5: invert = x * y % 2 + x * y % 3 == 0; break;
                    case 6: invert = (x * y % 2 + x * y % 3) % 2 == 0; break;
                    default: invert = ((x + y) % 2 + x * y % 3) % 2 == 0; break;
                }
                if (invert && !fixed_[at(x, y)]) dark_[at(x, y)] ^= 1;
            }
        }
    }

    // Pénalité de la norme : plus elle est basse, plus le code se lit facilement.
    long penalty() const {
        long result = 0;
        auto lines = [&](bool rows) {
            for (int a = 0; a < size_; ++a) {
                int run = 0;
                uint8_t color = 2;
                std::vector<uint8_t> line(static_cast<size_t>(size_));
                for (int b = 0; b < size_; ++b) {
                    const uint8_t c = rows ? dark_[at(b, a)] : dark_[at(a, b)];
                    line[static_cast<size_t>(b)] = c;
                    if (c == color) {
                        ++run;
                        if (run == 5) result += 3;
                        else if (run > 5) result += 1;
                    } else {
                        color = c;
                        run = 1;
                    }
                }
                // Motif « 1:1:3:1:1 » (comme un repère) bordé de 4 modules clairs d'un côté.
                static const uint8_t kPattern[7] = {1, 0, 1, 1, 1, 0, 1};
                for (int b = 0; b + 7 <= size_; ++b) {
                    if (!std::equal(kPattern, kPattern + 7, line.begin() + b)) continue;
                    auto light = [&](int from, int to) {
                        for (int k = from; k < to; ++k) {
                            if (k >= 0 && k < size_ && line[static_cast<size_t>(k)]) return false;
                        }
                        return true;
                    };
                    if (light(b - 4, b) || light(b + 7, b + 11)) result += 40;
                }
            }
        };
        lines(true);
        lines(false);
        for (int y = 0; y + 1 < size_; ++y) {
            for (int x = 0; x + 1 < size_; ++x) {
                const uint8_t c = dark_[at(x, y)];
                if (c == dark_[at(x + 1, y)] && c == dark_[at(x, y + 1)] && c == dark_[at(x + 1, y + 1)]) result += 3;
            }
        }
        long darkCount = 0;
        for (uint8_t c : dark_) darkCount += c;
        const long total = static_cast<long>(cells());
        const long k = (std::labs(darkCount * 20 - total * 10) + total - 1) / total - 1;
        result += k * 10;
        return result;
    }

private:
    size_t cells() const { return static_cast<size_t>(size_) * static_cast<size_t>(size_); }
    size_t at(int x, int y) const { return static_cast<size_t>(y) * static_cast<size_t>(size_) + static_cast<size_t>(x); }

    void setFixed(int x, int y, bool dark) {
        if (x < 0 || y < 0 || x >= size_ || y >= size_) return;
        dark_[at(x, y)] = dark ? 1 : 0;
        fixed_[at(x, y)] = 1;
    }

    void finder(int cx, int cy) {  // repère 7 x 7 et sa bordure claire
        for (int dy = -4; dy <= 4; ++dy) {
            for (int dx = -4; dx <= 4; ++dx) {
                const int d = std::max(std::abs(dx), std::abs(dy));
                setFixed(cx + dx, cy + dy, d != 2 && d != 4);
            }
        }
    }

    void drawVersion() {
        if (ver_ < 7) return;
        int rem = ver_;
        for (int i = 0; i < 12; ++i) rem = (rem << 1) ^ ((rem >> 11) * 0x1F25);
        const uint32_t bits = static_cast<uint32_t>(ver_) << 12 | static_cast<uint32_t>(rem);
        for (int i = 0; i < 18; ++i) {
            const bool bit = ((bits >> i) & 1) != 0;
            const int a = size_ - 11 + i % 3;
            const int b = i / 3;
            setFixed(a, b, bit);
            setFixed(b, a, bit);
        }
    }

    int ver_;
    int size_;
    std::vector<uint8_t> dark_;
    std::vector<uint8_t> fixed_;
};

}  // namespace

int rawCodewords(int version) { return version >= 1 && version <= kMaxVersion ? rawDataModules(version) / 8 : 0; }
int blockCount(int version) { return version >= 1 && version <= kMaxVersion ? kBlocks[version] : 0; }
int eccPerBlock(int version) { return version >= 1 && version <= kMaxVersion ? kEccPerBlock[version] : 0; }
int dataCodewords(int version) { return rawCodewords(version) - eccPerBlock(version) * blockCount(version); }

std::vector<uint8_t> reedSolomon(const std::vector<uint8_t>& data, int ecLen) {
    if (ecLen < 1 || ecLen > 255) return {};
    return rsRemainder(data, rsDivisor(ecLen));
}

uint32_t formatBits(int level, int mask) {
    const int data = (level & 3) << 3 | (mask & 7);
    int rem = data;
    for (int i = 0; i < 10; ++i) rem = (rem << 1) ^ ((rem >> 9) * 0x537);
    return static_cast<uint32_t>((data << 10 | rem) ^ 0x5412);
}

bool encode(const std::string& text, Code& out) {
    if (text.empty()) return false;
    const size_t len = text.size();
    int ver = 1;
    for (; ver <= kMaxVersion; ++ver) {
        const size_t countBits = ver < 10 ? 8 : 16;
        if (4 + countBits + 8 * len <= static_cast<size_t>(dataCodewords(ver)) * 8) break;
    }
    if (ver > kMaxVersion) return false;

    // Suite de bits : mode « octets », longueur, texte, fin, bourrage.
    std::vector<uint8_t> bits;
    auto append = [&bits](uint32_t value, size_t count) {
        for (size_t i = count; i-- > 0;) bits.push_back(static_cast<uint8_t>((value >> i) & 1));
    };
    append(0x4, 4);
    append(static_cast<uint32_t>(len), ver < 10 ? 8 : 16);
    for (unsigned char c : text) append(c, 8);
    const size_t capacity = static_cast<size_t>(dataCodewords(ver)) * 8;
    append(0, std::min<size_t>(4, capacity - bits.size()));
    append(0, (8 - bits.size() % 8) % 8);
    for (uint32_t pad = 0xEC; bits.size() < capacity; pad ^= 0xEC ^ 0x11) append(pad, 8);
    std::vector<uint8_t> data(bits.size() / 8, 0);
    for (size_t i = 0; i < bits.size(); ++i) data[i >> 3] |= static_cast<uint8_t>(bits[i] << (7 - (i & 7)));

    // Blocs, chacun avec sa correction, puis entrelacés.
    const int blocks = kBlocks[ver];
    const int ecLen = kEccPerBlock[ver];
    const int raw = rawCodewords(ver);
    const int shortBlocks = blocks - raw % blocks;
    const int shortLen = raw / blocks;
    const std::vector<uint8_t> divisor = rsDivisor(ecLen);
    std::vector<std::vector<uint8_t>> parts;
    size_t k = 0;
    for (int i = 0; i < blocks; ++i) {
        const size_t n = static_cast<size_t>(shortLen - ecLen + (i < shortBlocks ? 0 : 1));
        std::vector<uint8_t> block(data.begin() + static_cast<std::ptrdiff_t>(k),
                                   data.begin() + static_cast<std::ptrdiff_t>(k + n));
        k += n;
        const std::vector<uint8_t> ecc = rsRemainder(block, divisor);
        if (i < shortBlocks) block.push_back(0);  // place vide, sautée à l'entrelacement
        block.insert(block.end(), ecc.begin(), ecc.end());
        parts.push_back(std::move(block));
    }
    std::vector<uint8_t> all;
    all.reserve(static_cast<size_t>(raw));
    for (size_t i = 0; i < parts[0].size(); ++i) {
        for (size_t j = 0; j < parts.size(); ++j) {
            if (i != static_cast<size_t>(shortLen - ecLen) || j >= static_cast<size_t>(shortBlocks)) all.push_back(parts[j][i]);
        }
    }

    Grid grid(ver);
    grid.drawFixedPatterns();
    grid.drawCodewords(all);
    int best = 0;
    long bestPenalty = -1;
    for (int mask = 0; mask < 8; ++mask) {
        grid.applyMask(mask);
        grid.drawFormat(mask);
        const long p = grid.penalty();
        if (bestPenalty < 0 || p < bestPenalty) {
            bestPenalty = p;
            best = mask;
        }
        grid.applyMask(mask);
    }
    grid.applyMask(best);
    grid.drawFormat(best);
    out.size = grid.size();
    out.modules = std::move(grid.modules());
    return true;
}

}  // namespace sb::qr
