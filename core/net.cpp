#include "net.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <thread>

#include "crypto.hpp"
#include "i18n.hpp"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using sock_t = SOCKET;
static const sock_t kInvalidSock = INVALID_SOCKET;
static int closeSock(sock_t s) { return closesocket(s); }
static int lastNetError() { return WSAGetLastError(); }
static bool interrupted() { return false; }
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <cerrno>
using sock_t = int;
static const sock_t kInvalidSock = -1;
static int closeSock(sock_t s) { return close(s); }
static int lastNetError() { return errno; }
static bool interrupted() { return errno == EINTR; }
#endif

#ifdef __3DS__
// libctru : numéro d'erreur du service réseau de la console (-26...) -> -errno.
extern "C" int _net_convert_error(int code);
#endif

namespace sb::net {
namespace {

#ifdef __3DS__
constexpr int kTcpTimeoutMs = 20000;  // pendant une copie, le menu HOME et l'extinction attendent
std::atomic<bool> g_cancelWaits{false};
#else
constexpr int kTcpTimeoutMs = 120000;
#endif
// Messages chiffrés d'au plus 128 Ko : peu d'appels système et peu d'en-têtes.
constexpr size_t kBufferSize = 128 * 1024;
#ifdef __3DS__
constexpr int kSocketBuffer = 64 * 1024;  // la console a 1 Mo pour toutes ses sockets
constexpr int kSliceMs = 50;
#else
constexpr int kSocketBuffer = 1024 * 1024;
#endif

sock_t toSock(intptr_t fd) { return static_cast<sock_t>(fd); }
intptr_t fromSock(sock_t s) { return s == kInvalidSock ? -1 : static_cast<intptr_t>(s); }

std::string errText(const std::string& what) {
    return trf("{0} (error {1})", what, lastNetError());
}

void setRecvTimeout(sock_t s, int ms) {
#ifdef _WIN32
    const DWORD value = static_cast<DWORD>(ms);
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&value), sizeof(value));
#elif defined(__3DS__)
    (void)s;  // option absente : on attend les données avant chaque lecture (voir waitForData)
    (void)ms;
#else
    timeval value{};
    value.tv_sec = ms / 1000;
    value.tv_usec = (ms % 1000) * 1000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &value, sizeof(value));
#endif
}

void setupStreamSocket(sock_t s) {
    setRecvTimeout(s, kTcpTimeoutMs);
    int yes = 1;
    // Les messages sont regroupés par nos tampons : on les envoie sans attendre.
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&yes), sizeof(yes));
    // Grands tampons système : le débit ne s'effondre pas quand le Wi-Fi a de la latence.
    const int size = kSocketBuffer;
    setsockopt(s, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&size), sizeof(size));
#ifndef _WIN32
    // (Windows ajuste lui-même la réception ; la fixer désactiverait cet ajustement.)
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&size), sizeof(size));
#endif
}

// Attend qu'une socket soit lisible. timeoutMs < 0 : sans limite.
// Renvoie 1 si lisible, 0 si le délai est écoulé, -1 en cas d'erreur.
int waitSocket(sock_t s, int timeoutMs) {
#ifdef _WIN32
    fd_set set;
    FD_ZERO(&set);
    FD_SET(s, &set);
    timeval tv{};
    tv.tv_sec = timeoutMs / 1000;
    tv.tv_usec = (timeoutMs % 1000) * 1000;
    const int rc = ::select(0, &set, nullptr, nullptr, timeoutMs < 0 ? nullptr : &tv);
    return rc < 0 ? -1 : (rc > 0 ? 1 : 0);
#elif defined(__3DS__)
    // Par petites tranches : un appel réseau en cours fait attendre ceux des autres fils, et poll()
    // peut attendre tout son délai alors que la socket est prête.
    const auto start = std::chrono::steady_clock::now();
    while (true) {
        if (g_cancelWaits) return -1;
        pollfd p{};
        p.fd = s;
        p.events = POLLIN;
        const int rc = ::poll(&p, 1, timeoutMs < 0 ? kSliceMs : std::min(timeoutMs, kSliceMs));
        if (rc > 0) return 1;
        if (rc < 0 && errno != EINTR) return -1;
        if (timeoutMs >= 0 && std::chrono::steady_clock::now() - start >= std::chrono::milliseconds(timeoutMs)) return 0;
    }
#else
    pollfd p{};
    p.fd = s;
    p.events = POLLIN;
    int rc;
    do {
        rc = ::poll(&p, 1, timeoutMs);
    } while (rc < 0 && errno == EINTR);
    return rc < 0 ? -1 : (rc > 0 ? 1 : 0);
#endif
}

