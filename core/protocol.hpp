#pragma once

// Protocole réseau v3 entre l'app PC et l'app Switch.
//
// Deux connexions TCP, ouvertes par la Switch :
//  - "agent" (port tcp)      : le PC envoie des requêtes, la Switch (l'agent) y répond.
//  - "contrôle" (port control) : la Switch envoie des requêtes, le PC y répond. C'est ainsi
//    que l'app Switch affiche la liste des jeux et lance des transferts.
//
// 1. La Switch se connecte au PC ; chacun envoie sa présentation (magic, version, nom).
// 2. Le PC envoie des requêtes, la Switch répond à chacune.
//    - Read  : la réponse est suivie d'une arborescence envoyée par la Switch.
//    - Write : la Switch répond "prête", le PC envoie l'arborescence, puis la Switch
//              renvoie une réponse finale (installée ou erreur).
//
// Requête  : u8 opération, u16 nombre d'arguments, arguments (chaînes)
// Réponse  : u8 statut, chaîne message, u32 nombre de lignes, lignes (u16 n + n chaînes)
//
// Arborescence :
//   u32 nombre d'éléments (maximum), u64 total d'octets
//   pour chaque élément trié : u8 type (1 dossier, 2 fichier), chaîne chemin,
//                              [fichier : u64 taille + contenu brut]
//   fin : u8 0, u8 succès de l'envoyeur, chaîne erreur de l'envoyeur, 32 octets d'empreinte
// Une erreur locale (fichier illisible, disque plein...) n'interrompt jamais le flux :
// les deux côtés restent synchronisés et la session peut continuer.

#include <cstdint>
#include <string>
#include <vector>

#include "binary_io.hpp"
#include "platform.hpp"
#include "tree.hpp"

namespace sb::proto {

constexpr uint32_t kMagic = 0x52425653;  // "SVBR"
constexpr uint32_t kVersion = 4;  // 4 : statut Busy (MistyFile 0.5)
constexpr uint16_t kTcpPort = 47820;
constexpr uint16_t kDiscoveryPort = 47821;
constexpr uint16_t kControlPort = 47822;
constexpr uint16_t kN3dsBasePort = 47830;  // app 3DS : 47830 à 47832, à part de la Switch
constexpr const char* kDiscoveryRequest = "MISTYFILE_DISCOVER";
constexpr const char* kDiscoveryReplyPrefix = "MISTYFILE_HERE:";  // suivi du nom du PC
constexpr size_t kMaxBlob = 4 * 1024 * 1024;

// Ports utilisés. Les tests en prennent d'autres pour ne pas gêner l'app ouverte.
struct Ports {
    uint16_t tcp = kTcpPort;
    uint16_t discovery = kDiscoveryPort;
    uint16_t control = kControlPort;
    static Ports fromBase(uint16_t base) { return Ports{base, static_cast<uint16_t>(base + 1), static_cast<uint16_t>(base + 2)}; }
    static Ports forConsole(Console c) { return c == Console::N3ds ? fromBase(kN3dsBasePort) : Ports(); }
};

enum class Op : uint8_t {
    // Connexion "agent" : le PC demande, la Switch répond.
    Ping = 1,
    ListProfiles = 2,  // -> lignes [id profil, nom]
    ListTitles = 3,    // args [id profil] -> lignes [title ID, nom] (jeux avec une save)
    ListDir = 4,       // args [chemin SD] -> lignes [nom, "d" ou "f", taille]
    Describe = 5,      // args [emplacement] -> 1 ligne (voir agent::infoToRow)
    Read = 6,          // args [emplacement] -> arborescence envoyée par la Switch
    Write = 7,         // args [emplacement] -> arborescence envoyée par le PC
    Bye = 8,
    ListApps = 9,      // -> lignes [title ID, nom] (tous les jeux et homebrews installés)
    GetIcon = 10,      // args ["title", title ID] ou ["nro", chemin SD] -> réponse + bloc JPEG

    // Connexion "contrôle" : la Switch demande, le PC répond.
    CtlState = 32,       // args [révision connue] -> "same" ou lignes [état], [réglages], puis 1 ligne par jeu
    CtlSync = 33,        // args [id jeu, mode]
    CtlSyncAll = 34,     // args [mode]
    CtlCheck = 35,       // args [id jeu]
    CtlCheckAll = 36,
    CtlAddGame = 37,     // args (voir model::newGameToArgs) -> message = id du nouveau jeu
    CtlUpdateGame = 38,  // args [id jeu, clé, valeurs...]
    CtlRemoveGame = 39,  // args [id jeu]
    CtlListPcDir = 40,   // args [chemin PC, "" = racines] -> lignes [nom, chemin complet, type]
    CtlGetIcon = 41,     // args [id jeu] -> ligne [largeur, hauteur, version] + bloc RGBA
    CtlSetIcon = 42,     // args [id jeu, source, valeur]
    CtlSetSettings = 43, // args (voir model::settingsToRow)
};

bool isKnownOp(uint8_t op);

// Busy : le jeu est ouvert sur la Switch, ou sa cartouche n'est pas dans la 3DS (sa save ne peut pas
// être lue ou remplacée).
enum class Status : uint8_t { Ok = 0, Refused = 1, Error = 2, Busy = 3 };

using Row = std::vector<std::string>;

struct Request {
    Op op = Op::Ping;
    std::vector<std::string> args;
};

struct Response {
    Status status = Status::Ok;
    std::string message;
    std::vector<Row> rows;

    bool ok() const { return status == Status::Ok; }
    static Response success(std::string message = {});
    static Response failure(std::string message, Status status = Status::Error);
};

const char* opName(Op op);

// Présentation : chaque côté envoie la sienne et lit celle de l'autre.
bool sendHello(Stream& s, const std::string& name);
bool recvHello(Stream& s, std::string& peerName, std::string& err);

bool sendRequest(Stream& s, const Request& r);
bool recvRequest(Stream& s, Request& r);
bool sendResponse(Stream& s, const Response& r);
bool recvResponse(Stream& s, Response& r);

// Bloc d'octets (image) : u32 taille + octets. Envoyé après une réponse "ok".
bool sendBlob(Stream& s, const std::string& data);
bool recvBlob(Stream& s, std::string& data, size_t maxLen = kMaxBlob);

// Requête + réponse sur une connexion où l'on est le demandeur.
bool call(Stream& s, Op op, const std::vector<std::string>& args, Response& out);

// Envoie une arborescence ; out = empreinte calculée pendant l'envoi.
// inSync (facultatif) passe à false si la connexion est perdue.
bool sendTree(Stream& s, TreeReader& reader, std::vector<Entry> entries, Sha256::Digest& out,
              std::string& err, const Progress& progress = nullptr, bool* inSync = nullptr);

// Reçoit une arborescence dans writer et vérifie l'empreinte annoncée.
// writer doit viser un emplacement temporaire : en cas d'échec il peut contenir
// des données partielles. inSync (facultatif) passe à false si le flux est perdu.
bool recvTree(Stream& s, TreeWriter& writer, Sha256::Digest& out, std::string& err,
              const Progress& progress = nullptr, bool* inSync = nullptr);

}  // namespace sb::proto
