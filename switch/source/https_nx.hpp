#pragma once

// HTTPS sur la Switch : connexion TCP, puis chiffrement par le service TLS de la console
// (ssl). Le certificat du serveur est vérifié par la console elle-même, avec ses autorités
// de confiance, le nom de l'hôte et la date. Rien à télécharger ni à embarquer.

#include <cstdint>
#include <memory>
#include <string>

#include "http1.hpp"

namespace nx {

// Ouvre une connexion chiffrée vers host:port (pour sb::http::Http1Client). Le service TLS
// est démarré à la première connexion : rien n'est fait tant que Google Drive n'est pas utilisé.
std::unique_ptr<sb::http::Connection> tlsConnect(const std::string& host, uint16_t port, std::string& err);

// Arrête le service TLS (à la fin de l'app, avant socketExit).
void tlsExit();

}  // namespace nx
