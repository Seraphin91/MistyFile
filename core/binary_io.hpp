#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace sb {

// Flux d'octets bloquant. Chaque plateforme l'implémente avec sa socket TCP.
class Stream {
public:
    virtual ~Stream() = default;
    // Lit exactement len octets. false si la connexion est coupée.
    virtual bool readAll(void* data, size_t len) = 0;
    // Écrit exactement len octets (éventuellement gardés en mémoire jusqu'à flush).
    // false si la connexion est coupée.
    virtual bool writeAll(const void* data, size_t len) = 0;
    // Envoie tout ce qui attend. Appelé à la fin de chaque message.
    virtual bool flush() { return true; }
};

// Entiers en little-endian ; chaînes = longueur sur 16 bits + octets UTF-8.
bool writeU8(Stream& s, uint8_t v);
bool writeU16(Stream& s, uint16_t v);
bool writeU32(Stream& s, uint32_t v);
bool writeU64(Stream& s, uint64_t v);
bool writeString(Stream& s, const std::string& v);

bool readU8(Stream& s, uint8_t& v);
bool readU16(Stream& s, uint16_t& v);
bool readU32(Stream& s, uint32_t& v);
bool readU64(Stream& s, uint64_t& v);
bool readString(Stream& s, std::string& v, size_t maxLen);

void putU64LE(uint8_t out[8], uint64_t v);

}  // namespace sb
