#include "binary_io.hpp"

namespace sb {
namespace {

bool writeLE(Stream& s, uint64_t v, size_t n) {
    uint8_t buf[8];
    putU64LE(buf, v);
    return s.writeAll(buf, n);
}

bool readLE(Stream& s, uint64_t& v, size_t n) {
    uint8_t buf[8] = {};
    if (!s.readAll(buf, n)) return false;
    v = 0;
    for (size_t i = 0; i < n; ++i) v |= static_cast<uint64_t>(buf[i]) << (8 * i);
    return true;
}

}  // namespace

void putU64LE(uint8_t out[8], uint64_t v) {
    for (int i = 0; i < 8; ++i) out[i] = static_cast<uint8_t>(v >> (8 * i));
}

bool writeU8(Stream& s, uint8_t v) { return s.writeAll(&v, 1); }
bool writeU16(Stream& s, uint16_t v) { return writeLE(s, v, 2); }
bool writeU32(Stream& s, uint32_t v) { return writeLE(s, v, 4); }
bool writeU64(Stream& s, uint64_t v) { return writeLE(s, v, 8); }

bool writeString(Stream& s, const std::string& v) {
    if (v.size() > 0xFFFF) return false;
    return writeU16(s, static_cast<uint16_t>(v.size())) && (v.empty() || s.writeAll(v.data(), v.size()));
}

bool readU8(Stream& s, uint8_t& v) { return s.readAll(&v, 1); }

bool readU16(Stream& s, uint16_t& v) {
    uint64_t t = 0;
    if (!readLE(s, t, 2)) return false;
    v = static_cast<uint16_t>(t);
    return true;
}

bool readU32(Stream& s, uint32_t& v) {
    uint64_t t = 0;
    if (!readLE(s, t, 4)) return false;
    v = static_cast<uint32_t>(t);
    return true;
}

bool readU64(Stream& s, uint64_t& v) { return readLE(s, v, 8); }

bool readString(Stream& s, std::string& v, size_t maxLen) {
    uint16_t len = 0;
    if (!readU16(s, len) || len > maxLen) return false;
    v.assign(len, '\0');
    return len == 0 || s.readAll(&v[0], len);
}

}  // namespace sb
