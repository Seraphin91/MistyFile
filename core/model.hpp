#pragma once

// Ce que les deux apps affichent : liste des jeux, état de chaque save, état de la
// connexion et réglages. Le PC le calcule ; la Switch le reçoit par la connexion
// "contrôle" (chaque structure se convertit en ligne de texte du protocole).

#include <cstdint>
#include <string>
#include <vector>

#include "agent.hpp"
#include "platform.hpp"
#include "protocol.hpp"

namespace sb::model {

// Statut d'un jeu, à 3 empreintes :
//   S = save de la Switch, P = save du PC, R = référence (dernière synchro).
enum class Verdict {
    NotConfigured,
    Unknown,      // pas encore vérifié / Switch absente
    UpToDate,
    PcNewer,
    SwitchNewer,
    Conflict,
    OnlyPc,
    OnlySwitch,
    NoSave,
    Busy,
    Error,
};

// Push = PC -> Switch, Pull = Switch -> PC, Smart = dans le bon sens.
enum class SyncMode { Smart, Push, Pull };
std::string modeName(SyncMode mode);
bool parseMode(const std::string& text, SyncMode& mode);

struct GameInfo {
    std::string id;
    std::string name;
    Platform platform = Platform::Switch;  // machine du jeu, fixée à la création
    bool official = false;  // Switch : jeu officiel (save d'un profil) ou homebrew ; fixé à la création
    std::string sdPath;     // homebrew : dossier de la save sur la carte SD ; DS : fichier .sav
    std::string titleId;    // officiel, 3DS
    bool card = false;      // 3DS : save de la cartouche (sinon : celle du jeu installé) ; fixé à la création
    std::string userId;
    std::string titleName;
    std::string userName;
    std::string pcDir;

    Verdict verdict = Verdict::Unknown;
    std::string errorText;  // pour Verdict::Error
    int pending = 0;        // travaux en attente ou en cours
    std::string lastMessage;
    bool lastOk = true;

    bool swKnown = false, swExists = false;
    uint64_t swFiles = 0, swBytes = 0;
    std::string swHash;
    bool pcKnown = false, pcExists = false;
    uint64_t pcFiles = 0, pcBytes = 0;
    std::string pcHash;
    std::string lastHash;
    std::string lastSync;
    std::string lastFrom;   // origine de la save à la dernière synchro : "switch", "pc" ou ""

    uint32_t iconVersion = 0;  // 0 = pas d'image (image par défaut)
    std::string iconSource;    // "", "auto", "title:<id>", "nro:<chemin>", "file", "none"
    // Copies de sécurité propres à ce jeu, sur le PC comme sur la Switch (-1 : réglage général).
    // En mode Google Drive : celles de cet appareil seulement.
    int backupsKeep = -1;
    // Mode Google Drive : anciennes versions gardées sur le Drive pour ce jeu, réglage partagé par
    // tous les appareils (-1 : réglage général). Propre à l'app : pas transmis par le protocole.
    int driveKeep = -1;
    // Mode Google Drive : jeu seulement sur le Drive (envoyé par un autre appareil), pas encore
    // sur cet appareil. Propre à l'app : pas transmis par le protocole.
    bool driveOnly = false;
};

void setLocation(GameInfo& g, const agent::Location& loc);

struct Status {
    bool switchConnected = false;  // connexion "agent" établie (transferts possibles)
    std::string switchName;
    std::string switchIp;
    bool busy = false;
    std::string activity;
    uint64_t done = 0;
    uint64_t total = 0;
    uint32_t queued = 0;
    std::string pcName;
    std::string pcIps;
    uint64_t revision = 0;  // change dès que quelque chose change
};

struct Settings {
    std::string pcName;
    int backupsToKeep = 10;  // copies de sécurité de cet appareil
    // Mode Google Drive : anciennes versions gardées sur le Drive, réglage partagé par tous les
    // appareils (-1 : Drive pas encore lu). Propre à l'app : pas transmis par le protocole.
    int driveBackups = -1;
    bool confirmOverwrite = true;
    bool autoCheck = true;
    float textScale = 1.0f;
    std::string language = "en";  // langue des deux apps (voir i18n.hpp)
};

proto::Row toRow(const GameInfo& g);
bool fromRow(const proto::Row& row, GameInfo& g);
proto::Row toRow(const Status& s);
bool fromRow(const proto::Row& row, Status& s);
proto::Row toRow(const Settings& s);
bool fromRow(const proto::Row& row, Settings& s);

// Nouveau jeu, tel que choisi dans l'assistant "Ajouter un jeu".
struct NewGame {
    Platform platform = Platform::Switch;
    bool official = false;
    bool card = false;
    std::string name;
    std::string sdPath;
    std::string titleId, userId, titleName, userName;
    std::string pcDir;
};
std::vector<std::string> toArgs(const NewGame& g);
bool fromArgs(const std::vector<std::string>& args, NewGame& g);
void setLocation(NewGame& g, const agent::Location& loc);
// Emplacement choisi pour ce nouveau jeu, vérifié (err : pourquoi il est refusé).
bool locationOf(const NewGame& g, agent::Location& loc, std::string& err);

}  // namespace sb::model
