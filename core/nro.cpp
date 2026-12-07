#include "nro.hpp"

#include <cstring>

#include "i18n.hpp"

namespace sb::nro {
namespace {

uint32_t le32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

uint64_t le64(const uint8_t* p) { return static_cast<uint64_t>(le32(p)) | (static_cast<uint64_t>(le32(p + 4)) << 32); }

constexpr size_t kMaxIcon = 2 * 1024 * 1024;

}  // namespace

bool extractIcon(const ReadAt& readAt, uint64_t fileSize, std::string& jpeg, std::string& err) {
    uint8_t header[0x20];
    if (fileSize < 0x80 || !readAt(0, sizeof(header), header)) {
        err = tr("Unreadable .nro file");
        return false;
    }
    if (std::memcmp(header + 0x10, "NRO0", 4) != 0) {
        err = tr("This is not a .nro homebrew");
        return false;
    }
    const uint64_t assetStart = le32(header + 0x18);
    uint8_t asset[0x38];
    if (assetStart + sizeof(asset) > fileSize || !readAt(assetStart, sizeof(asset), asset) ||
        std::memcmp(asset, "ASET", 4) != 0) {
        err = tr("This homebrew has no icon");
        return false;
    }
    const uint64_t iconOffset = le64(asset + 0x08);
    const uint64_t iconSize = le64(asset + 0x10);
    if (iconSize == 0 || iconSize > kMaxIcon || assetStart + iconOffset + iconSize > fileSize) {
        err = tr("This homebrew has no icon");
        return false;
    }
    jpeg.assign(static_cast<size_t>(iconSize), '\0');
    if (!readAt(assetStart + iconOffset, jpeg.size(), &jpeg[0])) {
        err = tr("Unable to read the icon");
        return false;
    }
    return true;
}

}  // namespace sb::nro
