#pragma once

// Nom et image des jeux de la famille DS, lus sur la console et vérifiés sur le PC (selftest) :
//  - jeu 3DS : son fichier "icon" (SMDH), avec son nom dans chaque langue et une image 48 x 48 ;
//  - jeu DS  : la bannière de sa ROM (.nds), avec une image 32 x 32 de 16 couleurs.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace sb::dsmedia {

constexpr size_t kSmdhSize = 0x36C0;
constexpr int kSmdhIcon = 48;

// Langues de la console, dans l'ordre du réglage système (0 japonais, 1 anglais, 2 français...).
// Nom du jeu dans cette langue, sinon en anglais, sinon la première qui existe. "" : illisible.
std::string smdhName(const uint8_t* data, size_t size, int language);
// Image du jeu, en RGB565 rangé par tuiles comme sur la console (2 octets par pixel).
bool smdhIcon(const uint8_t* data, size_t size, std::vector<uint16_t>& tiled);
// La même en RGBA, ligne par ligne.
std::vector<uint8_t> iconToRgba(const std::vector<uint16_t>& tiled, int side);

// Lecture d'un morceau de la ROM ; false : impossible.
using ReadAt = std::function<bool(uint64_t offset, size_t size, void* out)>;
constexpr int kNdsIcon = 64;  // image de 32 x 32 doublée : elle reste nette agrandie
bool ndsIcon(const ReadAt& read, uint64_t romSize, std::vector<uint8_t>& rgba);

// Où chercher la ROM d'un fichier de save : même nom, dans le dossier parent puis à côté
// ("sdmc:/roms/nds/saves/Jeu.sav" -> "sdmc:/roms/nds/Jeu.nds", ...).
std::vector<std::string> ndsRomPaths(const std::string& savePath);

std::string utf16ToUtf8(const uint16_t* text, size_t max);  // s'arrête au premier 0
std::u16string utf8ToUtf16(const std::string& text);

}  // namespace sb::dsmedia