// 3DS : pas de délai de lecture sur une socket, on attend donc les données avant de lire.
bool waitForData(sock_t s, int timeoutMs) {
#ifdef __3DS__
    return waitSocket(s, timeoutMs) == 1;
#else
    (void)s;
    (void)timeoutMs;
    return true;  // setRecvTimeout
#endif
}

bool makeAddr(const std::string& ip, uint16_t port, sockaddr_in& addr) {
    std::memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    return inet_pton(AF_INET, ip.c_str(), &addr.sin_addr) == 1;
}

std::string addrToString(const sockaddr_in& addr) {
    char buf[64] = {};
    if (!inet_ntop(AF_INET, &addr.sin_addr, buf, sizeof(buf))) return "?";
    return buf;
}

// connect() avec délai : socket non bloquante le temps de la connexion.
bool connectWithTimeout(sock_t s, const sockaddr_in& addr, int timeoutMs) {
    const sockaddr* sa = reinterpret_cast<const sockaddr*>(&addr);
#ifdef _WIN32
    u_long on = 1;
    if (ioctlsocket(s, FIONBIO, &on) != 0) return ::connect(s, sa, sizeof(addr)) == 0;
    bool ok = ::connect(s, sa, sizeof(addr)) == 0;
    if (!ok && WSAGetLastError() == WSAEWOULDBLOCK) {
        fd_set writable;
        fd_set failed;
        FD_ZERO(&writable);
        FD_ZERO(&failed);
        FD_SET(s, &writable);
        FD_SET(s, &failed);
        timeval tv{};
        tv.tv_sec = timeoutMs / 1000;
        tv.tv_usec = (timeoutMs % 1000) * 1000;
        int error = WSAETIMEDOUT;
        if (::select(0, nullptr, &writable, &failed, &tv) > 0) {
            int len = sizeof(error);
            if (getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &len) != 0) error = WSAGetLastError();
            ok = error == 0 && FD_ISSET(s, &writable);
        }
        WSASetLastError(error);  // pour le message
    }
    const int error = WSAGetLastError();
    u_long off = 0;
    ioctlsocket(s, FIONBIO, &off);
    WSASetLastError(error);
    return ok;
#else
    const int flags = fcntl(s, F_GETFL, 0);
    if (flags < 0 || fcntl(s, F_SETFL, flags | O_NONBLOCK) < 0) return ::connect(s, sa, sizeof(addr)) == 0;
#ifdef __3DS__
    int error = 0;
    const bool ok = connectWithin(s, sa, sizeof(addr), timeoutMs, error);
#else
    bool ok = ::connect(s, sa, sizeof(addr)) == 0;
    if (!ok && (errno == EINPROGRESS || errno == EAGAIN || errno == EALREADY)) {
        pollfd p{};
        p.fd = s;
        p.events = POLLOUT;
        int rc;
        do {
            rc = ::poll(&p, 1, timeoutMs);
        } while (rc < 0 && errno == EINTR);
        if (rc > 0 && (p.revents & POLLOUT)) {
            int soErr = 0;
            socklen_t len = sizeof(soErr);
            ok = getsockopt(s, SOL_SOCKET, SO_ERROR, &soErr, &len) == 0 && soErr == 0;
        }
    }
#endif
    fcntl(s, F_SETFL, flags);
#ifdef __3DS__
    if (!ok) errno = error;  // pour le message
#endif
    return ok;
#endif
}

ConnectFail failOf(int error) {
#ifdef _WIN32
    switch (error) {
        case WSAETIMEDOUT: return ConnectFail::Timeout;
        case WSAECONNREFUSED: return ConnectFail::Refused;
        case WSAEHOSTUNREACH:
        case WSAENETUNREACH: return ConnectFail::Unreachable;
        default: return ConnectFail::Other;
    }
#elif defined(__3DS__)
    switch (error) {
        case ETIMEDOUT: return ConnectFail::Timeout;
        case ECONNREFUSED:
        case ECONNRESET: return ConnectFail::Refused;
        case EHOSTUNREACH:
        case ENETUNREACH: return ConnectFail::Unreachable;
        default: return ConnectFail::Other;
    }
#else
    (void)error;
    return ConnectFail::Other;
#endif
}

}  // namespace

