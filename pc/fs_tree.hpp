#pragma once

// Accès aux dossiers du PC (chemins Unicode pris en charge sous Windows).

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "tree.hpp"

namespace sb::pc {

namespace fs = std::filesystem;

fs::path pathFromUtf8(const std::string& utf8);
std::string pathToUtf8(const fs::path& path);

// Chemin absolu, normalisé, sans séparateur final.
fs::path normalizeDir(const fs::path& path);

bool isEmptyOrMissing(const fs::path& dir);

class DirReader : public TreeReader {
public:
    explicit DirReader(fs::path root) : root_(std::move(root)) {}
    bool list(std::vector<Entry>& out, std::string& err) override;
    bool openFile(const std::string& path) override;
    long long read(void* buf, size_t len) override;
    void closeFile() override;

private:
    fs::path root_;
    std::ifstream in_;
};

// Save en un seul fichier (jeu DS) : montrée comme une arborescence d'un fichier, agent::kSingleFile,
// quel que soit son nom sur ce PC. Fichier absent : arborescence vide.
class SingleFileReader : public TreeReader {
public:
    explicit SingleFileReader(fs::path file) : file_(std::move(file)) {}
    bool list(std::vector<Entry>& out, std::string& err) override;
    bool openFile(const std::string& path) override;
    long long read(void* buf, size_t len) override;
    void closeFile() override;

private:
    fs::path file_;
    std::ifstream in_;
};

// Chemin réel : raccourcis (jonctions, liens) et noms courts (PROGRA~1) résolus sur la partie
// qui existe déjà. En cas d'échec, renvoie le chemin tel quel.
fs::path realPath(const fs::path& path);

// Programme, script ou raccourci que Windows peut lancer (.exe, .bat, .lnk, .ps1, .dll...).
bool isRunnableFile(const std::string& name);

class DirWriter : public TreeWriter {
public:
    // fromNetwork : fichiers venus de la Switch, les programmes et scripts sont refusés.
    explicit DirWriter(fs::path root, bool fromNetwork = false)
        : root_(std::move(root)), fromNetwork_(fromNetwork) {}
    bool makeDir(const std::string& path) override;
    bool beginFile(const std::string& path, uint64_t size) override;
    bool write(const void* buf, size_t len) override;
    bool endFile() override;
    const std::string& refused() const { return refused_; }  // premier fichier refusé

private:
    fs::path root_;
    bool fromNetwork_ = false;
    std::string refused_;
    std::ofstream out_;
};

// Liste + empreinte d'un dossier.
bool hashDir(const fs::path& dir, Sha256::Digest& out, std::vector<Entry>& entries, std::string& err);

// Copie le contenu de src vers dst (dst est créé).
bool copyDir(const fs::path& src, const fs::path& dst, std::string& err);

// Remplace dir par incoming (même dossier parent) sans jamais rester à moitié :
//   dir -> dir.mistyfile-old, incoming -> dir, puis suppression de l'ancien.
// Échoue proprement si un programme utilise encore le dossier.
bool swapDirectories(const fs::path& dir, const fs::path& incoming, std::string& err);

// Remplace file par incoming (même disque) d'un coup.
bool replaceFile(const fs::path& file, const fs::path& incoming, std::string& err);

}  // namespace sb::pc
