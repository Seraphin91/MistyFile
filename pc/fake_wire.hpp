#pragma once

// Tests du client HTTP/1.1 de la Switch (core/http1.hpp) sur le PC, sans réseau :
// - WireServer : une connexion en mémoire qui relit la requête comme un serveur, la passe
//   à un http::Client (le faux Google) et renvoie la réponse en HTTP/1.1, tantôt avec une
//   longueur, tantôt par morceaux, tantôt jusqu'à la fermeture, lue par petits bouts ;
// - Scripted : rejoue des réponses écrites à la main (cas limites, réponses piégées).

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "http.hpp"
#include "http1.hpp"

namespace sb::pc::testing {

namespace wire {

inline std::string lowerCopy(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Petit générateur déterministe (tailles des morceaux).
struct Rand {
    uint32_t s;
    uint32_t next() {
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        return s;
    }
};

// Relit les octets d'une réponse par bouts de 1 à maxPiece octets.
class Replay : public http::Connection {
public:
    Replay(std::string bytes, uint32_t seed, size_t maxPiece, bool failAtEnd)
        : out_(std::move(bytes)), rand_{seed ? seed : 1}, maxPiece_(maxPiece), failAtEnd_(failAtEnd) {}

    long long read(void* buf, size_t len, std::string& err) override {
        if (pos_ == out_.size()) {
            if (failAtEnd_) {
                err = "Connection lost";
                return -1;
            }
            return 0;
        }
        size_t n = std::min(len, out_.size() - pos_);
        n = std::min<size_t>(n, 1 + rand_.next() % maxPiece_);
        std::memcpy(buf, out_.data() + pos_, n);
        pos_ += n;
        return static_cast<long long>(n);
    }

protected:
    std::string out_;
    size_t pos_ = 0;
    Rand rand_;
    size_t maxPiece_;
    bool failAtEnd_;
};

}  // namespace wire

// Serveur HTTP/1.1 en mémoire devant un http::Client.
class WireServer {
public:
    explicit WireServer(http::Client& target, uint32_t seed = 7) : target_(target), rand_{seed} {}

    http::Connector connector() {
        return [this](const std::string& host, uint16_t port, std::string&) -> std::unique_ptr<http::Connection> {
            std::lock_guard<std::mutex> lock(m_);
            connections++;
            return std::make_unique<Conn>(*this, host, port, rand_.next());
        };
    }

    std::mutex m_;
    int connections = 0;
    int malformed = 0;      // requêtes mal écrites par le client (doit rester 0)
    std::string lastHead;   // en-têtes bruts de la dernière requête
    size_t maxPiece = 1500; // taille maximale d'un bout lu

private:
    class Conn : public wire::Replay {
    public:
        Conn(WireServer& s, std::string host, uint16_t port, uint32_t seed)
            : Replay("", seed, s.maxPiece, false), s_(s), host_(std::move(host)), port_(port) {}

        bool write(const void* data, size_t len, std::string& err) override {
            if (answered_) {
                err = "Connection lost";
                return false;
            }
            in_.append(static_cast<const char*>(data), len);
            answer();
            return true;
        }

        long long read(void* buf, size_t len, std::string& err) override {
            if (!answered_ || dropped_) {
                err = "Connection lost";
                return -1;
            }
            return Replay::read(buf, len, err);
        }

    private:
        void bad() {
            std::lock_guard<std::mutex> lock(s_.m_);
            s_.malformed++;
        }

