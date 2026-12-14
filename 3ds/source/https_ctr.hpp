#pragma once

// Connexion HTTPS vers Google pour le mode Google Drive. La 3DS ne sait faire que d'anciennes
// versions du chiffrement, et ses certificats datent de 2011 : l'app apporte les siens, avec
// mbedTLS. TLS 1.2, certificat vérifié (autorité, nom et dates), sinon pas de connexion.

#include <cstdint>
#include <memory>
#include <string>

#include "http1.hpp"

namespace ctr {

// À donner à http::Http1Client. nullptr : err dit pourquoi.
std::unique_ptr<sb::http::Connection> tlsConnect(const std::string& host, uint16_t port, std::string& err);
void tlsExit();

}  // namespace ctr