#ifdef __3DS__
void cancelWaits() { g_cancelWaits = true; }
bool waitsCancelled() { return g_cancelWaits; }

// Sur une vraie 3DS (pas dans les émulateurs), SO_ERROR peut encore dire « connexion en cours » une
// fois la connexion établie : il ne permet pas de conclure. Un second connect() tranche : EISCONN
// veut dire « déjà connectée ». Et il est donné avec le numéro du service de la console (-26), que
// libctru ne traduit pas.
bool connectWithin(int fd, const void* addr, size_t addrLen, int timeoutMs, int& error) {
    const auto* sa = static_cast<const sockaddr*>(addr);
    const auto size = static_cast<socklen_t>(addrLen);
    // EINVAL : réponse de certains systèmes à un connect() répété trop tôt.
    const auto pending = [](int e) {
        return e == EINPROGRESS || e == EALREADY || e == EAGAIN || e == EINTR || e == EINVAL;
    };
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    error = ECANCELED;
    if (g_cancelWaits) return false;
    if (::connect(fd, sa, size) == 0) return true;
    error = errno;
    if (error == EISCONN) return true;
    if (!pending(error) || error == EINVAL) return false;
    for (int turn = 1;; ++turn) {
        pollfd p{};
        p.fd = fd;
        p.events = POLLOUT;
        const int rc = ::poll(&p, 1, std::min(timeoutMs, kSliceMs));
        int state = 0;
        socklen_t len = sizeof(state);
        const bool known = getsockopt(fd, SOL_SOCKET, SO_ERROR, &state, &len) == 0;
        if (state < 0) state = -_net_convert_error(state);
        if (known && state == EISCONN) return true;
        if (known && state != 0 && !pending(state)) {  // refusée, injoignable...
            error = state;
            return false;
        }
        const bool writable = rc > 0 && (p.revents & POLLOUT) != 0;
        if (writable && known && state == 0 && (p.revents & (POLLERR | POLLHUP)) == 0) return true;
        if (rc > 0 || turn % 4 == 0) {  // de temps en temps même si poll() ne signale rien
            if (::connect(fd, sa, size) == 0 || errno == EISCONN) return true;
            if (!pending(errno)) {
                error = errno;
                return false;
            }
        }
        if (g_cancelWaits || std::chrono::steady_clock::now() >= end) {
            error = g_cancelWaits ? ECANCELED : ETIMEDOUT;
            return false;
        }
        if (rc != 0) std::this_thread::sleep_for(std::chrono::milliseconds(10));  // poll() n'a pas attendu
    }
}
#endif

bool isLocalAddress(const std::string& ip) {
    sockaddr_in addr;
    if (!makeAddr(ip, 0, addr)) return false;
    const uint32_t a = ntohl(addr.sin_addr.s_addr);
    const uint32_t b1 = a >> 24;
    const uint32_t b2 = (a >> 16) & 0xff;
    return b1 == 10 || b1 == 127 || (b1 == 172 && b2 >= 16 && b2 <= 31) || (b1 == 192 && b2 == 168) ||
           (b1 == 169 && b2 == 254);
}

bool init(std::string& err) {
#ifdef _WIN32
    WSADATA data;
    const int rc = WSAStartup(MAKEWORD(2, 2), &data);
    if (rc != 0) {
        err = trf("WSAStartup failed ({0})", rc);
        return false;
    }
#else
    (void)err;
#endif
    return true;
}

void cleanup() {
#ifdef _WIN32
    WSACleanup();
#endif
}

// ---------------------------------------------------------------- TcpStream

TcpStream::TcpStream(intptr_t fd, std::string peer) : fd_(fd), peer_(std::move(peer)), in_(kBufferSize) {
    out_.reserve(kBufferSize);
}

TcpStream::~TcpStream() {
    if (fd_ != -1) closeSock(toSock(fd_));
}

