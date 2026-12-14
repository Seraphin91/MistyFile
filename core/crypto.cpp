#include "crypto.hpp"

#include <cstdio>
#include <cstring>

#if defined(_WIN32)
#include <windows.h>
#include <bcrypt.h>
#elif defined(__SWITCH__)
#include <switch.h>
#elif defined(__3DS__)
#include <3ds.h>
#endif

namespace sb::crypto {

// ================================================================= Aléa

bool randomBytes(void* out, size_t len) {
    if (len == 0) return true;
#if defined(_WIN32)
    return BCryptGenRandom(nullptr, static_cast<PUCHAR>(out), static_cast<ULONG>(len),
                           BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
#elif defined(__SWITCH__)
    // Générateur de libnx, initialisé avec l'entropie du noyau.
    randomGet(out, len);
    return true;
#elif defined(__3DS__)
    // Générateur du service SSL de la console (ouvert par l'app au démarrage).
    return R_SUCCEEDED(sslcGenerateRandomData(static_cast<u8*>(out), static_cast<u32>(len)));
#else
    FILE* f = std::fopen("/dev/urandom", "rb");
    if (!f) return false;
    const bool ok = std::fread(out, 1, len, f) == len;
    std::fclose(f);
    return ok;
#endif
}

// ================================================================= X25519
// Arithmétique modulo 2^255 - 19 en 16 "membres" de 16 bits (d'après TweetNaCl,
// domaine public), sans branchement dépendant des secrets.

namespace {

using i64 = int64_t;
using gf = i64[16];

const gf k121665 = {0xDB41, 1};

void carry(gf o) {
    for (int i = 0; i < 16; ++i) {
        o[i] += (static_cast<i64>(1) << 16);
        const i64 c = o[i] >> 16;
        o[(i + 1) * (i < 15)] += c - 1 + 37 * (c - 1) * (i == 15);
        o[i] -= c * 65536;
    }
}

void select(gf p, gf q, int b) {
    const i64 c = ~(static_cast<i64>(b) - 1);
    for (int i = 0; i < 16; ++i) {
        const i64 t = c & (p[i] ^ q[i]);
        p[i] ^= t;
        q[i] ^= t;
    }
}

void pack(uint8_t* o, const gf n) {
    gf m;
    gf t;
    for (int i = 0; i < 16; ++i) t[i] = n[i];
    carry(t);
    carry(t);
    carry(t);
    for (int j = 0; j < 2; ++j) {
        m[0] = t[0] - 0xffed;
        for (int i = 1; i < 15; ++i) {
            m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1);
            m[i - 1] &= 0xffff;
        }
        m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
        const int b = static_cast<int>((m[15] >> 16) & 1);
        m[14] &= 0xffff;
        select(t, m, 1 - b);
    }
    for (int i = 0; i < 16; ++i) {
        o[2 * i] = static_cast<uint8_t>(t[i] & 0xff);
        o[2 * i + 1] = static_cast<uint8_t>(t[i] >> 8);
    }
}

void unpack(gf o, const uint8_t* n) {
    for (int i = 0; i < 16; ++i) o[i] = n[2 * i] + (static_cast<i64>(n[2 * i + 1]) << 8);
    o[15] &= 0x7fff;
}

void add(gf o, const gf a, const gf b) {
    for (int i = 0; i < 16; ++i) o[i] = a[i] + b[i];
}

void sub(gf o, const gf a, const gf b) {
    for (int i = 0; i < 16; ++i) o[i] = a[i] - b[i];
}

void mul(gf o, const gf a, const gf b) {
    i64 t[31];
    for (int i = 0; i < 31; ++i) t[i] = 0;
    for (int i = 0; i < 16; ++i) {
        for (int j = 0; j < 16; ++j) t[i + j] += a[i] * b[j];
    }
    for (int i = 0; i < 15; ++i) t[i] += 38 * t[i + 16];
    for (int i = 0; i < 16; ++i) o[i] = t[i];
    carry(o);
    carry(o);
}

void square(gf o, const gf a) { mul(o, a, a); }

void invert(gf o, const gf in) {
    gf c;
    for (int a = 0; a < 16; ++a) c[a] = in[a];
    for (int a = 253; a >= 0; --a) {
        square(c, c);
        if (a != 2 && a != 4) mul(c, c, in);
    }
    for (int a = 0; a < 16; ++a) o[a] = c[a];
}

}  // namespace

void x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32]) {
    uint8_t z[32];
    for (int i = 0; i < 31; ++i) z[i] = scalar[i];
    z[31] = static_cast<uint8_t>((scalar[31] & 127) | 64);
    z[0] &= 248;

    gf x;
    unpack(x, point);
    gf a, b, c, d, e, f;
    for (int i = 0; i < 16; ++i) {
        b[i] = x[i];
        d[i] = a[i] = c[i] = 0;
    }
    a[0] = d[0] = 1;
    for (int i = 254; i >= 0; --i) {
        const int r = (z[i >> 3] >> (i & 7)) & 1;
        select(a, b, r);
        select(c, d, r);
        add(e, a, c);
        sub(a, a, c);
        add(c, b, d);
        sub(b, b, d);
        square(d, e);
        square(f, a);
        mul(a, c, a);
        mul(c, b, e);
        add(e, a, c);
        sub(a, a, c);
        square(b, a);
        sub(c, d, f);
        mul(a, c, k121665);
        add(a, a, d);
        mul(c, c, a);
        mul(a, d, f);
        mul(d, b, x);
        square(b, e);
        select(a, b, r);
        select(c, d, r);
    }
    invert(c, c);
    mul(a, a, c);
    pack(out, a);
    wipe(z, sizeof(z));
}

