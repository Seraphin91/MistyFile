#pragma once

// Images JPEG des jeux, lues sur la Switch (icône d'un jeu installé, d'un forwarder ou d'un .nro)
// pour en faire l'image du jeu en mode Google Drive. Décodeur « baseline » (le format des icônes
// de la console) : 8 bits, gris ou YCbCr, tous les sous-échantillonnages usuels, intervalles de
// reprise. Le JPEG progressif est refusé. Tout est vérifié : un fichier abîmé ou trafiqué est
// refusé, jamais lu hors limites.

#include <cstdint>
#include <string>
#include <vector>

namespace sb::jpeg {

// Fichier JPEG -> RGBA opaque. false : autre format, abîmé, ou côté plus grand que maxSide.
bool decode(const std::string& data, int maxSide, int& width, int& height, std::vector<uint8_t>& rgba);

}  // namespace sb::jpeg
