#pragma once

// QR code (ISO/IEC 18004), pour l'adresse de la page de Google à scanner avec un téléphone :
// texte -> grille de modules. Mode « octets », correction M (environ 15 % des modules peuvent
// être abîmés), versions 1 à 10 : jusqu'à 213 octets. Le masque est choisi selon la norme.

#include <cstdint>
#include <string>
#include <vector>

namespace sb::qr {

struct Code {
    int size = 0;                  // côté, en modules (21 à 57), sans la marge blanche
    std::vector<uint8_t> modules;  // size * size, ligne par ligne ; 1 = foncé
    bool dark(int x, int y) const { return modules[static_cast<size_t>(y) * static_cast<size_t>(size) + x] != 0; }
};

// false : texte vide ou trop long.
bool encode(const std::string& text, Code& out);

// Pour les tests : octets de correction Reed-Solomon de data (ecLen octets), et 15 bits de
// format (niveau de correction : L = 1, M = 0, Q = 3, H = 2 ; masque 0 à 7).
std::vector<uint8_t> reedSolomon(const std::vector<uint8_t>& data, int ecLen);
uint32_t formatBits(int level, int mask);
// Nombre d'octets de données d'une version, en correction M ; nombre de blocs ; octets de correction par bloc.
int dataCodewords(int version);
int blockCount(int version);
int eccPerBlock(int version);
// Octets bruts (données et correction mélangés) d'une version.
int rawCodewords(int version);

}  // namespace sb::qr
