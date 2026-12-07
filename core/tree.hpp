#pragma once

// Une "arborescence" = le contenu d'une save : des dossiers et des fichiers.
// Le même code sert pour un dossier PC, un dossier de la carte SD ou une save Switch.
//
// Les messages d'erreur du code commun sont sans accents : la console de la
// Switch ne sait pas les afficher.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "sha256.hpp"

namespace sb {

constexpr size_t kChunkSize = 64 * 1024;

struct Entry {
    std::string path;   // relatif, séparateur '/', ex. "data/slot1.sav"
    bool isDir = false;
    uint64_t size = 0;  // 0 pour un dossier
};

class TreeReader {
public:
    virtual ~TreeReader() = default;
    // Liste récursive de tout le contenu.
    virtual bool list(std::vector<Entry>& out, std::string& err) = 0;
    virtual bool openFile(const std::string& path) = 0;
    // Lit au plus len octets : renvoie le nombre lu, 0 en fin de fichier, -1 en cas d'erreur.
    virtual long long read(void* buf, size_t len) = 0;
    virtual void closeFile() = 0;
};

// Les dossiers sont toujours écrits avant leur contenu (ordre trié).
class TreeWriter {
public:
    virtual ~TreeWriter() = default;
    virtual bool makeDir(const std::string& path) = 0;
    virtual bool beginFile(const std::string& path, uint64_t size) = 0;
    virtual bool write(const void* buf, size_t len) = 0;
    virtual bool endFile() = 0;
    // Appelé une fois à la fin (ex. validation de la save Switch).
    virtual bool finish() { return true; }
};

// Avancement : octets traités / total.
using Progress = std::function<void(uint64_t done, uint64_t total)>;

// Tri par chemin, octet par octet : même ordre sur PC et sur Switch,
// et un dossier passe toujours avant ce qu'il contient.
void sortEntries(std::vector<Entry>& entries);

// Refuse les chemins dangereux : vides, absolus, "..", "\", ":", noms finissant par "." ou " ",
// noms de périphériques Windows (CON, NUL, COM1...).
bool isSafeRelativePath(const std::string& path);

uint64_t totalBytes(const std::vector<Entry>& entries);

std::string humanSize(uint64_t bytes);

// Empreinte d'une save : SHA-256 sur la liste triée des éléments,
//   dossier : 'D' chemin '\0'
//   fichier : 'F' chemin '\0' taille (8 octets little-endian) contenu
// Deux saves ont la même empreinte si et seulement si elles ont les mêmes
// dossiers, les mêmes fichiers et le même contenu.
class TreeHasher {
public:
    void addDir(const std::string& path);
    void beginFile(const std::string& path, uint64_t size);
    void addData(const void* data, size_t len);
    Sha256::Digest finish() { return sha_.finish(); }

private:
    Sha256 sha_;
};

// Lit un fichier par morceaux et appelle onChunk pour chacun.
// S'arrête (et renvoie false) si onChunk renvoie false.
bool readFileChunks(TreeReader& reader, const Entry& entry, std::vector<uint8_t>& buffer,
                    std::string& err, const std::function<bool(const uint8_t*, size_t)>& onChunk);

bool hashTree(TreeReader& reader, std::vector<Entry> entries, Sha256::Digest& out, std::string& err);

// Copie locale (copie de sécurité, restauration, installation).
bool copyTree(TreeReader& reader, std::vector<Entry> entries, TreeWriter& writer, std::string& err,
              const Progress& progress = nullptr);

}  // namespace sb
