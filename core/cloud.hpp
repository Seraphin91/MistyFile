#pragma once

// Rangement des saves sur Google Drive, commun au PC et aux consoles :
//
//   MistyFile/                         dossier racine              mf=root ; keep : copies gardées (tous les jeux)
//     switch/ 3ds/ nds/                un dossier par machine      mf=platform, platform
//       <nom du jeu>/                  un dossier par jeu          mf=game, key, keep ; description : le jeu (JSON)
//         <nom du jeu>.zip             la save actuelle            mf=save, key, hash, files, bytes, date, from, dev
//         <nom du jeu> (<date>).zip    ses anciennes versions      mf=old, mêmes propriétés
//         icon.png                     son image (PNG 256 x 256)   mf=icon, key, hash (SHA-256 du fichier)
//
// Chaque élément est reconnu à ses propriétés (appProperties), jamais à son nom ni à sa place :
// renommer ou déplacer un fichier dans le Drive ne casse rien. MistyFile ne voit que les
// fichiers qu'il a créés lui-même (droit drive.file).

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "agent.hpp"
#include "google.hpp"
#include "json.hpp"
#include "model.hpp"
#include "platform.hpp"
#include "tree.hpp"

namespace sb::cloud {

// Identité d'un jeu sur le Drive, la même sur tous les appareils : empreinte (64 caractères
// hexadécimaux) de l'emplacement de sa save sur la console. Pour la 3DS et la DS, la machine est
// écrite devant ("3ds-", "nds-") : la clé dit tout de suite à quelle partie le jeu appartient, et
// les versions 1.0 de MistyFile, qui ne connaissent que la Switch, ignorent ces jeux.
std::string gameKey(const agent::Location& loc);
bool validKey(const std::string& key);
Platform platformOfKey(const std::string& key);  // clé valide

// Emplacement d'un jeu en JSON, le même dans les fiches du Drive et dans les listes de jeux.
// À la lecture, tout est vérifié (emplacement sûr, identifiants, longueurs).
void locationToJson(json::Value& v, const agent::Location& loc, const std::string& titleName,
                    const std::string& userName);
bool locationFromJson(const json::Value& v, agent::Location& loc, std::string& titleName, std::string& userName);

// Le jeu, décrit sur le Drive pour les autres appareils.
struct GameMeta {
    std::string name;
    agent::Location loc;
    std::string titleName;
    std::string userName;
};
std::string metaToJson(const GameMeta& meta);
// Texte venu du Drive : tout est vérifié (emplacement sûr, identifiants, longueurs).
bool metaFromJson(const std::string& text, GameMeta& out);

struct SaveFile {
    std::string id;       // fichier du Drive
    std::string parent;   // son dossier
    bool old = false;     // ancienne version (mf=old)
    std::string hash;     // empreinte de la save (TreeHasher, hexadécimal)
    uint64_t zipSize = 0;
    uint64_t files = 0;
    uint64_t bytes = 0;
    std::string date;     // "jj/mm/aaaa hh:mm", heure de l'appareil qui l'a envoyée
    std::string from;     // "pc", "switch" ou "3ds"
    std::string device;   // nom de cet appareil
    std::string created;  // RFC 3339, horloge de Google : ordre des versions
};

// Image d'un jeu, partagée par tous les appareils : envoyée par celui qui en a une (le PC, ou la
// Switch pour un jeu installé), reçue par les autres. Vérifiée à la réception (empreinte, taille).
constexpr uint64_t kMaxIconFile = 1024 * 1024;
struct IconFile {
    std::string id;
    std::string hash;  // SHA-256 du fichier PNG (hexadécimal)
    uint64_t size = 0;
    std::string created;
};
// Version d'une image pour l'interface (32 premiers bits de l'empreinte, jamais 0).
uint32_t iconVersion(const std::string& hash);
// Empreinte d'un fichier d'image (SHA-256, hexadécimal).
std::string iconHash(const std::string& png);

// Anciennes versions gardées sur le Drive : réglage partagé par tous les appareils, enregistré
// sur le Drive (propriété keep du dossier racine, et du dossier d'un jeu pour un nombre propre à lui).
constexpr int kDefaultDriveKeep = 10;
constexpr int kMaxDriveKeep = 100;

struct RemoteGame {
    std::string key;
    std::string folderId;  // "" : pas encore de dossier
    std::string folderName;
    std::string folderParent;  // dossier qui le contient (ancien rangement : MistyFile directement)
    std::string description;
    bool hasMeta = false;
    GameMeta meta;
    bool hasSave = false;
    SaveFile save;                // la plus récente
    std::vector<SaveFile> older;  // anciennes versions, de la plus récente à la plus ancienne
    bool hasIcon = false;
    IconFile icon;                // la plus récente
    int keep = -1;                // anciennes versions gardées pour ce jeu (-1 : réglage général)
};

struct Snapshot {
    std::string rootId;                       // "" : rien encore sur le Drive
    std::map<Platform, std::string> platformIds;  // MistyFile/switch, 3ds, nds (absent : pas encore créé)
    std::map<std::string, RemoteGame> games;  // par clé
    int keep = -1;                            // réglage général (-1 : jamais choisi, kDefaultDriveKeep)
    const RemoteGame* find(const std::string& key) const;
    // Anciennes versions gardées pour ce jeu ("" : réglage général), défaut compris.
    int keepFor(const std::string& key) const;
};

class Store {
public:
    // consoles : celles dont les jeux sont montrés (une app de console : la sienne ; le PC : toutes).
    explicit Store(google::Drive& drive, std::vector<Console> consoles = {Console::Switch})
        : drive_(drive), consoles_(std::move(consoles)) {}

