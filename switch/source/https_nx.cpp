#include "https_nx.hpp"

#include <switch.h>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <mutex>

#include "i18n.hpp"

namespace nx {
namespace {

constexpr int kConnectMs = 15000;  // résolution comprise : comme WinHTTP sur le PC
constexpr int kReadMs = 60000;
constexpr u32 kMaxPiece = 64 * 1024;
// Certificat refusé par la console (autorité inconnue, nom ou date faux).
constexpr Result kVerifyFailed = MAKERESULT(123, 207);

std::mutex g_mutex;
bool g_ready = false;

std::string withCode(const std::string& what, Result rc) {
    char code[16];
    std::snprintf(code, sizeof(code), "0x%X", static_cast<unsigned>(rc));
    return sb::trf("{0} (error {1})", what, code);
}

std::string offline() { return sb::tr("No Internet connection (Google cannot be reached)"); }

bool start(std::string& err) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_ready) return true;
    const Result rc = sslInitialize(3);
    if (R_FAILED(rc)) {
        err = withCode(sb::tr("Secure connection service of the console unavailable"), rc);
        return false;
    }
    g_ready = true;
    return true;
}

// Connexion TCP avec délai maximal ; -1 si impossible (err rempli).
int connectTcp(const std::string& host, uint16_t port, std::string& err) {
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* list = nullptr;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &list) != 0 || !list) {
        err = offline();
        return -1;
    }
    int fd = -1;
    for (addrinfo* ai = list; ai && fd < 0; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0) continue;
        const int flags = fcntl(fd, F_GETFL, 0);
        const bool async = flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
        bool ok = connect(fd, ai->ai_addr, ai->ai_addrlen) == 0;
        if (!ok && async && (errno == EINPROGRESS || errno == EAGAIN || errno == EALREADY)) {
            pollfd p{};
            p.fd = fd;
            p.events = POLLOUT;
            int rc;
            do {
                rc = poll(&p, 1, kConnectMs);
            } while (rc < 0 && errno == EINTR);
            if (rc > 0 && (p.revents & POLLOUT)) {
                int soErr = 0;
                socklen_t len = sizeof(soErr);
                ok = getsockopt(fd, SOL_SOCKET, SO_ERROR, &soErr, &len) == 0 && soErr == 0;
            }
        }
        if (ok && async) ok = fcntl(fd, F_SETFL, flags) == 0;
        if (!ok) {
            close(fd);
            fd = -1;
            continue;
        }
        const int one = 1;
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    }
    freeaddrinfo(list);
    if (fd < 0) err = offline();
    return fd;
}

class TlsConnection : public sb::http::Connection {
public:
    explicit TlsConnection(int fd) : fd_(fd) {}

    ~TlsConnection() override {
        if (connOpen_) sslConnectionClose(&conn_);
        if (ctxOpen_) sslContextClose(&ctx_);
        if (fd_ >= 0) close(fd_);  // gardée par nous (DoNotCloseSocket)
    }

    TlsConnection(const TlsConnection&) = delete;
    TlsConnection& operator=(const TlsConnection&) = delete;

