#pragma once

// "Agent" = le côté Switch de la connexion : il exécute les requêtes du PC.
// La logique est commune ; seul l'accès aux fichiers (Backend) change entre la
// vraie Switch et la fausse Switch de test sur PC.

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "protocol.hpp"
#include "tree.hpp"

namespace sb::agent {

// Où se trouve la save d'un jeu sur la Switch.
struct Location {
    enum class Kind { Sd, Official };
    Kind kind = Kind::Sd;
    std::string path;     // Sd : "sdmc:/switch/mon-jeu/saves"
    std::string titleId;  // Official : 16 chiffres hexadécimaux
    std::string userId;   // Official : 32 chiffres hexadécimaux (profil)

    std::vector<std::string> toArgs() const;
    static bool fromArgs(const std::vector<std::string>& args, Location& out, std::string& err);
    // Nom de dossier stable pour ranger les copies de sécurité.
    std::string key() const;
    // Texte lisible ("sdmc:/..." ou "jeu 0100... / profil ...").
    std::string label() const;
};

// "sdmc:/a//b/" -> "sdmc:/a/b"
std::string normalizeSdPath(const std::string& path);

// Vérifie un chemin de carte SD ("sdmc:/" puis des noms, sans "..").
// asSave : emplacement de save, donc au moins 2 niveaux et pas de dossier système.
bool checkSdPath(const std::string& path, bool asSave, std::string& err);

bool isHex(const std::string& text, size_t length);

// État d'une save, renvoyé par Describe.
struct SaveInfo {
    bool exists = false;  // faux si absente ou vide
    std::string hashHex;
    uint64_t files = 0;
    uint64_t bytes = 0;
    bool busy = false;    // jeu ouvert sur la Switch
};
proto::Row infoToRow(const SaveInfo& info);
bool infoFromRow(const proto::Row& row, SaveInfo& info);

// Nombre de fichiers, taille et empreinte d'une arborescence.
bool summarize(TreeReader& reader, const std::vector<Entry>& entries, SaveInfo& info, std::string& err);

// Empreinte d'une arborescence vide : on refuse toujours d'installer une save vide.
bool isEmptyTreeDigest(const Sha256::Digest& digest);

class ReadHandle {
public:
    virtual ~ReadHandle() = default;
    virtual TreeReader& reader() = 0;
    std::vector<Entry> entries;
};

class WriteHandle {
public:
    virtual ~WriteHandle() = default;  // supprime ce qui a été reçu sans être installé
    // Écrit dans un emplacement temporaire : la save n'est pas touchée pendant la réception.
    virtual TreeWriter& writer() = 0;
    // Vérifie ce qui a été reçu, fait une copie de sécurité de la save actuelle,
    // puis la remplace. backupNote : où se trouve la copie de sécurité.
    virtual bool install(const Sha256::Digest& expected, const Progress& progress, std::string& backupNote,
                         std::string& err) = 0;
};

class Backend {
public:
    virtual ~Backend() = default;
    virtual proto::Response listProfiles() = 0;                       // lignes [id profil, nom]
    virtual proto::Response listTitles(const std::string& userId) = 0;  // lignes [title ID, nom]
    virtual proto::Response listDir(const std::string& sdPath) = 0;    // lignes [nom, "d"/"f", taille]
    virtual proto::Response listApps() = 0;                           // lignes [title ID, nom]
    // Image d'un jeu installé (kind "title", arg = title ID) ou d'un .nro (kind "nro",
    // arg = chemin SD). jpeg = contenu du fichier JPEG.
    virtual bool readIcon(const std::string& kind, const std::string& arg, std::string& jpeg, std::string& err) = 0;
    // nullptr avec missing = true : pas (encore) de save à cet emplacement.
    virtual std::unique_ptr<ReadHandle> openRead(const Location& loc, bool& missing, std::string& err) = 0;
    virtual std::unique_ptr<WriteHandle> openWrite(const Location& loc, std::string& err) = 0;
    // Vrai si le jeu est ouvert : sa save ne doit pas être modifiée.
    virtual bool isBusy(const Location& loc) = 0;
};

struct Hooks {
    std::function<void(const std::string&)> log;                  // journal à l'écran
    std::function<Progress(const std::string& label)> progress;  // barre d'avancement
};

// Traite une requête déjà lue. Renvoie false si la connexion doit être fermée
// (coupure, flux désynchronisé, ou Bye).
bool handleRequest(Stream& s, Backend& backend, const proto::Request& req, const Hooks& hooks);

}  // namespace sb::agent