bool TcpStream::readRaw(void* data, size_t len) {
    char* p = static_cast<char*>(data);
    while (len > 0) {
        if (inPos_ < inLen_) {
            const size_t n = std::min(len, inLen_ - inPos_);
            std::memcpy(p, in_.data() + inPos_, n);
            inPos_ += n;
            p += n;
            len -= n;
            continue;
        }
        // Tampon vide : avant d'attendre une réponse, on envoie ce qui reste.
        if (!out_.empty() && !flush()) return false;
        if (!waitForData(toSock(fd_), kTcpTimeoutMs)) return false;
        const int n = static_cast<int>(::recv(toSock(fd_), in_.data(), static_cast<int>(in_.size()), 0));
        if (n < 0) {
            if (interrupted()) continue;
            return false;
        }
        if (n == 0) return false;  // l'autre côté a fermé
        inPos_ = 0;
        inLen_ = static_cast<size_t>(n);
    }
    return true;
}

// ---------------------------------------------------------------- Liaison chiffrée
// Message : u32 taille n | n octets chiffrés | 16 octets d'authentification.
// ChaCha20-Poly1305 (RFC 8439) : nonce = numéro du message, la taille est authentifiée aussi.
// Chaque sens a sa propre clé : un message ne peut être ni rejoué, ni renvoyé à l'expéditeur.

namespace {

constexpr size_t kTagSize = 16;
constexpr uint32_t kMaxRecord = 1u << 20;

void recordNonce(uint64_t seq, uint8_t nonce[12]) {
    std::memset(nonce, 0, 12);
    putU64LE(nonce + 4, seq);
}

}  // namespace

void TcpStream::startEncryption(const ChannelKeys& keys) {
    keys_ = keys;
    encrypted_ = true;
    sendSeq_ = recvSeq_ = 0;
    plain_.clear();
    plainPos_ = 0;
}

bool TcpStream::sendRecord(const char* data, size_t len) {
    sendFrame_.resize(4 + len + kTagSize);
    uint8_t* header = sendFrame_.data();
    header[0] = static_cast<uint8_t>(len);
    header[1] = static_cast<uint8_t>(len >> 8);
    header[2] = static_cast<uint8_t>(len >> 16);
    header[3] = static_cast<uint8_t>(len >> 24);
    uint8_t nonce[12];
    recordNonce(sendSeq_, nonce);
    crypto::aeadSeal(keys_.sendKey.data(), nonce, header, 4, reinterpret_cast<const uint8_t*>(data), len, header + 4,
                     header + 4 + len);
    ++sendSeq_;
    return sendRaw(reinterpret_cast<const char*>(sendFrame_.data()), sendFrame_.size());
}

bool TcpStream::readRecord() {
    if (broken_) return false;
    uint8_t header[4];
    if (!readRaw(header, sizeof(header))) return false;
    const uint32_t len = static_cast<uint32_t>(header[0]) | (static_cast<uint32_t>(header[1]) << 8) |
                         (static_cast<uint32_t>(header[2]) << 16) | (static_cast<uint32_t>(header[3]) << 24);
    if (len == 0 || len > kMaxRecord) {
        broken_ = true;
        return false;
    }
    recvFrame_.resize(len + kTagSize);
    if (!readRaw(recvFrame_.data(), recvFrame_.size())) return false;
    uint8_t nonce[12];
    recordNonce(recvSeq_, nonce);
    // Déchiffré sur place, puis le tampon devient celui des données lisibles (aucune copie).
    if (!crypto::aeadOpen(keys_.recvKey.data(), nonce, header, 4, recvFrame_.data(), len, recvFrame_.data() + len,
                          recvFrame_.data())) {
        broken_ = true;  // modifié, rejoué ou mauvaise clé : on ne lit plus rien
        return false;
    }
    recvFrame_.resize(len);
    plain_.swap(recvFrame_);
    plainPos_ = 0;
    ++recvSeq_;
    return true;
}

bool TcpStream::readAll(void* data, size_t len) {
    if (!encrypted_) return readRaw(data, len);
    char* p = static_cast<char*>(data);
    while (len > 0) {
        if (plainPos_ < plain_.size()) {
            const size_t n = std::min(len, plain_.size() - plainPos_);
            std::memcpy(p, plain_.data() + plainPos_, n);
            plainPos_ += n;
            p += n;
            len -= n;
            continue;
        }
        if (!out_.empty() && !flush()) return false;
        if (!readRecord()) return false;
    }
    return true;
}

