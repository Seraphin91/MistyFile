#pragma once

// Cryptographie de la liaison PC <-> Switch, sans dépendance (même code sur les deux) :
//  - X25519 (RFC 7748) : échange de clés ;
//  - ChaCha20-Poly1305 (RFC 8439) : chiffrement authentifié de la liaison ;
//  - HMAC-SHA256 (RFC 2104) : dérivation de clés et preuves ;
//  - Elligator 2 (RFC 9380) : point de courbe tiré du code d'association (échange CPace) ;
//  - aléa du système (Windows : BCryptGenRandom, Switch : randomGet, 3DS : service SSL).
// Chaque fonction est vérifiée par les vecteurs de test officiels (mistyfile-selftest).

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

#include "sha256.hpp"

namespace sb::crypto {

using Key = std::array<uint8_t, 32>;

// Aléa cryptographique du système. false si indisponible (ne jamais continuer sans).
bool randomBytes(void* out, size_t len);

// X25519 : out = scalar * point. Les clés font 32 octets.
void x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t point[32]);
// Clé publique d'une clé privée (point de base 9).
void x25519Base(uint8_t out[32], const uint8_t scalar[32]);

// ChaCha20 : out = in XOR flux(key, nonce, counter). in et out peuvent être identiques.
void chacha20(const uint8_t key[32], const uint8_t nonce[12], uint32_t counter, const uint8_t* in, uint8_t* out,
              size_t len);

// Poly1305 : authentifiant de 16 octets (la clé ne doit servir qu'une fois).
void poly1305(uint8_t tag[16], const uint8_t key[32], const uint8_t* data, size_t len);
// Même calcul, comme la 3DS le fait (pour la vérifier ici).
void poly1305For32Bits(uint8_t tag[16], const uint8_t key[32], const uint8_t* data, size_t len);

// ChaCha20-Poly1305. aeadOpen renvoie false (sans rien déchiffrer) si le message a été modifié.
void aeadSeal(const uint8_t key[32], const uint8_t nonce[12], const uint8_t* aad, size_t aadLen, const uint8_t* plain,
              size_t len, uint8_t* cipher, uint8_t tag[16]);
bool aeadOpen(const uint8_t key[32], const uint8_t nonce[12], const uint8_t* aad, size_t aadLen, const uint8_t* cipher,
              size_t len, const uint8_t tag[16], uint8_t* plain);

// Elligator 2 (Z = 2) : nombre de 32 octets (petit-boutiste, bit 255 ignoré) -> point de Curve25519
// (coordonnée u). Toujours sur la courbe ; utilisé comme point de base secret pendant l'association.
void elligator2(uint8_t out[32], const uint8_t field[32]);

class HmacSha256 {
public:
    HmacSha256(const void* key, size_t keyLen);
    void update(const void* data, size_t len);
    void update(const std::string& data) { update(data.data(), data.size()); }
    Sha256::Digest finish();

private:
    Sha256 inner_;
    uint8_t outerPad_[64];
};

Sha256::Digest hmac(const void* key, size_t keyLen, const std::string& data);
inline Sha256::Digest hmac(const Key& key, const std::string& data) { return hmac(key.data(), key.size(), data); }

// Comparaison en temps constant (ne révèle pas où les octets diffèrent).
bool equal(const void* a, const void* b, size_t len);

// Efface une zone mémoire sensible (non optimisé par le compilateur).
void wipe(void* data, size_t len);

std::string toHex(const uint8_t* data, size_t len);
bool fromHex(const std::string& hex, uint8_t* out, size_t len);

}  // namespace sb::crypto
