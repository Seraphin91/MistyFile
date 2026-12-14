#pragma once

// Réseau minimal, identique sur PC (Winsock / POSIX), sur Switch (libnx) et sur 3DS (libctru).

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "binary_io.hpp"

namespace sb::net {

// Clés d'une liaison chiffrée (calculées pendant la présentation, voir secure.hpp).
struct ChannelKeys {
    std::array<uint8_t, 32> sendKey{};
    std::array<uint8_t, 32> recvKey{};
};

// Adresse du réseau local (10.x, 172.16 à 172.31.x, 192.168.x, 169.254.x) ou de cet
// appareil (127.x). Les autres sont refusées : MistyFile ne sort jamais du réseau local.
bool isLocalAddress(const std::string& ip);

// À appeler une fois au démarrage (WSAStartup sous Windows, rien ailleurs :
// sur Switch, socketInitializeDefault() est appelé par l'app).
bool init(std::string& err);
void cleanup();

// Pourquoi une connexion a échoué. Le PC et la 3DS le disent ; la Switch répond toujours Other.
enum class ConnectFail { None, Timeout, Refused, Unreachable, Other };

// Connexion TCP avec tampons de lecture et d'écriture.
// Une lecture attend au plus 2 minutes ; les écritures partent à flush().
class TcpStream : public Stream {
public:
    ~TcpStream() override;
    TcpStream(const TcpStream&) = delete;
    TcpStream& operator=(const TcpStream&) = delete;

    bool readAll(void* data, size_t len) override;
    bool writeAll(const void* data, size_t len) override;
    bool flush() override;

    // Vrai si des données (ou la fermeture) sont arrivées dans les timeoutMs.
    bool waitReadable(int timeoutMs);
    // Coupe la connexion ; débloque un autre thread en attente de lecture.
    void abort();

    const std::string& peerAddress() const { return peer_; }

    // À partir de maintenant, tout ce qui passe est chiffré et authentifié (ChaCha20-Poly1305,
    // numéro de message compris) : une donnée modifiée, rejouée ou
    // supprimée coupe la connexion.
    void startEncryption(const ChannelKeys& keys);
    bool encrypted() const { return encrypted_; }

    // Connexion avec délai maximal (une IP qui ne répond pas ne bloque pas longtemps).
    static std::unique_ptr<TcpStream> connectTo(const std::string& ip, uint16_t port, std::string& err,
                                                int timeoutMs = 4000, ConnectFail* why = nullptr);

private:
    friend class TcpServer;
    TcpStream(intptr_t fd, std::string peer);
    bool sendRaw(const char* data, size_t len);
    bool readRaw(void* data, size_t len);
    bool sendRecord(const char* data, size_t len);
    bool readRecord();

    intptr_t fd_;
    std::string peer_;
    std::vector<char> in_;
    size_t inPos_ = 0;
    size_t inLen_ = 0;
    std::vector<char> out_;

    // Liaison chiffrée
    bool encrypted_ = false;
    bool broken_ = false;
    ChannelKeys keys_;
    uint64_t sendSeq_ = 0;
    uint64_t recvSeq_ = 0;
    std::vector<uint8_t> plain_;
    size_t plainPos_ = 0;
    std::vector<uint8_t> sendFrame_;
    std::vector<uint8_t> recvFrame_;
};

class TcpServer {
public:
    TcpServer() = default;
    ~TcpServer();
    TcpServer(const TcpServer&) = delete;
    TcpServer& operator=(const TcpServer&) = delete;

    // bindIp : "0.0.0.0" pour tout le réseau local, "127.0.0.1" pour les tests sur un seul PC.
    bool listen(const std::string& bindIp, uint16_t port, std::string& err);
    // timeoutMs < 0 : attend indéfiniment. Renvoie nullptr avec err vide si le délai est écoulé.
    std::unique_ptr<TcpStream> accept(std::string& err, int timeoutMs = -1);
    void close();

private:
    intptr_t fd_ = -1;
};

#ifdef __3DS__
// connect() avec délai, sur une socket déjà non bloquante. error : errno de l'échec.
bool connectWithin(int fd, const void* addr, size_t addrLen, int timeoutMs, int& error);

// L'app se ferme : toutes les attentes du réseau, en cours et à venir, échouent tout de suite.
void cancelWaits();
bool waitsCancelled();
#endif

// Côté Switch : envoie la requête de découverte à chaque adresse de targets (adresses de
// diffusion, ex. "255.255.255.255" et "192.168.1.255") et attend la réponse d'un PC.
bool discoverServer(const std::vector<std::string>& targets, uint16_t port, const std::string& request,
                    const std::string& replyPrefix, int timeoutMs, std::string& ipOut,
                    std::string& nameOut, std::string& err);

// Côté PC : répond aux requêtes de découverte jusqu'à ce que stop passe à true.
// reply() est rappelée à chaque requête (le nom du PC peut changer).
bool runDiscoveryResponder(const std::string& bindIp, uint16_t port, const std::string& request,
                           const std::function<std::string()>& reply, const std::atomic<bool>& stop,
                           std::string& err);

}  // namespace sb::net
