#pragma once

// Images des jeux échangées par Google Drive : PNG compressé (miniz), lisible partout (le Drive
// en montre l'aperçu). Le décodage ne lit que ce que MistyFile écrit (RGB ou RGBA, 8 bits, sans
// entrelacement) et vérifie tout : un fichier abîmé ou trafiqué est refusé, jamais lu hors limites.

#include <cstdint>
#include <string>
#include <vector>

namespace sb::png {

// Image RGBA (largeur * hauteur * 4 octets) -> fichier PNG. false : image invalide.
bool encode(int width, int height, const uint8_t* rgba, std::string& out);

// Fichier PNG -> RGBA. false : pas un PNG de ce type, abîmé, ou côté plus grand que maxSide.
bool decode(const std::string& data, int maxSide, int& width, int& height, std::vector<uint8_t>& rgba);

// Réduit l'image pour que son plus grand côté tienne dans maxSide (moyenne de blocs, pondérée
// par l'opacité : pas de bord sombre). Rien à faire si elle tient déjà.
void shrink(int& width, int& height, std::vector<uint8_t>& rgba, int maxSide);

}  // namespace sb::png
