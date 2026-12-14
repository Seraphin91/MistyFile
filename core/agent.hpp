#pragma once

// "Agent" = le côté Switch de la connexion : il exécute les requêtes du PC.
// La logique est commune ; seul l'accès aux fichiers (Backend) change entre la
// vraie Switch et la fausse Switch de test sur PC.

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "platform.hpp"
#include "protocol.hpp"
#include "tree.hpp"

namespace sb::agent {

// Où se trouve la save d'un jeu sur la console.
//   Switch : jeu officiel (save d'un profil) ou dossier de la carte SD (homebrew)
//   3DS : jeu installé, ou cartouche insérée : deux saves à part, même pour le même jeu (la 3DS n'a
//         pas de profils)
//   DS  : fichier .sav sur la carte SD (TWiLight Menu++, nds-bootstrap...)
struct Location {
    enum class Kind { Sd, Official, Ctr, Nds };
    Kind kind = Kind::Sd;
    std::string path;     // Sd : "sdmc:/switch/mon-jeu/saves" ; Nds : "sdmc:/roms/nds/saves/mon-jeu.sav"
    std::string titleId;  // Official, Ctr : 16 chiffres hexadécimaux
    std::string userId;   // Official : 32 chiffres hexadécimaux (profil)
    bool card = false;    // Ctr : save de la cartouche (sinon : celle du jeu installé)

    Platform platform() const {
        return kind == Kind::Ctr ? Platform::Ctr : kind == Kind::Nds ? Platform::Nds : Platform::Switch;
    }
    Console console() const { return consoleOf(platform()); }
    // La save est un seul fichier (kSingleFile dans l'arborescence échangée), pas un dossier.
    bool singleFile() const { return kind == Kind::Nds; }
    bool complete() const;  // tout ce qui désigne la save est rempli

    std::vector<std::string> toArgs() const;
    static bool fromArgs(const std::vector<std::string>& args, Location& out, std::string& err);
    // Nom de dossier stable pour ranger les copies de sécurité.
    std::string key() const;
    // Texte lisible ("sdmc:/..." ou "jeu 0100... / profil ...").
    std::string label() const;
};

// Ce qu'il faut faire quand un jeu n'est pas disponible (isBusy) : le fermer, ou insérer sa cartouche.
std::string busyText(const Location& loc);

// "sdmc:/a//b/" -> "sdmc:/a/b"
std::string normalizeSdPath(const std::string& path);

// Save d'un jeu DS : un fichier de sauvegarde brut (.sav, ou .sav1 à .sav9 de TWiLight Menu++).
bool isNdsSaveName(const std::string& name);
bool checkNdsPath(const std::string& path, std::string& err);

// Save en un seul fichier : elle circule (réseau, zip) sous ce nom, le même partout. Chaque appareil
// garde son propre nom de fichier : renommer la ROM d'un côté ne change pas l'empreinte.
constexpr const char* kSingleFile = "save.sav";
constexpr uint64_t kMaxSingleFile = 64ull * 1024 * 1024;  // les cartouches DS vont jusqu'à 8 Mo
// Arborescence reçue pour un tel jeu : ce fichier, et rien d'autre.
bool checkSingleFileTree(const std::vector<Entry>& entries, std::string& err);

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
    // Emplacements de cette console : une demande pour une autre est refusée avant d'arriver ici.
    virtual Console console() const { return Console::Switch; }
    virtual proto::Response listProfiles() = 0;                       // lignes [id profil, nom]
    // Lignes [title ID, nom], et "card" en plus pour la cartouche insérée (3DS).
    virtual proto::Response listTitles(const std::string& userId) = 0;
    virtual proto::Response listDir(const std::string& sdPath) = 0;    // lignes [nom, "d"/"f", taille]
    virtual proto::Response listApps() = 0;                           // lignes [title ID, nom]
    // Image d'un jeu installé (kind "title", arg = title ID) ou d'un .nro (kind "nro",
    // arg = chemin SD). jpeg = contenu du fichier JPEG.
    virtual bool readIcon(const std::string& kind, const std::string& arg, std::string& jpeg, std::string& err) = 0;
    // nullptr avec missing = true : pas (encore) de save à cet emplacement.
    virtual std::unique_ptr<ReadHandle> openRead(const Location& loc, bool& missing, std::string& err) = 0;
    virtual std::unique_ptr<WriteHandle> openWrite(const Location& loc, std::string& err) = 0;
    // Vrai si le jeu est ouvert (sa save ne doit pas être modifiée), ou si sa cartouche n'est pas là.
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