bool TcpStream::sendRaw(const char* p, size_t len) {
#ifdef MSG_NOSIGNAL
    const int flags = MSG_NOSIGNAL;
#else
    const int flags = 0;
#endif
    while (len > 0) {
        const int chunk = static_cast<int>(len > (1u << 20) ? (1u << 20) : len);
        const int n = static_cast<int>(::send(toSock(fd_), p, chunk, flags));
        if (n < 0) {
            if (interrupted()) continue;
            return false;
        }
        if (n == 0) return false;
        p += n;
        len -= static_cast<size_t>(n);
    }
    return true;
}

bool TcpStream::writeAll(const void* data, size_t len) {
    const char* p = static_cast<const char*>(data);
    if (encrypted_) {
        // Découpé en messages d'au plus 64 Ko.
        while (len > 0) {
            const size_t n = std::min(len, kBufferSize - out_.size());
            out_.insert(out_.end(), p, p + n);
            p += n;
            len -= n;
            if (out_.size() >= kBufferSize && !flush()) return false;
        }
        return true;
    }
    if (out_.size() + len > kBufferSize) {
        if (!flush()) return false;
        if (len >= kBufferSize) return sendRaw(p, len);  // gros bloc : envoyé directement
    }
    out_.insert(out_.end(), p, p + len);
    return true;
}

bool TcpStream::flush() {
    if (out_.empty()) return true;
    const bool ok = encrypted_ ? sendRecord(out_.data(), out_.size()) : sendRaw(out_.data(), out_.size());
    out_.clear();
    return ok;
}

bool TcpStream::waitReadable(int timeoutMs) {
    if (encrypted_ && plainPos_ < plain_.size()) return true;
    if (inPos_ < inLen_) return true;
    if (!out_.empty() && !flush()) return true;  // la lecture suivante signalera la coupure
    return waitSocket(toSock(fd_), timeoutMs) != 0;
}

void TcpStream::abort() {
#ifdef _WIN32
    ::shutdown(toSock(fd_), SD_BOTH);
#else
    ::shutdown(toSock(fd_), SHUT_RDWR);
#endif
}

std::unique_ptr<TcpStream> TcpStream::connectTo(const std::string& ip, uint16_t port, std::string& err,
                                                int timeoutMs, ConnectFail* why) {
    if (why) *why = ConnectFail::Other;
    sockaddr_in addr;
    if (!makeAddr(ip, port, addr)) {
        err = trf("Invalid IP address: {0}", ip);
        return nullptr;
    }
    const sock_t s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == kInvalidSock) {
        err = errText(tr("Unable to create the socket"));
        return nullptr;
    }
    if (!connectWithTimeout(s, addr, timeoutMs)) {
        if (why) *why = failOf(lastNetError());
        err = errText(trf("Unable to connect to {0}", ip));
        closeSock(s);
        return nullptr;
    }
    if (why) *why = ConnectFail::None;
    setupStreamSocket(s);
    return std::unique_ptr<TcpStream>(new TcpStream(fromSock(s), ip));
}

// ---------------------------------------------------------------- TcpServer

TcpServer::~TcpServer() { close(); }

void TcpServer::close() {
    if (fd_ != -1) closeSock(toSock(fd_));
    fd_ = -1;
}

bool TcpServer::listen(const std::string& bindIp, uint16_t port, std::string& err) {
    sockaddr_in addr;
    if (!makeAddr(bindIp, port, addr)) {
        err = trf("Invalid listening address: {0}", bindIp);
        return false;
    }
    const sock_t s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == kInvalidSock) {
        err = errText(tr("Unable to create the socket"));
        return false;
    }
#ifdef _WIN32
    // Empêche une deuxième instance de l'app d'écouter sur le même port.
    BOOL exclusive = TRUE;
    setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof(exclusive));
#else
    int yes = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
#endif
    if (::bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        err = errText(trf("Port {0} unavailable (is the app already running?)", port));
        closeSock(s);
        return false;
    }
    if (::listen(s, 4) != 0) {
        err = errText(tr("Unable to listen"));
        closeSock(s);
        return false;
    }
    fd_ = fromSock(s);
    return true;
}

