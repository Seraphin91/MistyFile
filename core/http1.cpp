#include "http1.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <utility>
#include <vector>

#include "i18n.hpp"

namespace sb::http {
namespace {

constexpr size_t kBuffer = 64 * 1024;           // morceaux lus et envoyés
constexpr size_t kMaxLine = 8 * 1024;           // une ligne d'en-tête
constexpr size_t kMaxHeaderBytes = 64 * 1024;   // tous les en-têtes d'une réponse
constexpr size_t kMaxHeaders = 200;

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string trim(const std::string& s) {
    size_t a = 0;
    size_t b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t')) --b;
    return s.substr(a, b - a);
}

bool startsWithNoCase(const std::string& s, const std::string& prefix) {
    return s.size() >= prefix.size() && lower(s.substr(0, prefix.size())) == prefix;
}

// Caractères permis dans un nom d'en-tête ou une méthode (RFC 9110, « token »).
bool tokenChar(unsigned char c) {
    if (std::isalnum(c)) return true;
    return c != 0 && std::strchr("!#$%&'*+-.^_`|~", c) != nullptr;
}

bool validToken(const std::string& s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return tokenChar(static_cast<unsigned char>(c)); });
}

// Pas de retour à la ligne dans une valeur : un en-tête ne peut pas en glisser un autre.
bool validValue(const std::string& s) {
    return std::none_of(s.begin(), s.end(), [](char c) { return c == '\r' || c == '\n' || c == '\0'; });
}

bool allDigits(const std::string& s) {
    return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

// Nom d'hôte (lettres, chiffres, tirets, points) ou adresse IPv4.
bool validHost(const std::string& h) {
    if (h.empty() || h.size() > 253 || h.front() == '.' || h.front() == '-' || h.back() == '.' ||
        h.find("..") != std::string::npos)
        return false;
    return std::all_of(h.begin(), h.end(), [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '.';
    });
}

// Ces en-têtes sont écrits par le client lui-même.
bool reservedHeader(const std::string& lowerName) {
    return lowerName == "host" || lowerName == "content-length" || lowerName == "transfer-encoding" ||
           lowerName == "connection" || lowerName == "user-agent";
}

std::string unreadable() { return tr("Unreadable answer from Google"); }
std::string interrupted() { return tr("Connection to Google interrupted"); }

// "HTTP/1.1 200 OK" -> 200.
bool parseStatus(const std::string& line, int& status) {
    if (line.size() < 12 || line.compare(0, 7, "HTTP/1.") != 0 || !std::isdigit(static_cast<unsigned char>(line[7])) ||
        line[8] != ' ')
        return false;
    const std::string code = line.substr(9, 3);
    if (!allDigits(code) || (line.size() > 12 && line[12] != ' ')) return false;
    status = std::stoi(code);
    return status >= 100 && status <= 599;
}

bool parseLength(const std::string& text, uint64_t& out) {
    if (!allDigits(text) || text.size() > 15) return false;  // 15 chiffres : bien au-delà de tout fichier réel
    out = std::stoull(text);
    return true;
}

bool resolveLocation(const Url& base, const std::string& location, Url& out) {
    if (startsWithNoCase(location, "https://")) return parseHttpsUrl(location, out);
    if (location.compare(0, 2, "//") == 0) return parseHttpsUrl("https:" + location, out);
    if (!location.empty() && location[0] == '/') {
        std::string url = "https://" + base.host;
        if (base.port != 443) url += ':' + std::to_string(base.port);
        return parseHttpsUrl(url + location, out);
    }
    return false;  // http:// ou chemin relatif : refusé
}

// Lecture tamponnée de la réponse.
class Reader {
public:
    explicit Reader(Connection& c) : c_(c), buf_(kBuffer) {}

    // Une ligne, sans la fin de ligne. false : erreur (err rempli).
    bool line(std::string& out, size_t max, std::string& err) {
        out.clear();
        for (;;) {
            if (pos_ == len_ && !fill(err)) {
                if (eof_) err = interrupted();
                return false;
            }
            const char* begin = buf_.data() + pos_;
            const auto* nl = static_cast<const char*>(std::memchr(begin, '\n', len_ - pos_));
            const size_t take = nl ? static_cast<size_t>(nl - begin) : len_ - pos_;
            if (out.size() + take > max) {
                err = unreadable();
                return false;
            }
            out.append(begin, take);
            pos_ += take;
            if (nl) {
                ++pos_;
                if (!out.empty() && out.back() == '\r') out.pop_back();
                return true;
            }
        }
    }

    // Jusqu'à max octets. 0 : le serveur a fermé ; -1 : erreur (err rempli).
    long long some(const char*& data, size_t max, std::string& err) {
        if (pos_ == len_ && !fill(err)) return eof_ ? 0 : -1;
        const size_t n = std::min(max, len_ - pos_);
        data = buf_.data() + pos_;
        pos_ += n;
        return static_cast<long long>(n);
    }

    // Exactement n octets, passés à deliver.
    template <typename Deliver>
    bool exact(uint64_t n, const Deliver& deliver, std::string& err) {
        while (n > 0) {
            const char* data = nullptr;
            const long long got = some(data, static_cast<size_t>(std::min<uint64_t>(n, kBuffer)), err);
            if (got < 0) return false;
            if (got == 0) {
                err = interrupted();
                return false;
            }
            if (!deliver(data, static_cast<size_t>(got))) return false;
            n -= static_cast<uint64_t>(got);
        }
        return true;
    }

private:
    bool fill(std::string& err) {
        pos_ = len_ = 0;
        const long long n = c_.read(buf_.data(), buf_.size(), err);
        if (n < 0) return false;
        if (n == 0) {
            eof_ = true;
            return false;
        }
        len_ = static_cast<size_t>(std::min<long long>(n, static_cast<long long>(buf_.size())));
        return true;
    }

    Connection& c_;
    std::vector<char> buf_;
    size_t pos_ = 0;
    size_t len_ = 0;
    bool eof_ = false;
};

}  // namespace

