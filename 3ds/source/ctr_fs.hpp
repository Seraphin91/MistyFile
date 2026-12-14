#pragma once

// Fichiers de la 3DS, par le service FS de la console : la carte SD et la save d'un jeu se lisent
// et s'écrivent de la même façon (un « volume », et des chemins "/dossier/fichier" en UTF-8).
// La liste d'un dossier donne directement les tailles : un seul appel pour 32 fichiers, là où les
// fonctions standard en demandent un par fichier.

#include <3ds.h>

#include <memory>
#include <string>
#include <vector>

#include "tree.hpp"

namespace ctr {

struct DirItem {
    std::string name;
    bool isDir = false;
    uint64_t size = 0;
};

class Volume {
public:
    Volume() = default;
    ~Volume() { close(); }
    Volume(const Volume&) = delete;
    Volume& operator=(const Volume&) = delete;

    Result openSd();
    // Save d'un jeu installé ou d'une cartouche 3DS.
    Result openSave(FS_MediaType media, u64 titleId);
    void close();

    // Contenu direct d'un dossier (dossiers d'abord, puis par nom). false si illisible.
    bool list(const std::string& dir, std::vector<DirItem>& out) const;
    bool isDir(const std::string& path) const;
    bool isFile(const std::string& path, uint64_t* size = nullptr) const;
    bool exists(const std::string& path) const { return isFile(path) || isDir(path); }
    bool makeDir(const std::string& path);   // vrai aussi s'il existe déjà
    bool makeDirs(const std::string& path);  // et ses parents
    bool removeFile(const std::string& path);
    bool rename(const std::string& from, const std::string& to);  // fichier ou dossier
    bool removeContents(const std::string& dir, std::string& err);
    void removeTree(const std::string& path);  // ignore ce qui n'existe pas
    bool open(const std::string& path, u32 flags, Handle& out) const;
    bool create(const std::string& path, uint64_t size);
    // Save : rend les écritures définitives.
    bool commit();

    // Réussi ? Sinon, garde le code d'erreur de la console pour le message.
    bool did(Result rc) const {
        if (R_FAILED(rc)) error_ = rc;
        return R_SUCCEEDED(rc);
    }
    Result lastError() const { return error_; }

private:
    FS_Archive archive_ = 0;
    bool open_ = false;
    mutable Result error_ = 0;
};

// Carte SD, ouverte au démarrage (openCard) et gardée ouverte.
Volume& card();
Result openCard();

// "sdmc:/a/b" -> "/a/b" (chemin sur le volume de la carte SD).
std::string onCard(const std::string& sdPath);
std::string join(const std::string& dir, const std::string& name);
std::string parentOf(const std::string& path);

// Petits fichiers de la carte SD (chemin sur le volume). L'ancien contenu reste lisible si la
// console s'éteint pendant l'écriture.
bool writeText(const std::string& path, const std::string& text);
std::string readText(const std::string& path);

// Aucune save pour ce jeu (jamais lancé), d'après le résultat de openSave.
bool saveMissing(Result rc);

// Contenu d'un dossier d'un volume ("" : la racine).
class VolumeReader : public sb::TreeReader {
public:
    VolumeReader(const Volume& volume, std::string root) : volume_(volume), root_(std::move(root)) {}
    ~VolumeReader() override { closeFile(); }
    bool list(std::vector<sb::Entry>& out, std::string& err) override;
    bool openFile(const std::string& path) override;
    long long read(void* buf, size_t len) override;
    void closeFile() override;

protected:
    bool openPath(const std::string& full);

    const Volume& volume_;
    std::string root_;

private:
    bool walk(const std::string& rel, std::vector<sb::Entry>& out, std::string& err);

    Handle file_ = 0;
    uint64_t at_ = 0;
};

// Save d'un jeu DS : un seul fichier, toujours présenté sous le même nom (agent::kSingleFile).
class SingleFileReader : public VolumeReader {
public:
    SingleFileReader(const Volume& volume, std::string path) : VolumeReader(volume, std::move(path)) {}
    bool list(std::vector<sb::Entry>& out, std::string& err) override;  // liste vide : pas de fichier
    bool openFile(const std::string& path) override;
};

class VolumeWriter : public sb::TreeWriter {
public:
    VolumeWriter(Volume& volume, std::string root) : volume_(volume), root_(std::move(root)) {}
    ~VolumeWriter() override { closeFile(); }
    bool makeDir(const std::string& path) override;
    bool beginFile(const std::string& path, uint64_t size) override;
    bool write(const void* buf, size_t len) override;
    bool endFile() override;

private:
    void closeFile();

    Volume& volume_;
    std::string root_;
    Handle file_ = 0;
    uint64_t at_ = 0, size_ = 0;
};

}  // namespace ctr