void x25519Base(uint8_t out[32], const uint8_t scalar[32]) {
    static const uint8_t nine[32] = {9};
    x25519(out, scalar, nine);
}

// ================================================================= Elligator 2
// RFC 9380, section 6.7.1, pour Curve25519 (A = 486662, B = 1, Z = 2), sans branchement.

namespace {

const gf kA = {0x6D06, 7};  // 486662
const gf kOne = {1};

void copy(gf o, const gf a) {
    for (int i = 0; i < 16; ++i) o[i] = a[i];
}

// o = b ? a : o (temps constant).
void cmov(gf o, const gf a, int b) {
    const i64 m = ~(static_cast<i64>(b) - 1);
    for (int i = 0; i < 16; ++i) o[i] ^= m & (o[i] ^ a[i]);
}

int isEqual(const gf a, const gf b) {
    uint8_t x[32], y[32];
    pack(x, a);
    pack(y, b);
    return equal(x, y, 32) ? 1 : 0;
}

// a^((p-5)/8) = a^(2^252 - 3).
void pow2523(gf o, const gf a) {
    gf c;
    copy(c, a);
    for (int i = 250; i >= 0; --i) {
        square(c, c);
        if (i != 1) mul(c, c, a);
    }
    copy(o, c);
}

// 1 si a est un carré (0 compris) : critère d'Euler, a^((p-1)/2) = pow2523(a)^4 * a^2.
int isSquare(const gf a) {
    gf t, a2;
    pow2523(t, a);
    square(t, t);
    square(t, t);
    square(a2, a);
    mul(t, t, a2);
    const gf zero = {0};
    return isEqual(t, kOne) | isEqual(t, zero);
}

}  // namespace

void elligator2(uint8_t out[32], const uint8_t field[32]) {
    gf u, tv1, x1, x2, gx1, t;
    unpack(u, field);
    square(tv1, u);
    add(tv1, tv1, tv1);  // Z * u^2, Z = 2
    gf minusOne;
    const gf zero = {0};
    sub(minusOne, zero, kOne);
    mul(minusOne, minusOne, kOne);  // normalise (les soustractions laissent des membres négatifs)
    cmov(tv1, zero, isEqual(tv1, minusOne));  // 1 + Z u^2 = 0 : x1 = -A
    add(t, tv1, kOne);
    invert(t, t);
    mul(x1, kA, t);
    sub(x1, zero, x1);  // x1 = -A / (1 + Z u^2)
    add(gx1, x1, kA);
    mul(gx1, gx1, x1);
    add(gx1, gx1, kOne);
    mul(gx1, gx1, x1);  // gx1 = x1^3 + A x1^2 + x1
    sub(x2, zero, x1);
    sub(x2, x2, kA);  // x2 = -x1 - A
    cmov(x2, x1, isSquare(gx1));
    mul(x2, x2, kOne);
    pack(out, x2);
}

// ================================================================= ChaCha20