std::unique_ptr<TcpStream> TcpServer::accept(std::string& err, int timeoutMs) {
    err.clear();
    if (fd_ == -1) {
        err = tr("Server closed");
        return nullptr;
    }
    if (timeoutMs >= 0) {
        const int rc = waitSocket(toSock(fd_), timeoutMs);
        if (rc == 0) return nullptr;
        if (rc < 0) {
            err = errText(tr("Unable to wait for connections"));
            return nullptr;
        }
    }
    sockaddr_in addr;
    std::memset(&addr, 0, sizeof(addr));
    socklen_t len = sizeof(addr);
    const sock_t c = ::accept(toSock(fd_), reinterpret_cast<sockaddr*>(&addr), &len);
    if (c == kInvalidSock) {
        err = errText(tr("Incoming connection failed"));
        return nullptr;
    }
    const std::string peer = addrToString(addr);
    if (!isLocalAddress(peer)) {
        closeSock(c);
        err = trf("Connection refused: {0} is not on the local network", peer);
        return nullptr;
    }
    setupStreamSocket(c);
    return std::unique_ptr<TcpStream>(new TcpStream(fromSock(c), peer));
}

// ---------------------------------------------------------------- Découverte

bool discoverServer(const std::vector<std::string>& targets, uint16_t port, const std::string& request,
                    const std::string& replyPrefix, int timeoutMs, std::string& ipOut,
                    std::string& nameOut, std::string& err) {
    std::vector<sockaddr_in> destinations;
    for (const auto& target : targets) {
        sockaddr_in to;
        if (makeAddr(target, port, to)) destinations.push_back(to);
    }
    if (destinations.empty()) {
        err = tr("No valid discovery address");
        return false;
    }
    const sock_t s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == kInvalidSock) {
        err = errText(tr("Unable to create the socket"));
        return false;
    }
    int yes = 1;
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&yes), sizeof(yes));

    const int attempts = 3;
    setRecvTimeout(s, timeoutMs / attempts);
    bool found = false;
    err.clear();
    for (int i = 0; i < attempts && !found; ++i) {
        bool sentOne = false;
        for (auto& to : destinations) {
            if (::sendto(s, request.data(), static_cast<int>(request.size()), 0, reinterpret_cast<sockaddr*>(&to),
                         sizeof(to)) >= 0) {
                sentOne = true;
            }
        }
        if (!sentOne) {
            err = errText(tr("Unable to send the discovery request"));
            continue;
        }
        char buf[256];
        sockaddr_in from;
        std::memset(&from, 0, sizeof(from));
        socklen_t fromLen = sizeof(from);
        if (!waitForData(s, timeoutMs / attempts)) continue;
        const int n = static_cast<int>(::recvfrom(s, buf, static_cast<int>(sizeof(buf)), 0,
                                                  reinterpret_cast<sockaddr*>(&from), &fromLen));
        if (n <= 0) continue;
        const std::string message(buf, static_cast<size_t>(n));
        if (message.compare(0, replyPrefix.size(), replyPrefix) != 0) continue;
        ipOut = addrToString(from);
        nameOut = message.substr(replyPrefix.size());
        found = true;
    }
    closeSock(s);
    if (!found && err.empty()) err = tr("No PC answered");
    return found;
}

bool runDiscoveryResponder(const std::string& bindIp, uint16_t port, const std::string& request,
                           const std::function<std::string()>& reply, const std::atomic<bool>& stop,
                           std::string& err) {
    sockaddr_in addr;
    if (!makeAddr(bindIp, port, addr)) {
        err = trf("Invalid listening address: {0}", bindIp);
        return false;
    }
    const sock_t s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == kInvalidSock) {
        err = errText(tr("Unable to create the socket"));
        return false;
    }
#ifndef _WIN32
    int yes = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
#endif
    if (::bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        err = errText(trf("Discovery port {0} unavailable", port));
        closeSock(s);
        return false;
    }
    while (!stop.load()) {
        if (waitSocket(s, 300) <= 0) continue;  // vérifie régulièrement stop
        char buf[256];
        sockaddr_in from;
        std::memset(&from, 0, sizeof(from));
        socklen_t fromLen = sizeof(from);
        const int n = static_cast<int>(::recvfrom(s, buf, static_cast<int>(sizeof(buf)), 0,
                                                  reinterpret_cast<sockaddr*>(&from), &fromLen));
        if (n <= 0) continue;
        if (std::string(buf, static_cast<size_t>(n)) != request) continue;
        if (!isLocalAddress(addrToString(from))) continue;  // jamais de réponse hors du réseau local
        const std::string answer = reply();
        ::sendto(s, answer.data(), static_cast<int>(answer.size()), 0, reinterpret_cast<sockaddr*>(&from),
                 fromLen);
    }
    closeSock(s);
    return true;
}

}  // namespace sb::net