bool parseHttpsUrl(const std::string& url, Url& out) {
    static const std::string scheme = "https://";
    if (url.size() <= scheme.size() || !startsWithNoCase(url, scheme)) return false;
    for (char c : url) {
        const auto u = static_cast<unsigned char>(c);
        if (u <= 0x20 || u >= 0x7F) return false;  // les adresses sont déjà encodées (urlEncode)
    }
    const size_t start = scheme.size();
    const size_t end = url.find_first_of("/?#", start);
    const std::string authority = url.substr(start, end == std::string::npos ? std::string::npos : end - start);
    if (authority.find('@') != std::string::npos) return false;

    std::string host = authority;
    uint16_t port = 443;
    const size_t colon = authority.rfind(':');
    if (colon != std::string::npos) {
        host = authority.substr(0, colon);
        const std::string p = authority.substr(colon + 1);
        if (!allDigits(p) || p.size() > 5) return false;
        const unsigned long v = std::stoul(p);
        if (v == 0 || v > 65535) return false;
        port = static_cast<uint16_t>(v);
    }
    host = lower(host);
    if (!validHost(host)) return false;

    std::string target = end == std::string::npos ? std::string("/") : url.substr(end);
    const size_t hash = target.find('#');
    if (hash != std::string::npos) target.resize(hash);
    if (target.empty() || target[0] != '/') target.insert(0, "/");
    out.host = std::move(host);
    out.port = port;
    out.target = std::move(target);
    return true;
}

Http1Client::Http1Client(std::string userAgent, Connector connect)
    : userAgent_(std::move(userAgent)), connect_(std::move(connect)) {}