namespace {

inline uint32_t rotl(uint32_t v, int n) { return (v << n) | (v >> (32 - n)); }

inline uint32_t load32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

inline void store32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v);
    p[1] = static_cast<uint8_t>(v >> 8);
    p[2] = static_cast<uint8_t>(v >> 16);
    p[3] = static_cast<uint8_t>(v >> 24);
}

#define SB_QR(a, b, c, d)          \
    a += b; d ^= a; d = rotl(d, 16); \
    c += d; b ^= c; b = rotl(b, 12); \
    a += b; d ^= a; d = rotl(d, 8);  \
    c += d; b ^= c; b = rotl(b, 7);

#define SB_ROUNDS(x)                          \
    for (int r = 0; r < 10; ++r) {            \
        SB_QR(x[0], x[4], x[8], x[12])        \
        SB_QR(x[1], x[5], x[9], x[13])        \
        SB_QR(x[2], x[6], x[10], x[14])       \
        SB_QR(x[3], x[7], x[11], x[15])       \
        SB_QR(x[0], x[5], x[10], x[15])       \
        SB_QR(x[1], x[6], x[11], x[12])       \
        SB_QR(x[2], x[7], x[8], x[13])        \
        SB_QR(x[3], x[4], x[9], x[14])        \
    }

void chachaBlock(const uint32_t in[16], uint8_t out[64]) {
    uint32_t x[16];
    for (int i = 0; i < 16; ++i) x[i] = in[i];
    SB_ROUNDS(x)
    for (int i = 0; i < 16; ++i) store32(out + 4 * i, x[i] + in[i]);
}

// Quatre blocs à la fois avec les vecteurs de GCC (SSE2 sur PC, NEON sur Switch). La 3DS n'en a pas.
#ifndef __3DS__
typedef uint32_t v4u __attribute__((vector_size(16)));

inline v4u rotl(v4u v, int n) { return (v << n) | (v >> (32 - n)); }

void chachaBlocks4(const uint32_t in[16], uint8_t out[256]) {
    v4u x[16], start[16];
    for (int i = 0; i < 16; ++i) start[i] = v4u{in[i], in[i], in[i], in[i]};
    start[12] = v4u{in[12], in[12] + 1, in[12] + 2, in[12] + 3};
    for (int i = 0; i < 16; ++i) x[i] = start[i];
    SB_ROUNDS(x)
    for (int i = 0; i < 16; ++i) {
        const v4u v = x[i] + start[i];
        for (int b = 0; b < 4; ++b) store32(out + 64 * b + 4 * i, v[b]);
    }
}
#endif

#undef SB_ROUNDS
#undef SB_QR

// out = in XOR flux, 8 octets à la fois.
inline void xorStream(uint8_t* out, const uint8_t* in, const uint8_t* stream, size_t n) {
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        uint64_t a, b;
        std::memcpy(&a, in + i, 8);
        std::memcpy(&b, stream + i, 8);
        a ^= b;
        std::memcpy(out + i, &a, 8);
    }
    for (; i < n; ++i) out[i] = static_cast<uint8_t>(in[i] ^ stream[i]);
}

void chachaState(uint32_t state[16], const uint8_t key[32], const uint8_t nonce[12], uint32_t counter) {
    state[0] = 0x61707865;
    state[1] = 0x3320646e;
    state[2] = 0x79622d32;
    state[3] = 0x6b206574;
    for (int i = 0; i < 8; ++i) state[4 + i] = load32(key + 4 * i);
    state[12] = counter;
    for (int i = 0; i < 3; ++i) state[13 + i] = load32(nonce + 4 * i);
}

}  // namespace

void chacha20(const uint8_t key[32], const uint8_t nonce[12], uint32_t counter, const uint8_t* in, uint8_t* out,
              size_t len) {
    uint32_t state[16];
    chachaState(state, key, nonce, counter);
    uint8_t block[256];
#ifndef __3DS__
    while (len >= 256) {
        chachaBlocks4(state, block);
        state[12] += 4;
        xorStream(out, in, block, 256);
        in += 256;
        out += 256;
        len -= 256;
    }
#endif
    while (len > 0) {
        chachaBlock(state, block);
        ++state[12];
        const size_t n = len < 64 ? len : 64;
        xorStream(out, in, block, n);
        in += n;
        out += n;
        len -= n;
    }
    wipe(block, sizeof(block));
    wipe(state, sizeof(state));
}

