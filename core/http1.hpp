#pragma once

// HTTP/1.1 minimal, au-dessus d'une connexion déjà chiffrée : sert sur la Switch, où le
// chiffrement (TLS, certificats vérifiés par la console) est fait par le service de la console.
// Une connexion par requête (Connection: close) : simple, et rien ne reste ouvert entre deux.

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "http.hpp"

namespace sb::http {

// Connexion chiffrée vers un serveur. Les délais d'attente sont gérés ici.
class Connection {
public:
    virtual ~Connection() = default;
    // Octets reçus (au plus len) ; 0 : le serveur a fermé la connexion ; -1 : erreur (err dit pourquoi).
    virtual long long read(void* buf, size_t len, std::string& err) = 0;
    // Envoie tout ou renvoie false (err dit pourquoi).
    virtual bool write(const void* data, size_t len, std::string& err) = 0;
};

// Ouvre une connexion chiffrée vers host:port, certificat vérifié pour host. nullptr : err dit pourquoi.
using Connector = std::function<std::unique_ptr<Connection>(const std::string& host, uint16_t port, std::string& err)>;

// Adresse https:// découpée.
struct Url {
    std::string host;    // en minuscules
    uint16_t port = 443;
    std::string target;  // "/chemin?requête"
};

// "https://hôte[:port][/chemin][?requête]". Refuse les autres schémas, les identifiants
// (user@hôte), les espaces et caractères de contrôle, les hôtes invalides.
bool parseHttpsUrl(const std::string& url, Url& out);

class Http1Client : public Client {
public:
    // Redirections suivies au plus (lectures uniquement).
    static constexpr int kMaxRedirects = 5;

    Http1Client(std::string userAgent, Connector connect);

    // Comme WinHTTP sur le PC : les lectures (GET) suivent les redirections https, sans
    // transmettre l'autorisation à un autre hôte ; les envois ne sont jamais redirigés (le 308
    // de Google « morceau reçu » revient tel quel, le corps ne part jamais ailleurs).
    bool send(const Request& req, Response& resp, std::string& err, const Sink& sink = nullptr,
              const Progress& upload = nullptr) override;

private:
    bool exchange(const Request& req, const Url& url,
                  const std::vector<std::pair<std::string, std::string>>& headers, Response& resp,
                  std::string& err, const Sink& sink, const Progress& upload);

    std::string userAgent_;
    Connector connect_;
};

}  // namespace sb::http
