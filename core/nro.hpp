#pragma once

// Lecture de l'image (icône JPEG) intégrée à un homebrew .nro.
// Format : en-tête NRO à 0x10 ("NRO0", taille du programme à 0x18), puis à la fin
// du programme une section "ASET" qui donne la position de l'icône.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace sb::nro {

// readAt(position, taille, destination) : lit dans le fichier, false si impossible.
using ReadAt = std::function<bool(uint64_t offset, size_t size, void* out)>;

bool extractIcon(const ReadAt& readAt, uint64_t fileSize, std::string& jpeg, std::string& err);

}  // namespace sb::nro
