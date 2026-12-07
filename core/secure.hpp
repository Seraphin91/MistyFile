#pragma once

// Association et liaison sécurisée entre l'app PC et l'app Switch (protocole 5).
//
// Association (une seule fois par Switch, sur le port "contrôle") :
//   1. La Switch se présente (identifiant, nom, aléa).
//   2. Le PC tire un code à 6 chiffres et l'affiche. Il en dérive un point secret de la
//      courbe (Elligator 2) et envoie sa contribution d'échange de clés (CPace).
//   3. L'utilisateur tape le code sur la Switch, qui fait de même. Seuls deux appareils qui
//      ont le même code obtiennent le même secret ; chacun le prouve à l'autre.
//      Quelqu'un qui écoute le Wi-Fi n'apprend rien sur le code. Un intrus n'a droit qu'à un
//      essai par échange (3 par code, puis le code change) : une chance sur 333 333.
//   4. Les deux gardent une clé d'association de 256 bits. La Switch reste associée
//      jusqu'à ce qu'on la déconnecte dans les paramètres de l'app PC.
// Session (chaque connexion, agent et contrôle) :
//   nouvel échange X25519 + preuve, des deux côtés, de la possession de la clé d'association ;
//   ensuite tout est chiffré et authentifié (ChaCha20-Poly1305), voir net::TcpStream.
// Une Switch non associée n'obtient rien : ni la liste des jeux, ni les dossiers du PC.

#include <cstdint>
#include <functional>
#include <string>

#include "crypto.hpp"
#include "net.hpp"

namespace sb::secure {

constexpr uint32_t kMagic = 0x5954534D;        // "MSTY"
constexpr uint32_t kLegacyMagic = 0x584E4D4E;  // "NMNX" : NimbusNX (protocole 4)
constexpr uint32_t kVersion = 5;
constexpr int kCodeDigits = 6;
constexpr int kMaxCodeTries = 3;  // essais par code, ensuite le PC en tire un nouveau

struct Identity {
    std::string id;    // 32 chiffres hexadécimaux, tiré au hasard une fois pour toutes
    std::string name;  // nom affiché
};

// Nouvel identifiant aléatoire ("" si l'aléa du système est indisponible).
std::string newId();
bool isValidId(const std::string& id);

// Code d'association aléatoire : 6 chiffres ("" si l'aléa est indisponible).
std::string newPairingCode();
// Garde les chiffres ("123 456" -> "123456") ; "" s'il n'y en a pas exactement 6.
std::string normalizeCode(const std::string& typed);
// "123456" -> "123 456" (affichage).
std::string formatCode(const std::string& code);

enum class Kind : uint8_t { Session = 1, Pair = 2 };
enum class Status : uint8_t { Ok = 0, NotPaired = 1, Refused = 2, BadVersion = 3 };

// ---------------------------------------------------------------- Côté PC

struct ClientHello {
    Kind kind = Kind::Session;
    Identity client;
    std::string eph;    // session : clé publique éphémère
    std::string nonce;  // session et association
};

// Lit la présentation de la Switch (attend au plus 5 s). Une ancienne app reçoit une
// réponse qu'elle sait afficher ("versions incompatibles").
bool readClientHello(net::TcpStream& s, const Identity& me, ClientHello& out, std::string& err);
// Refuse la connexion ; message est affiché sur la Switch.
void refuse(net::TcpStream& s, const Identity& me, Status status, const std::string& message);
// Session avec une Switch associée (key = sa clé d'association). Chiffre la connexion si tout va bien.
bool acceptSession(net::TcpStream& s, const ClientHello& hello, const Identity& me, const crypto::Key& key,
                   std::string& err);

// ---------------------------------------------------------------- Côté Switch

enum class Result {
    Ok,
    NotPaired,  // le PC ne connaît pas cette Switch (ou la Switch ne connaît pas ce PC)
    WrongKey,   // les clés ne correspondent plus : il faut associer à nouveau
    Refused,    // le PC refuse (message dans err)
    Error,      // réseau, version...
};
using KeyLookup = std::function<bool(const std::string& serverId, crypto::Key& key)>;
// Ouvre une session chiffrée. server : identité annoncée par le PC (même en cas d'échec).
Result openSession(net::TcpStream& s, const Identity& me, const KeyLookup& keyFor, Identity& server,
                   std::string& err);

// ---------------------------------------------------------------- Association

class Pairing {
public:
    ~Pairing();

    // ----- Switch
    // Envoie la demande et reçoit la contribution du PC (qui affiche alors le code).
    bool startClient(net::TcpStream& s, const Identity& me, std::string& err);
    // Code tapé par l'utilisateur. 1 : associé (garder key()) ; 0 : mauvais code, on peut
    // réessayer (err dit combien d'essais il reste) ; -1 : échec (err).
    int finishClient(net::TcpStream& s, const std::string& code, std::string& err);
    int triesLeft() const { return triesLeft_; }

    // ----- PC
    // Répond à une demande lue par readClientHello. code : celui affiché sur le PC (triesLeft essais).
    bool startServer(net::TcpStream& s, const ClientHello& hello, const Identity& me, const std::string& code,
                     int triesLeft, std::string& err);
    // Attend la réponse de la Switch. 1 : bon code (key() prête, puis confirm()) ;
    // 0 : rien encore ; 2 : mauvais code (puis retry() ou fail()) ; -1 : coupure (err).
    int pollServer(net::TcpStream& s, int timeoutMs, std::string& err);
    // Bon code : la clé est enregistrée, la Switch peut se connecter.
    bool confirm(net::TcpStream& s);
    // Mauvais code : nouvel échange (triesLeft essais restants, code inchangé).
    bool retry(net::TcpStream& s, int triesLeft, std::string& err);
    // Fin sans association (mauvais codes, refus sur le PC, délai...) ; message affiché sur la Switch.
    void fail(net::TcpStream& s, const std::string& message);

    const Identity& peer() const { return peer_; }
    const crypto::Key& key() const { return key_; }

private:
    bool newRound(std::string& err);
    bool sendRound(net::TcpStream& s);
    bool readRound(net::TcpStream& s, std::string& err);
    bool deriveGenerator(const std::string& code, uint8_t g[32]) const;
    bool deriveKeys(const uint8_t shared[32], const std::string& clientShare, const std::string& serverShare);

    bool server_ = false;
    Identity client_, serverIdent_, peer_;
    std::string clientNonce_, serverNonce_;
    std::string code_;        // PC : code affiché
    uint8_t secret_[32] = {}; // PC : scalaire de l'échange en cours
    std::string share_;       // PC : sa contribution ; Switch : celle du PC
    crypto::Key isk_{};
    crypto::Key key_{};
    int triesLeft_ = kMaxCodeTries;
};

}  // namespace sb::secure
