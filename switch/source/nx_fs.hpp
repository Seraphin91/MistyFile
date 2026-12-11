#pragma once

// Accès aux fichiers sur Switch : carte SD ("sdmc:/...") et save d'un jeu montée
// comme un périphérique ("sbsave:/..."), via les fonctions POSIX de libnx.

#include <switch.h>

#include <cstdio>
#include <string>
#include <vector>

#include "tree.hpp"

namespace nx {

constexpr const char* kSaveDevice = "sbsave";
constexpr const char* kSaveRoot = "sbsave:";

// root + "/" + rel  (root + "/" si rel est vide). root ne finit jamais par '/'.
std::string join(const std::string& root, const std::string& rel);

// Crée tous les dossiers d'un chemin "sdmc:/a/b/c".
bool mkdirs(const std::string& path);

// Vide un dossier (le dossier lui-même est conservé).
bool removeContents(const std::string& root, std::string& err);

// Supprime un dossier et tout son contenu (ignore s'il n'existe pas).
void removeTree(const std::string& root);

// Noms des sous-dossiers, triés.
std::vector<std::string> listSubdirs(const std::string& dir);

struct DirItem {
    std::string name;
    bool isDir = false;
    uint64_t size = 0;
};

// Contenu direct d'un dossier (dossiers d'abord, puis fichiers, par nom). false si illisible.
bool listDir(const std::string& dir, std::vector<DirItem>& out);

// "sdmc:/" + "a" -> "sdmc:/a" ; "sdmc:/x" + "a" -> "sdmc:/x/a"
std::string child(const std::string& dir, const std::string& name);

bool isDirectory(const std::string& path);
bool pathExists(const std::string& path);
// Déplace un fichier ou un dossier (même carte SD).
bool movePath(const std::string& from, const std::string& to);

// Garde les `keep` sous-dossiers les plus récents (noms = dates triables), supprime les autres.
void pruneSubdirs(const std::string& dir, size_t keep);

bool writeTextFile(const std::string& path, const std::string& text);
std::string readTextFile(const std::string& path);

class PosixTreeReader : public sb::TreeReader {
public:
    explicit PosixTreeReader(std::string root) : root_(std::move(root)) {}
    ~PosixTreeReader() override { closeFile(); }
    bool list(std::vector<sb::Entry>& out, std::string& err) override;
    bool openFile(const std::string& path) override;
    long long read(void* buf, size_t len) override;
    void closeFile() override;

private:
    bool walk(const std::string& rel, std::vector<sb::Entry>& out, std::string& err);

    std::string root_;
    int fd_ = -1;  // lecture sans stdio : voir openFile
};

class PosixTreeWriter : public sb::TreeWriter {
public:
    explicit PosixTreeWriter(std::string root) : root_(std::move(root)) {}
    ~PosixTreeWriter() override;
    bool makeDir(const std::string& path) override;
    bool beginFile(const std::string& path, uint64_t size) override;
    bool write(const void* buf, size_t len) override;
    bool endFile() override;

protected:
    std::string root_;
    std::string current_;
    FILE* file_ = nullptr;
};

// Écrit dans la save montée. Une save Switch a un "journal" de taille limitée :
// les écritures ne sont définitives qu'après validation (commit), et on ne peut
// pas écrire plus que la taille du journal entre deux validations. On valide donc
// après chaque fichier et tous les `budget` octets.
class SaveTreeWriter : public PosixTreeWriter {
public:
    explicit SaveTreeWriter(int64_t journalSize);
    bool makeDir(const std::string& path) override;
    bool write(const void* buf, size_t len) override;
    bool endFile() override;
    bool finish() override;

private:
    bool commit();

    uint64_t budget_;
    uint64_t sinceCommit_ = 0;
};

bool commitSave();

// Save d'un jeu pour un profil, montée sur "sbsave:" le temps de l'objet.
class MountedSave {
public:
    MountedSave() = default;
    ~MountedSave() { unmount(); }
    MountedSave(const MountedSave&) = delete;
    MountedSave& operator=(const MountedSave&) = delete;

    bool mount(u64 applicationId, AccountUid uid, std::string& err);
    // Après un échec de mount : vrai si ce jeu n'a pas (encore) de save pour ce profil.
    bool notFound() const { return notFound_; }
    void unmount();
    // Capacité totale de la save (en octets), si le système la donne.
    bool totalSpace(int64_t& out) const;

private:
    bool mounted_ = false;
    bool notFound_ = false;
};

}  // namespace nx