        // Dès que la requête est complète : réponse du faux Google, écrite en HTTP/1.1.
        void answer() {
            const size_t end = in_.find("\r\n\r\n");
            if (end == std::string::npos) return;
            const std::string head = in_.substr(0, end + 2);
            http::Request req;
            size_t lineEnd = head.find("\r\n");
            const std::string first = head.substr(0, lineEnd);
            const size_t sp1 = first.find(' ');
            const size_t sp2 = first.rfind(' ');
            if (sp1 == std::string::npos || sp2 <= sp1 || first.substr(sp2) != " HTTP/1.1") {
                bad();
                return;
            }
            req.method = first.substr(0, sp1);
            const std::string target = first.substr(sp1 + 1, sp2 - sp1 - 1);
            std::string hostHeader, connection;
            uint64_t length = 0;
            bool haveLength = false;
            size_t pos = lineEnd + 2;
            while (pos < head.size()) {
                lineEnd = head.find("\r\n", pos);
                const std::string line = head.substr(pos, lineEnd - pos);
                pos = lineEnd + 2;
                const size_t colon = line.find(':');
                if (colon == std::string::npos || line.find('\r') != std::string::npos) {
                    bad();
                    return;
                }
                const std::string name = line.substr(0, colon);
                const std::string value = line.substr(colon + 2);
                const std::string lname = wire::lowerCopy(name);
                if (lname == "host") {
                    hostHeader = value;
                } else if (lname == "connection") {
                    connection = value;
                } else if (lname == "content-length") {
                    haveLength = true;
                    length = std::stoull(value);
                } else if (lname != "user-agent" && lname != "accept-encoding") {
                    req.headers.emplace_back(name, value);
                }
            }
            if (in_.size() < end + 4 + length) return;  // corps pas encore complet
            if (in_.size() > end + 4 + length || connection != "close") {
                bad();
                return;
            }
            const std::string expectedHost = host_ + (port_ == 443 ? "" : ":" + std::to_string(port_));
            if (hostHeader != expectedHost || (!haveLength && req.method != "GET")) bad();
            req.body = in_.substr(end + 4);
            req.url = "https://" + hostHeader + target;
            {
                std::lock_guard<std::mutex> lock(s_.m_);
                s_.lastHead = head;
            }

            http::Response resp;
            std::string err;
            std::string streamed;
            const bool ok = s_.target_.send(req, resp, err, [&](const void* d, size_t n) {
                streamed.append(static_cast<const char*>(d), n);
                return true;
            });
            answered_ = true;
            if (!ok && resp.status == 0) {  // pas de réponse : connexion coupée
                dropped_ = true;
                return;
            }
            std::string body = streamed.empty() ? resp.body : streamed;
            unsigned mode = 0;
            {
                std::lock_guard<std::mutex> lock(s_.m_);
                mode = s_.rand_.next() % 4;
            }
            std::string out;
            if (mode == 3) out += "HTTP/1.1 100 Continue\r\nX-Test: 1\r\n\r\n";
            out += "HTTP/1.1 " + std::to_string(resp.status) + " Test\r\n";
            for (const auto& [n, v] : resp.headers) {
                if (n == "content-length" || n == "transfer-encoding") continue;
                out += n + ": " + v + "\r\n";
            }
            if (!ok) {  // coupée au milieu du corps : la longueur annoncée n'arrive jamais
                out += "Content-Length: " + std::to_string(body.size() + 1000) + "\r\n\r\n" + body;
                out_ = out;
                return;
            }
            if (mode == 1) {
                out += "Transfer-Encoding: chunked\r\n\r\n";
                size_t at = 0;
                bool first = true;
                while (at < body.size()) {
                    size_t n;
                    {
                        std::lock_guard<std::mutex> lock(s_.m_);
                        n = std::min<size_t>(body.size() - at, 1 + s_.rand_.next() % 70000);
                    }
                    char hex[32];
                    std::snprintf(hex, sizeof(hex), "%zx", n);
                    out += std::string(hex) + (first ? ";ext=1" : "") + "\r\n" + body.substr(at, n) + "\r\n";
                    first = false;
                    at += n;
                }
                out += "0\r\nX-Trailer: fin\r\n\r\n";
            } else if (mode == 2) {
                out += "\r\n" + body;  // jusqu'à la fermeture
            } else {
                out += "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
            }
            out_ = out;
        }

        WireServer& s_;
        std::string host_;
        uint16_t port_;
        std::string in_;
        bool answered_ = false;
        bool dropped_ = false;
    };

    http::Client& target_;
    wire::Rand rand_;
};

// Réponses écrites à la main, une par connexion ouverte (la dernière est répétée).
class Scripted {
public:
    explicit Scripted(std::vector<std::string> responses, size_t maxPiece = 1)
        : responses_(std::move(responses)), maxPiece_(maxPiece) {}

    http::Connector connector() {
        return [this](const std::string& host, uint16_t port, std::string& err) -> std::unique_ptr<http::Connection> {
            if (refuse) {
                err = "No Internet connection";
                return nullptr;
            }
            targets.push_back(host + ":" + std::to_string(port));
            requests.emplace_back();
            const std::string& r = responses_[std::min(index_++, responses_.size() - 1)];
            return std::make_unique<Conn>(r, maxPiece_, requests.back(), failAtEnd);
        };
    }

    bool refuse = false;
    bool failAtEnd = false;
    std::vector<std::string> targets;   // "hôte:port" de chaque connexion
    std::deque<std::string> requests;  // octets envoyés sur chaque connexion (adresses stables)

private:
    class Conn : public wire::Replay {
    public:
        Conn(const std::string& bytes, size_t maxPiece, std::string& sent, bool failAtEnd)
            : Replay(bytes, 99, maxPiece, failAtEnd), sent_(sent) {}
        bool write(const void* data, size_t len, std::string&) override {
            sent_.append(static_cast<const char*>(data), len);
            return true;
        }

    private:
        std::string& sent_;
    };

    std::vector<std::string> responses_;
    size_t index_ = 0;
    size_t maxPiece_;
};

}  // namespace sb::pc::testing
