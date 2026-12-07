#pragma once

// Connexion "contrôle" : l'app Switch s'y connecte pour afficher la liste des jeux
// du PC et lancer des actions (envoyer, récupérer, ajouter un jeu...).
// Un thread attend la Switch ; chaque requête est exécutée par le contrôleur, sur
// le thread de l'interface du PC.

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "controller.hpp"
#include "net.hpp"
#include "secure.hpp"

namespace sb::pc {

class ControlServer {
public:
    ControlServer() = default;
    ~ControlServer() { stop(); }
    ControlServer(const ControlServer&) = delete;
    ControlServer& operator=(const ControlServer&) = delete;

    bool start(Controller& controller, const std::string& bindIp, uint16_t port, const std::string& pcName,
               std::string& err);
    void stop();

private:
    void loop();
    // Sert une Switch. Rend la connexion suivante si la même Switch revient (ancienne liaison
    // coupée sans prévenir, par exemple pendant la veille de la console).
    std::unique_ptr<net::TcpStream> serve(net::TcpStream& conn, const secure::ClientHello& client,
                                          secure::ClientHello& nextHello);
    // Association d'une nouvelle Switch : code affiché sur le PC, tapé sur la Switch.
    void pair(net::TcpStream& conn, const secure::ClientHello& hello, const secure::Identity& me);
    // Traite une requête ; peut envoyer un bloc après la réponse (image).
    bool handle(net::TcpStream& conn, const proto::Request& req);

    Controller* controller_ = nullptr;
    std::string pcName_;
    net::TcpServer server_;
    std::thread thread_;
    std::atomic<bool> stop_{false};
    std::mutex mutex_;
    net::TcpStream* current_ = nullptr;
};

}  // namespace sb::pc
