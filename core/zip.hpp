#pragma once

// Une save dans un fichier zip (mode Google Drive) : un seul fichier à envoyer, compressé,
// qui s'ouvre aussi à la main. Les dossiers vides sont gardés (ils comptent dans l'empreinte).
// Le zip est lu et écrit par morceaux : jamais entièrement en mémoire.

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "sha256.hpp"
#include "tree.hpp"

namespace sb::zip {

// Écrit len octets à la position offset du fichier zip.
using WriteAt = std::function<bool(uint64_t offset, const void* data, size_t len)>;
// Lit jusqu'à len octets à la position offset ; renvoie le nombre lu.
using ReadAt = std::function<size_t(uint64_t offset, void* data, size_t len)>;

// Garde-fous pour un zip venu d'ailleurs.
struct Limits {
    uint64_t maxBytes = 8ull * 1024 * 1024 * 1024;  // contenu décompressé, au total
    uint64_t maxEntries = 200000;
};

// Écrit l'arborescence (entries, telle que la liste reader) dans un zip et calcule en même
// temps son empreinte (TreeHasher). level : compression, 0 (aucune) à 9.
bool zipTree(TreeReader& reader, std::vector<Entry> entries, const WriteAt& write, uint64_t& zipSize,
             Sha256::Digest& digest, std::string& err, const Progress& progress = nullptr, int level = 6);

// Lit un zip, vérifie chaque nom (chemins sûrs, pas de doublon) et les tailles, puis écrit son
// contenu dans writer, dossiers d'abord. digest : empreinte de ce qui a été écrit.
bool unzipTree(const ReadAt& read, uint64_t zipSize, TreeWriter& writer, Sha256::Digest& digest, std::string& err,
               const Progress& progress = nullptr, const Limits& limits = Limits());

}  // namespace sb::zip
