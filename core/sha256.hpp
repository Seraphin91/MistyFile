#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace sb {

// SHA-256 portable (aucune dépendance), identique sur PC et sur Switch.
class Sha256 {
public:
    using Digest = std::array<uint8_t, 32>;

    Sha256();
    void update(const void* data, size_t len);
    Digest finish();

    static std::string toHex(const Digest& digest);

    // Accélération matérielle utilisée ("SHA-NI", "ARMv8" ou "" si aucune). Vérifiée au premier
    // usage sur un vecteur de test : en cas d'écart, la version logicielle est gardée.
    static const char* acceleration();
    // Tests : false force la version logicielle.
    static void setAcceleration(bool enabled);

private:
    void processBlocks(const uint8_t* data, size_t count);

    uint32_t state_[8];
    uint8_t buffer_[64];
    size_t bufferLen_;
    uint64_t totalLen_;
};

}  // namespace sb
