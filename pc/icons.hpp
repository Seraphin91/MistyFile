#pragma once

// Images des jeux sur le PC : décodage (JPEG de la Switch, PNG/JPG/BMP choisi par
// l'utilisateur) avec le composant d'images de Windows (WIC), et stockage dans
// %APPDATA%\MistyFile\icons\<id jeu>.rgba.

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace sb::pc {

constexpr int kIconSize = 256;  // les images sont ramenées à 256 x 256

struct Image {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgba;  // width * height * 4 octets, rouge-vert-bleu-alpha
};

// Décode une image et la met au format carré size x size (centrée, fond transparent).
bool decodeImage(const std::string& bytes, int size, Image& out, std::string& err);
bool decodeImageFile(const std::filesystem::path& file, int size, Image& out, std::string& err);

// Pour les tests : image -> JPEG.
bool encodeJpeg(const Image& image, std::string& out, std::string& err);

bool saveIcon(const std::filesystem::path& file, const Image& image, std::string& err);
bool loadIcon(const std::filesystem::path& file, Image& image);

}  // namespace sb::pc