// ================================================================= Poly1305
// D'après poly1305-donna (domaine public) : calcul en 64 bits (PC, Switch) ou en 32 bits (3DS).

namespace {

inline uint64_t load64(const uint8_t* p) {
    uint64_t v = 0;
    for (int i = 7; i >= 0; --i) v = (v << 8) | p[i];
    return v;
}

inline void store64(uint8_t* p, uint64_t v) {
    for (int i = 0; i < 8; ++i) p[i] = static_cast<uint8_t>(v >> (8 * i));
}

// Morceaux de message, le calcul étant fait par Core (Poly64 ou Poly32).
template <class Core>
class Poly1305Of {
public:
    explicit Poly1305Of(const uint8_t key[32]) : core_(key) {}
    ~Poly1305Of() { wipe(this, sizeof(*this)); }

    void update(const uint8_t* m, size_t len) {
        if (used_ > 0) {
            const size_t n = len < 16 - used_ ? len : 16 - used_;
            std::memcpy(buf_ + used_, m, n);
            used_ += n;
            m += n;
            len -= n;
            if (used_ < 16) return;
            core_.blocks(buf_, 16, true);
            used_ = 0;
        }
        const size_t whole = len & ~static_cast<size_t>(15);
        if (whole) core_.blocks(m, whole, true);
        m += whole;
        len -= whole;
        if (len) {
            std::memcpy(buf_, m, len);
            used_ = len;
        }
    }

    // Complète avec des zéros jusqu'à un multiple de 16 (format de l'AEAD).
    void padTo16() {
        if (used_ == 0) return;
        std::memset(buf_ + used_, 0, 16 - used_);
        core_.blocks(buf_, 16, true);
        used_ = 0;
    }

    void finish(uint8_t tag[16]) {
        if (used_) {
            buf_[used_] = 1;
            std::memset(buf_ + used_ + 1, 0, 16 - used_ - 1);
            core_.blocks(buf_, 16, false);
        }
        core_.finish(tag);
    }

private:
    Core core_;
    uint8_t buf_[16] = {};
    size_t used_ = 0;
};

// Membres de 26 bits : produits de 32 x 32 bits, une instruction sur la 3DS.
class Poly32 {
public:
    explicit Poly32(const uint8_t key[32]) {
        r_[0] = load32(key) & 0x3ffffff;
        r_[1] = (load32(key + 3) >> 2) & 0x3ffff03;
        r_[2] = (load32(key + 6) >> 4) & 0x3ffc0ff;
        r_[3] = (load32(key + 9) >> 6) & 0x3f03fff;
        r_[4] = (load32(key + 12) >> 8) & 0x00fffff;
        for (int i = 0; i < 4; ++i) pad_[i] = load32(key + 16 + 4 * i);
    }

