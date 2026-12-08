#pragma once

// Requêtes HTTPS, pour Google (connexion et Drive). Seul le transport change selon
// l'appareil : WinHTTP sur le PC, libcurl sur la Switch, un faux Google dans les tests.
// Seules les adresses https:// sont acceptées, certificats vérifiés.

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "tree.hpp"

namespace sb::http {

// Corps de réponse gardé en mémoire au plus (au-delà : erreur). Les gros fichiers passent par un Sink.
constexpr size_t kMaxMemoryBody = 8u * 1024 * 1024;

struct Request {
    std::string method = "GET";
    std::string url;  // https://...
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
    // Gros corps lu par morceaux, à la place de body : renvoie le nombre d'octets lus
    // (jusqu'à len), -1 en cas d'erreur. bodySize octets au total.
    std::function<long long(void* buf, size_t len)> bodyReader;
    uint64_t bodySize = 0;
};

struct Response {
    int status = 0;
    std::string body;
    std::vector<std::pair<std::string, std::string>> headers;  // noms en minuscules
    std::string header(const std::string& lowerName) const;
    bool ok() const { return status >= 200 && status < 300; }
};

// Reçoit le corps d'une réponse réussie (2xx) par morceaux, au lieu de Response::body.
// Renvoie false pour tout arrêter.
using Sink = std::function<bool(const void* data, size_t len)>;

class Client {
public:
    virtual ~Client() = default;
    // false : pas de réponse (pas d'Internet, certificat refusé, envoi interrompu...), err dit
    // pourquoi. Une réponse d'erreur du serveur (4xx, 5xx) renvoie true : voir resp.status.
    // upload : avancement de l'envoi du corps.
    virtual bool send(const Request& req, Response& resp, std::string& err, const Sink& sink = nullptr,
                      const Progress& upload = nullptr) = 0;
};

// Encodage d'un paramètre d'adresse ou de formulaire (RFC 3986).
std::string urlEncode(const std::string& text);
// "a=1&b=2" (valeurs encodées).
std::string form(const std::vector<std::pair<std::string, std::string>>& fields);

}  // namespace sb::http
