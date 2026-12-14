#pragma once

// Connexion d'une console au PC, commune aux apps Switch et 3DS : PC associés, et une tentative de
// connexion (adresses connues, recherche sur le réseau, association par code). Les apps décident
// quand essayer et quoi montrer ; attempt() se fait dans un thread à part, sur des copies.

#include <memory>
#include <string>
#include <vector>

#include "crypto.hpp"
#include "net.hpp"
#include "protocol.hpp"
#include "secure.hpp"

namespace sb::remote {

// PC associé à cette console.
struct KnownPc {
    std::string id;
    std::string name;
    std::string ip;
    crypto::Key key{};
};

namespace link {

struct Options {
    proto::Ports ports;
    int connectTimeoutMs = 1500;
    int discoveryMs = 2500;
    // 3DS : dit pourquoi le PC ne répond pas. Pour reconnaître une app PC sans partie 3DS (1.0.0),
    // on essaie aussi le port de sa partie Switch (0 : pas d'essai).
    bool explain = false;
    uint16_t switchPort = 0;
};

// Une tentative de connexion, préparée sur le thread principal et faite dans un autre.
struct Plan {
    std::vector<std::string> ips;  // essayées dans l'ordre
    bool discover = false;         // puis recherche sur le réseau
    bool allowPairing = false;     // PC inconnu : on demande un code (sinon : échec)
    bool manual = false;           // demandée par l'utilisateur
};
struct Outcome {
    enum class Kind { Connected, NeedCode, Forgotten, Failed } kind = Kind::Failed;
    std::unique_ptr<net::TcpStream> agent, control;
    std::unique_ptr<secure::Pairing> pairing;
    secure::Identity server;
    std::string ip, error;
    std::vector<std::string> log;
};
struct Snapshot {  // copie pour le thread de connexion
    secure::Identity me;
    std::vector<KnownPc> pcs;
    Options options;
    std::vector<std::string> broadcast;
    ~Snapshot();
};
Outcome attempt(const Plan& plan, const Snapshot& snap);

// Fichier pcs.txt : une ligne par PC (identifiant, clé, dernière IP, nom).
std::vector<KnownPc> parsePcs(const std::string& text);
std::string formatPcs(const std::vector<KnownPc>& pcs);  // à effacer après usage (clés)

// Texte proposé dans le clavier : dernière IP, sinon le début de l'adresse du réseau local.
std::string ipPrefill(const std::string& lastIp, const std::vector<std::string>& broadcastTargets);

// Image gardée d'un jeu : "icon_<id>.rgba" ("" si l'id ne convient pas à un nom de fichier).
std::string iconFile(const std::string& id);
std::string quoted(const std::string& name);  // "PC" entre guillemets, ou « le PC » sans nom
std::string trim(const std::string& text);
std::string nowHms();  // "21:14:05", pour le journal

}  // namespace link
}  // namespace sb::remote