    // full : bloc entier du message (bit 128 ajouté), sinon dernier bloc déjà complété.
    void blocks(const uint8_t* m, size_t len, bool full) {
        const uint32_t hibit = full ? 1u << 24 : 0;
        const uint32_t r0 = r_[0], r1 = r_[1], r2 = r_[2], r3 = r_[3], r4 = r_[4];
        const uint32_t s1 = r1 * 5, s2 = r2 * 5, s3 = r3 * 5, s4 = r4 * 5;
        uint32_t h0 = h_[0], h1 = h_[1], h2 = h_[2], h3 = h_[3], h4 = h_[4];
        const auto by = [](uint32_t a, uint32_t b) { return static_cast<uint64_t>(a) * b; };
        for (; len >= 16; m += 16, len -= 16) {
            h0 += load32(m) & 0x3ffffff;
            h1 += (load32(m + 3) >> 2) & 0x3ffffff;
            h2 += (load32(m + 6) >> 4) & 0x3ffffff;
            h3 += (load32(m + 9) >> 6) & 0x3ffffff;
            h4 += (load32(m + 12) >> 8) | hibit;
            const uint64_t d0 = by(h0, r0) + by(h1, s4) + by(h2, s3) + by(h3, s2) + by(h4, s1);
            uint64_t d1 = by(h0, r1) + by(h1, r0) + by(h2, s4) + by(h3, s3) + by(h4, s2);
            uint64_t d2 = by(h0, r2) + by(h1, r1) + by(h2, r0) + by(h3, s4) + by(h4, s3);
            uint64_t d3 = by(h0, r3) + by(h1, r2) + by(h2, r1) + by(h3, r0) + by(h4, s4);
            uint64_t d4 = by(h0, r4) + by(h1, r3) + by(h2, r2) + by(h3, r1) + by(h4, r0);
            uint32_t c = static_cast<uint32_t>(d0 >> 26);
            h0 = static_cast<uint32_t>(d0) & 0x3ffffff;
            d1 += c;
            c = static_cast<uint32_t>(d1 >> 26);
            h1 = static_cast<uint32_t>(d1) & 0x3ffffff;
            d2 += c;
            c = static_cast<uint32_t>(d2 >> 26);
            h2 = static_cast<uint32_t>(d2) & 0x3ffffff;
            d3 += c;
            c = static_cast<uint32_t>(d3 >> 26);
            h3 = static_cast<uint32_t>(d3) & 0x3ffffff;
            d4 += c;
            c = static_cast<uint32_t>(d4 >> 26);
            h4 = static_cast<uint32_t>(d4) & 0x3ffffff;
            h0 += c * 5;
            c = h0 >> 26;
            h0 &= 0x3ffffff;
            h1 += c;
        }
        h_[0] = h0;
        h_[1] = h1;
        h_[2] = h2;
        h_[3] = h3;
        h_[4] = h4;
    }

    void finish(uint8_t tag[16]) {
        uint32_t h0 = h_[0], h1 = h_[1], h2 = h_[2], h3 = h_[3], h4 = h_[4], c;
        c = h1 >> 26; h1 &= 0x3ffffff;
        h2 += c; c = h2 >> 26; h2 &= 0x3ffffff;
        h3 += c; c = h3 >> 26; h3 &= 0x3ffffff;
        h4 += c; c = h4 >> 26; h4 &= 0x3ffffff;
        h0 += c * 5; c = h0 >> 26; h0 &= 0x3ffffff;
        h1 += c;

        uint32_t g0 = h0 + 5; c = g0 >> 26; g0 &= 0x3ffffff;
        uint32_t g1 = h1 + c; c = g1 >> 26; g1 &= 0x3ffffff;
        uint32_t g2 = h2 + c; c = g2 >> 26; g2 &= 0x3ffffff;
        uint32_t g3 = h3 + c; c = g3 >> 26; g3 &= 0x3ffffff;
        uint32_t g4 = h4 + c - (1u << 26);
        const uint32_t keep = (g4 >> 31) - 1;  // h >= p : on garde h - p
        h0 = (h0 & ~keep) | (g0 & keep);
        h1 = (h1 & ~keep) | (g1 & keep);
        h2 = (h2 & ~keep) | (g2 & keep);
        h3 = (h3 & ~keep) | (g3 & keep);
        h4 = (h4 & ~keep) | (g4 & keep);

        const uint32_t w[4] = {h0 | (h1 << 26), (h1 >> 6) | (h2 << 20), (h2 >> 12) | (h3 << 14), (h3 >> 18) | (h4 << 8)};
        uint64_t f = 0;
        for (int i = 0; i < 4; ++i) {
            f = static_cast<uint64_t>(w[i]) + pad_[i] + (f >> 32);
            store32(tag + 4 * i, static_cast<uint32_t>(f));
        }
    }

private:
    uint32_t r_[5], pad_[4];
    uint32_t h_[5] = {};
};

#ifdef __SIZEOF_INT128__

using u128 = unsigned __int128;

// Membres de 44, 44 et 42 bits.
class Poly64 {
public:
    explicit Poly64(const uint8_t key[32]) {
        const uint64_t t0 = load64(key), t1 = load64(key + 8);
        r0_ = t0 & 0xffc0fffffffULL;
        r1_ = ((t0 >> 44) | (t1 << 20)) & 0xfffffc0ffffULL;
        r2_ = (t1 >> 24) & 0x00ffffffc0fULL;
        pad0_ = load64(key + 16);
        pad1_ = load64(key + 24);
    }