bool Http1Client::send(const Request& req, Response& resp, std::string& err, const Sink& sink, const Progress& upload) {
    resp = Response();
    Url url;
    if (!parseHttpsUrl(req.url, url)) {
        err = tr("Invalid address (HTTPS only)");
        return false;
    }
    if (!validToken(req.method)) {
        err = tr("Invalid request");
        return false;
    }
    std::vector<std::pair<std::string, std::string>> headers;
    headers.reserve(req.headers.size());
    for (const auto& [name, value] : req.headers) {
        if (!validToken(name) || !validValue(value) || reservedHeader(lower(name))) {
            err = tr("Invalid request");
            return false;
        }
        headers.emplace_back(name, value);
    }

    for (int hop = 0;; ++hop) {
        if (!exchange(req, url, headers, resp, err, sink, upload)) return false;
        const bool redirect = resp.status == 301 || resp.status == 302 || resp.status == 303 || resp.status == 307 ||
                              resp.status == 308;
        if (req.method != "GET" || !redirect) return true;
        const std::string location = resp.header("location");
        if (location.empty()) return true;
        if (hop >= kMaxRedirects) {
            err = tr("Too many redirections");
            return false;
        }
        Url next;
        if (!resolveLocation(url, location, next)) {
            err = tr("Invalid address (HTTPS only)");
            return false;
        }
        // L'autorisation ne part jamais vers un autre hôte.
        if (next.host != url.host || next.port != url.port) {
            headers.erase(std::remove_if(headers.begin(), headers.end(),
                                         [](const auto& h) { return lower(h.first) == "authorization"; }),
                          headers.end());
        }
        url = std::move(next);
        resp = Response();
    }
}