    // Tout ce que MistyFile a sur le Drive, en une seule liste.
    bool scan(Snapshot& out, std::string& err);

    // Envoie une save (fichier zip prêt, lu par read). L'ancienne devient une ancienne version ;
    // seules les plus récentes sont gardées, autant que le réglage du Drive (relu juste avant).
    // snap est mis à jour.
    bool putSave(Snapshot& snap, const std::string& key, const GameMeta& meta, SaveFile info,
                 const google::Drive::ReadAt& read, std::string& err, const Progress& progress = nullptr);

    bool getSave(const SaveFile& save, const http::Sink& sink, const std::function<bool()>& restart,
                 std::string& err);

    // Met le dossier du jeu, et tout ce qui lui appartient, dans la corbeille du Drive.
    bool trashGame(Snapshot& snap, const std::string& key, std::string& err);

    // Image du jeu (fichier PNG) : remplace la précédente, dans le dossier du jeu (créé au besoin).
    // Rien n'est envoyé si le Drive a déjà la même. snap est mis à jour.
    bool putIcon(Snapshot& snap, const std::string& key, const GameMeta& meta, const std::string& png, std::string& err);
    // Contenu de l'image, vérifié : taille et empreinte annoncées.
    bool getIcon(const IconFile& icon, std::string& png, std::string& err);

    // Anciennes versions à garder, enregistré sur le Drive pour tous les appareils : réglage
    // général (key vide, 0 à kMaxDriveKeep) ou propre à un jeu déjà sur le Drive (-1 : réglage
    // général). Appliqué au prochain envoi. snap est mis à jour.
    bool setKeep(Snapshot& snap, const std::string& key, int keep, std::string& err);

    // Range dans le dossier de leur machine les dossiers de jeux d'avant la 0.7 (directement dans MistyFile).
    // Sans gravité si cela échoue : refait à la vérification suivante.
    void tidy(Snapshot& snap);

private:
    bool ensureRoot(Snapshot& snap, std::string& err);
    // Dossier de cette machine, créé au besoin ; "" : échec.
    std::string ensurePlatform(Snapshot& snap, Platform platform, std::string& err);
    bool ensureFolder(Snapshot& snap, RemoteGame& game, const GameMeta& meta, std::string& err);

    google::Drive& drive_;
    std::vector<Console> consoles_;
};

// Nom de fichier lisible dans le Drive et une fois téléchargé (caractères gênants remplacés).
std::string fileName(const std::string& name);

// ---------------------------------------------------------------- Statut et sens de copie
// Même règle qu'en mode local (3 empreintes), Google Drive à la place de l'autre appareil :
// "Pc" = cet appareil (le PC, ou la Switch en mode Google Drive), "Switch" = Google Drive.

model::Verdict verdict(bool localExists, const std::string& localHash, bool driveExists, const std::string& driveHash,
                       const std::string& reference);

enum class Action { Nothing, Push, Pull };  // Push : cet appareil -> Google Drive

// Que faire pour une synchro. Rien à faire : ok et message disent pourquoi.
// onSwitch : textes pour « cette Switch » au lieu du PC.
Action decide(model::SyncMode mode, model::Verdict v, bool localExists, bool driveExists, bool onSwitch, bool& ok,
              std::string& message);

}  // namespace sb::cloud