    void finish(uint8_t tag[16]) {
        uint64_t h0 = h0_, h1 = h1_, h2 = h2_, c;
        c = h1 >> 44; h1 &= 0xfffffffffffULL;
        h2 += c; c = h2 >> 42; h2 &= 0x3ffffffffffULL;
        h0 += c * 5; c = h0 >> 44; h0 &= 0xfffffffffffULL;
        h1 += c; c = h1 >> 44; h1 &= 0xfffffffffffULL;
        h2 += c; c = h2 >> 42; h2 &= 0x3ffffffffffULL;
        h0 += c * 5; c = h0 >> 44; h0 &= 0xfffffffffffULL;
        h1 += c;

        uint64_t g0 = h0 + 5; c = g0 >> 44; g0 &= 0xfffffffffffULL;
        uint64_t g1 = h1 + c; c = g1 >> 44; g1 &= 0xfffffffffffULL;
        uint64_t g2 = h2 + c - (1ULL << 42);
        c = (g2 >> 63) - 1;  // h >= p : on garde h - p
        g0 &= c; g1 &= c; g2 &= c;
        c = ~c;
        h0 = (h0 & c) | g0;
        h1 = (h1 & c) | g1;
        h2 = (h2 & c) | g2;

        const uint64_t t0 = pad0_, t1 = pad1_;
        h0 += t0 & 0xfffffffffffULL; c = h0 >> 44; h0 &= 0xfffffffffffULL;
        h1 += (((t0 >> 44) | (t1 << 20)) & 0xfffffffffffULL) + c; c = h1 >> 44; h1 &= 0xfffffffffffULL;
        h2 += ((t1 >> 24) & 0x3ffffffffffULL) + c; h2 &= 0x3ffffffffffULL;
        store64(tag, h0 | (h1 << 44));
        store64(tag + 8, (h1 >> 20) | (h2 << 24));
    }

    void blocks(const uint8_t* m, size_t len, bool full) {
        const uint64_t hibit = full ? 1ULL << 40 : 0;
        const uint64_t r0 = r0_, r1 = r1_, r2 = r2_;
        const uint64_t s1 = r1 * (5 << 2), s2 = r2 * (5 << 2);
        uint64_t h0 = h0_, h1 = h1_, h2 = h2_;
        while (len >= 16) {
            const uint64_t t0 = load64(m), t1 = load64(m + 8);
            h0 += t0 & 0xfffffffffffULL;
            h1 += ((t0 >> 44) | (t1 << 20)) & 0xfffffffffffULL;
            h2 += ((t1 >> 24) & 0x3ffffffffffULL) | hibit;
            const u128 d0 = static_cast<u128>(h0) * r0 + static_cast<u128>(h1) * s2 + static_cast<u128>(h2) * s1;
            u128 d1 = static_cast<u128>(h0) * r1 + static_cast<u128>(h1) * r0 + static_cast<u128>(h2) * s2;
            u128 d2 = static_cast<u128>(h0) * r2 + static_cast<u128>(h1) * r1 + static_cast<u128>(h2) * r0;
            uint64_t c = static_cast<uint64_t>(d0 >> 44);
            h0 = static_cast<uint64_t>(d0) & 0xfffffffffffULL;
            d1 += c;
            c = static_cast<uint64_t>(d1 >> 44);
            h1 = static_cast<uint64_t>(d1) & 0xfffffffffffULL;
            d2 += c;
            c = static_cast<uint64_t>(d2 >> 42);
            h2 = static_cast<uint64_t>(d2) & 0x3ffffffffffULL;
            h0 += c * 5;
            c = h0 >> 44;
            h0 &= 0xfffffffffffULL;
            h1 += c;
            m += 16;
            len -= 16;
        }
        h0_ = h0;
        h1_ = h1;
        h2_ = h2;
    }

private:
    uint64_t r0_, r1_, r2_, pad0_, pad1_;
    uint64_t h0_ = 0, h1_ = 0, h2_ = 0;
};

using Poly1305 = Poly1305Of<Poly64>;
#else
using Poly1305 = Poly1305Of<Poly32>;
#endif

void aeadTag(const uint8_t key[32], const uint8_t nonce[12], const uint8_t* aad, size_t aadLen, const uint8_t* cipher,
             size_t len, uint8_t tag[16]) {
    uint32_t state[16];
    chachaState(state, key, nonce, 0);
    uint8_t block[64];
    chachaBlock(state, block);  // clé Poly1305 à usage unique
    Poly1305 p(block);
    wipe(block, sizeof(block));
    wipe(state, sizeof(state));
    p.update(aad, aadLen);
    p.padTo16();
    p.update(cipher, len);
    p.padTo16();
    uint8_t lengths[16];
    store64(lengths, aadLen);
    store64(lengths + 8, len);
    p.update(lengths, sizeof(lengths));
    p.finish(tag);
}

}  // namespace