    bool handshake(const std::string& host, std::string& err) {
        // TLS 1.2 seulement : jamais d'ancienne version plus faible.
        Result rc = sslCreateContext(&ctx_, SslVersion_TlsV12);
        if (R_FAILED(rc)) return fail(sb::tr("Secure connection service of the console unavailable"), rc, err);
        ctxOpen_ = true;
        if (R_FAILED(rc = sslContextCreateConnection(&ctx_, &conn_)))
            return fail(sb::tr("Secure connection service of the console unavailable"), rc, err);
        connOpen_ = true;
        // La socket reste à nous : une seule fermeture, ici, sans ambiguïté.
        if (R_FAILED(rc = sslConnectionSetOption(&conn_, SslOptionType_DoNotCloseSocket, true)))
            return fail(sb::tr("Secure connection to Google failed"), rc, err);
        errno = 0;
        const int extra = socketSslConnectionSetSocketDescriptor(&conn_, fd_);
        if (extra == -1 && errno != ENOENT) return fail(sb::tr("Secure connection to Google failed"), 0, err);
        if (extra >= 0 && extra != fd_) close(extra);  // pas attendu avec DoNotCloseSocket
        if (R_FAILED(rc = sslConnectionSetHostName(&conn_, host.c_str(), static_cast<u32>(host.size()))))
            return fail(sb::tr("Secure connection to Google failed"), rc, err);
        // Autorité de confiance de la console, nom de l'hôte et dates du certificat.
        if (R_FAILED(rc = sslConnectionSetVerifyOption(
                         &conn_, SslVerifyOption_PeerCa | SslVerifyOption_HostName | SslVerifyOption_DateCheck)))
            return fail(sb::tr("Secure connection to Google failed"), rc, err);
        if (R_FAILED(rc = sslConnectionSetIoMode(&conn_, SslIoMode_Blocking)))
            return fail(sb::tr("Secure connection to Google failed"), rc, err);
        rc = sslConnectionDoHandshake(&conn_, nullptr, nullptr, nullptr, 0);
        if (R_FAILED(rc)) {
            if (R_VALUE(rc) == R_VALUE(kVerifyFailed)) {
                err = sb::tr("Secure connection refused: Google's certificate could not be verified (check the date and time of the console)");
                return false;
            }
            return fail(sb::tr("Secure connection to Google failed"), rc, err);
        }
        return true;
    }

    long long read(void* buf, size_t len, std::string& err) override {
        if (len == 0) return 0;
        // Rien de déjà déchiffré : on attend des données, au plus kReadMs.
        s32 pending = 0;
        if (R_FAILED(sslConnectionPending(&conn_, &pending)) || pending <= 0) {
            pollfd p{};
            p.fd = fd_;
            p.events = POLLIN;
            int rc;
            do {
                rc = poll(&p, 1, kReadMs);
            } while (rc < 0 && errno == EINTR);
            if (rc == 0) {
                err = sb::tr("Google is not answering (timeout)");
                return -1;
            }
            if (rc < 0) {
                err = sb::tr("Connection to Google interrupted");
                return -1;
            }
        }
        u32 got = 0;
        const Result rc = sslConnectionRead(&conn_, buf, static_cast<u32>(std::min<size_t>(len, kMaxPiece)), &got);
        if (R_FAILED(rc)) {
            err = withCode(sb::tr("Connection to Google interrupted"), rc);
            return -1;
        }
        return static_cast<long long>(got);  // 0 : Google a fermé la connexion
    }

    bool write(const void* data, size_t len, std::string& err) override {
        const auto* p = static_cast<const char*>(data);
        while (len > 0) {
            u32 sent = 0;
            const Result rc = sslConnectionWrite(&conn_, p, static_cast<u32>(std::min<size_t>(len, kMaxPiece)), &sent);
            if (R_FAILED(rc) || sent == 0) {
                err = withCode(sb::tr("Connection to Google interrupted"), rc);
                return false;
            }
            p += sent;
            len -= sent;
        }
        return true;
    }

private:
    static bool fail(const std::string& what, Result rc, std::string& err) {
        err = rc ? withCode(what, rc) : what;
        return false;
    }

    int fd_;
    SslContext ctx_{};
    SslConnection conn_{};
    bool ctxOpen_ = false;
    bool connOpen_ = false;
};

}  // namespace

std::unique_ptr<sb::http::Connection> tlsConnect(const std::string& host, uint16_t port, std::string& err) {
    if (!start(err)) return nullptr;
    const int fd = connectTcp(host, port, err);
    if (fd < 0) return nullptr;
    auto conn = std::make_unique<TlsConnection>(fd);
    if (!conn->handshake(host, err)) return nullptr;
    return conn;
}

void tlsExit() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_ready) return;
    sslExit();
    g_ready = false;
}

}  // namespace nx