bool Http1Client::exchange(const Request& req, const Url& url,
                           const std::vector<std::pair<std::string, std::string>>& headers, Response& resp,
                           std::string& err, const Sink& sink, const Progress& upload) {
    std::unique_ptr<Connection> conn = connect_(url.host, url.port, err);
    if (!conn) return false;

    // Requête : en-têtes, puis le corps par morceaux (le début part avec les en-têtes).
    const bool streamed = static_cast<bool>(req.bodyReader);
    const uint64_t length = streamed ? req.bodySize : req.body.size();
    std::string head;
    head.reserve(512);
    head += req.method + ' ' + url.target + " HTTP/1.1\r\nHost: " + url.host;
    if (url.port != 443) head += ':' + std::to_string(url.port);
    head += "\r\nUser-Agent: " + userAgent_ + "\r\nAccept-Encoding: identity\r\nConnection: close\r\n";
    if (length > 0 || (req.method != "GET" && req.method != "HEAD"))
        head += "Content-Length: " + std::to_string(length) + "\r\n";
    for (const auto& [name, value] : headers) head += name + ": " + value + "\r\n";
    head += "\r\n";

    std::vector<char> out(std::max(kBuffer, head.size()));
    std::memcpy(out.data(), head.data(), head.size());
    size_t fill = head.size();
    uint64_t queued = 0;  // octets du corps déjà placés dans le tampon
    for (;;) {
        const auto want = static_cast<size_t>(std::min<uint64_t>(out.size() - fill, length - queued));
        if (want > 0) {
            if (streamed) {
                const long long got = req.bodyReader(out.data() + fill, want);
                if (got <= 0 || static_cast<uint64_t>(got) > want) {
                    err = tr("Unable to read the file to send");
                    return false;
                }
                fill += static_cast<size_t>(got);
                queued += static_cast<uint64_t>(got);
            } else {
                std::memcpy(out.data() + fill, req.body.data() + queued, want);
                fill += want;
                queued += want;
            }
        }
        if (fill > 0 && (fill == out.size() || queued == length)) {
            if (!conn->write(out.data(), fill, err)) return false;
            fill = 0;
            if (upload && length > 0) upload(queued, length);
        }
        if (queued == length && fill == 0) break;
    }

    // Statut et en-têtes ; les réponses intermédiaires (1xx) sont sautées.
    Reader reader(*conn);
    std::string line;
    for (;;) {
        if (!reader.line(line, kMaxLine, err)) return false;
        int status = 0;
        if (!parseStatus(line, status) || status == 101) {
            err = unreadable();
            return false;
        }
        resp.headers.clear();
        size_t total = 0;
        for (;;) {
            if (!reader.line(line, kMaxLine, err)) return false;
            if (line.empty()) break;
            total += line.size();
            if (total > kMaxHeaderBytes || resp.headers.size() >= kMaxHeaders) {
                err = unreadable();
                return false;
            }
            if (line[0] == ' ' || line[0] == '\t') {  // suite de la ligne précédente (ancienne forme)
                if (resp.headers.empty()) {
                    err = unreadable();
                    return false;
                }
                resp.headers.back().second += ' ' + trim(line);
                continue;
            }
            const size_t colon = line.find(':');
            std::string name = colon == std::string::npos ? std::string() : lower(line.substr(0, colon));
            if (!validToken(name)) {
                err = unreadable();
                return false;
            }
            resp.headers.emplace_back(std::move(name), trim(line.substr(colon + 1)));
        }
        if (status >= 200) {
            resp.status = status;
            break;
        }
    }

    // Corps : vers le Sink pour une réponse réussie, sinon en mémoire (taille limitée).
    const bool toSink = sink && resp.ok();
    auto deliver = [&](const char* data, size_t n) -> bool {
        if (toSink) {
            if (!sink(data, n)) {
                err = tr("Transfer cancelled");
                return false;
            }
            return true;
        }
        if (resp.body.size() + n > kMaxMemoryBody) {
            err = tr("Answer from Google too large");
            return false;
        }
        resp.body.append(data, n);
        return true;
    };
    if (req.method == "HEAD" || resp.status == 204 || resp.status == 304) return true;
    const std::string coding = lower(resp.header("content-encoding"));
    if (!coding.empty() && coding != "identity") {
        err = unreadable();
        return false;
    }

    const std::string te = lower(resp.header("transfer-encoding"));
    if (!te.empty()) {
        if (te != "chunked") {
            err = unreadable();
            return false;
        }
        for (;;) {
            if (!reader.line(line, 1024, err)) return false;
            const std::string hex = trim(line.substr(0, line.find(';')));
            if (hex.empty() || hex.size() > 15 ||
                !std::all_of(hex.begin(), hex.end(), [](char c) { return std::isxdigit(static_cast<unsigned char>(c)); })) {
                err = unreadable();
                return false;
            }
            const uint64_t size = std::stoull(hex, nullptr, 16);
            if (size == 0) break;
            if (!reader.exact(size, deliver, err)) return false;
            if (!reader.line(line, 2, err)) return false;
            if (!line.empty()) {
                err = unreadable();
                return false;
            }
        }
        size_t trailers = 0;  // en-têtes de fin, ignorés
        for (;;) {
            if (!reader.line(line, kMaxLine, err)) return false;
            if (line.empty()) return true;
            trailers += line.size();
            if (trailers > kMaxHeaderBytes) {
                err = unreadable();
                return false;
            }
        }
    }

    bool haveLength = false;
    uint64_t bodyLength = 0;
    for (const auto& [name, value] : resp.headers) {
        if (name != "content-length") continue;
        uint64_t v = 0;
        if (!parseLength(value, v) || (haveLength && v != bodyLength)) {
            err = unreadable();
            return false;
        }
        haveLength = true;
        bodyLength = v;
    }
    if (haveLength) {
        if (!toSink && bodyLength > kMaxMemoryBody) {
            err = tr("Answer from Google too large");
            return false;
        }
        return reader.exact(bodyLength, deliver, err);
    }
    // Ni longueur ni morceaux : le corps s'arrête à la fermeture.
    for (;;) {
        const char* data = nullptr;
        const long long got = reader.some(data, kBuffer, err);
        if (got < 0) return false;
        if (got == 0) return true;
        if (!deliver(data, static_cast<size_t>(got))) return false;
    }
}

}  // namespace sb::http