void poly1305(uint8_t tag[16], const uint8_t key[32], const uint8_t* data, size_t len) {
    Poly1305 p(key);
    p.update(data, len);
    p.finish(tag);
}

void poly1305For32Bits(uint8_t tag[16], const uint8_t key[32], const uint8_t* data, size_t len) {
    Poly1305Of<Poly32> p(key);
    p.update(data, len);
    p.finish(tag);
}

void aeadSeal(const uint8_t key[32], const uint8_t nonce[12], const uint8_t* aad, size_t aadLen, const uint8_t* plain,
              size_t len, uint8_t* cipher, uint8_t tag[16]) {
    chacha20(key, nonce, 1, plain, cipher, len);
    aeadTag(key, nonce, aad, aadLen, cipher, len, tag);
}

bool aeadOpen(const uint8_t key[32], const uint8_t nonce[12], const uint8_t* aad, size_t aadLen, const uint8_t* cipher,
              size_t len, const uint8_t tag[16], uint8_t* plain) {
    uint8_t expected[16];
    aeadTag(key, nonce, aad, aadLen, cipher, len, expected);
    if (!equal(expected, tag, 16)) return false;
    chacha20(key, nonce, 1, cipher, plain, len);
    return true;
}

// ================================================================= HMAC-SHA256

HmacSha256::HmacSha256(const void* key, size_t keyLen) {
    uint8_t k[64] = {};
    if (keyLen > 64) {
        Sha256 h;
        h.update(key, keyLen);
        const auto d = h.finish();
        std::memcpy(k, d.data(), d.size());
    } else if (keyLen > 0) {
        std::memcpy(k, key, keyLen);
    }
    uint8_t innerPad[64];
    for (int i = 0; i < 64; ++i) {
        innerPad[i] = static_cast<uint8_t>(k[i] ^ 0x36);
        outerPad_[i] = static_cast<uint8_t>(k[i] ^ 0x5c);
    }
    inner_.update(innerPad, sizeof(innerPad));
    wipe(k, sizeof(k));
    wipe(innerPad, sizeof(innerPad));
}

void HmacSha256::update(const void* data, size_t len) { inner_.update(data, len); }

Sha256::Digest HmacSha256::finish() {
    const auto innerDigest = inner_.finish();
    Sha256 outer;
    outer.update(outerPad_, sizeof(outerPad_));
    outer.update(innerDigest.data(), innerDigest.size());
    wipe(outerPad_, sizeof(outerPad_));
    return outer.finish();
}

Sha256::Digest hmac(const void* key, size_t keyLen, const std::string& data) {
    HmacSha256 h(key, keyLen);
    h.update(data);
    return h.finish();
}

// ================================================================= Divers

bool equal(const void* a, const void* b, size_t len) {
    const auto* x = static_cast<const uint8_t*>(a);
    const auto* y = static_cast<const uint8_t*>(b);
    uint8_t diff = 0;
    for (size_t i = 0; i < len; ++i) diff = static_cast<uint8_t>(diff | (x[i] ^ y[i]));
    return diff == 0;
}

void wipe(void* data, size_t len) {
    volatile uint8_t* p = static_cast<volatile uint8_t*>(data);
    while (len--) *p++ = 0;
}

std::string toHex(const uint8_t* data, size_t len) {
    static const char* digits = "0123456789abcdef";
    std::string out;
    out.reserve(len * 2);
    for (size_t i = 0; i < len; ++i) {
        out.push_back(digits[data[i] >> 4]);
        out.push_back(digits[data[i] & 15]);
    }
    return out;
}

bool fromHex(const std::string& hex, uint8_t* out, size_t len) {
    if (hex.size() != len * 2) return false;
    auto value = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < len; ++i) {
        const int hi = value(hex[2 * i]);
        const int lo = value(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = static_cast<uint8_t>(hi * 16 + lo);
    }
    return true;
}

}  // namespace sb::crypto
