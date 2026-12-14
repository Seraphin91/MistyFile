#include "https_ctr.hpp"

#include <3ds.h>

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
#include <map>
#include <mutex>
#include <vector>

#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>

#include "crypto.hpp"
#include "i18n.hpp"
#include "net.hpp"

namespace ctr {
namespace {

constexpr u64 kConnectMs = 15000;
constexpr int kAddressMs = 8000;  // par adresse essayée
constexpr u64 kReadMs = 60000;
// Attente par petites tranches : un appel réseau en cours fait attendre ceux des autres threads.
constexpr int kSliceMs = 50;
constexpr size_t kMaxSessions = 4;

// Autorités qui signent les certificats de Google (et celles qu'il peut utiliser) : voir roots.inc.
const char kRoots[] =
#include "roots.inc"
    ;

std::string withCode(const std::string& what, int code) {
    char text[16];
    std::snprintf(text, sizeof(text), "%s0x%X", code < 0 ? "-" : "", static_cast<unsigned>(code < 0 ? -code : code));
    return sb::trf("{0} (error {1})", what, std::string(text));
}

std::string offline(int error) { return withCode(sb::tr("No Internet connection (Google cannot be reached)"), error); }
std::string failed() { return sb::tr("Secure connection to Google failed"); }

int randomForTls(void* /*ctx*/, unsigned char* out, size_t len) {
    return sb::crypto::randomBytes(out, len) ? 0 : MBEDTLS_ERR_SSL_NO_RNG;
}

// Réglages communs à toutes les connexions, préparés à la première.
class Engine {
public:
    bool ready(std::string& err) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (ready_) return true;
        mbedtls_ssl_config_init(&conf);
        mbedtls_x509_crt_init(&roots_);
        int rc = mbedtls_x509_crt_parse(&roots_, reinterpret_cast<const unsigned char*>(kRoots), sizeof(kRoots));
        if (rc == 0) {
            rc = mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                             MBEDTLS_SSL_PRESET_DEFAULT);
        }
        if (rc != 0) {
            mbedtls_x509_crt_free(&roots_);
            mbedtls_ssl_config_free(&conf);
            err = withCode(failed(), rc);
            return false;
        }
        // Échange de clés éphémère et chiffrement authentifié seulement. ChaCha20 d'abord : sans
        // circuit spécialisé, la 3DS le calcule bien plus vite qu'AES.
        static const int kSuites[] = {MBEDTLS_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256,
                                      MBEDTLS_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256,
                                      MBEDTLS_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
                                      MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
                                      MBEDTLS_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384,
                                      MBEDTLS_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384,
                                      0};
        static const mbedtls_ecp_group_id kCurves[] = {MBEDTLS_ECP_DP_SECP256R1, MBEDTLS_ECP_DP_SECP384R1,
                                                       MBEDTLS_ECP_DP_NONE};
        mbedtls_ssl_conf_ciphersuites(&conf, kSuites);
        mbedtls_ssl_conf_curves(&conf, kCurves);
        mbedtls_ssl_conf_min_version(&conf, MBEDTLS_SSL_MAJOR_VERSION_3, MBEDTLS_SSL_MINOR_VERSION_3);  // TLS 1.2
        mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_REQUIRED);
        mbedtls_ssl_conf_ca_chain(&conf, &roots_, nullptr);
        mbedtls_ssl_conf_rng(&conf, randomForTls, nullptr);
        mbedtls_ssl_conf_session_tickets(&conf, MBEDTLS_SSL_SESSION_TICKETS_ENABLED);
        ready_ = true;
        return true;
    }

    // Reprise de session : une nouvelle connexion au même hôte évite les calculs de clés et de
    // certificats (une bonne seconde sur une Old 3DS). Gardées en mémoire seulement.
    bool resume(const std::string& host, mbedtls_ssl_context& ssl) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = sessions_.find(host);
        return it != sessions_.end() && mbedtls_ssl_set_session(&ssl, &it->second) == 0;
    }
    void remember(const std::string& host, const mbedtls_ssl_context& ssl) {
        std::lock_guard<std::mutex> lock(mutex_);
        forgetLocked(host);
        if (sessions_.size() >= kMaxSessions) forgetLocked(sessions_.begin()->first);
        mbedtls_ssl_session& s = sessions_[host];
        mbedtls_ssl_session_init(&s);
        if (mbedtls_ssl_get_session(&ssl, &s) != 0) forgetLocked(host);
    }
    void forget(const std::string& host) {
        std::lock_guard<std::mutex> lock(mutex_);
        forgetLocked(host);
    }
    void clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        while (!sessions_.empty()) forgetLocked(sessions_.begin()->first);
        if (ready_) {
            mbedtls_x509_crt_free(&roots_);
            mbedtls_ssl_config_free(&conf);
        }
        ready_ = false;
    }

    mbedtls_ssl_config conf{};

private:
    void forgetLocked(std::string host) {
        const auto it = sessions_.find(host);
        if (it == sessions_.end()) return;
        mbedtls_ssl_session_free(&it->second);
        sessions_.erase(it);
    }

    std::mutex mutex_;
    bool ready_ = false;
    mbedtls_x509_crt roots_{};
    std::map<std::string, mbedtls_ssl_session> sessions_;
};

Engine g_engine;

// Attend que la socket soit prête. false : délai dépassé.
bool waitFor(int fd, short events, u64 deadline) {
    while (!sb::net::waitsCancelled()) {
        pollfd p{};
        p.fd = fd;
        p.events = events;
        const int rc = poll(&p, 1, kSliceMs);
        if (rc > 0) return true;  // prête, ou coupée : la lecture ou l'écriture le dira
        if (osGetTime() >= deadline) return false;
        if (rc < 0) svcSleepThread(10 * 1000000LL);
    }
    return false;
}

// Adresses d'un hôte. Vide : introuvable (error rempli).
std::vector<in_addr> addressesOf(const std::string& host, uint16_t port, int& error) {
    const std::string service = std::to_string(port);
    std::vector<in_addr> out;
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    for (int tries = 0; tries < 2 && out.empty() && !sb::net::waitsCancelled(); ++tries) {
        if (tries > 0) svcSleepThread(500 * 1000000LL);  // Wi-Fi à peine réveillé
        addrinfo* list = nullptr;
        error = getaddrinfo(host.c_str(), tries == 0 ? service.c_str() : nullptr, &hints, &list);
        if (error == 0) {
            for (const addrinfo* ai = list; ai; ai = ai->ai_next) {
                if (ai->ai_family != AF_INET || !ai->ai_addr) continue;
                sockaddr_in addr{};
                std::memcpy(&addr, ai->ai_addr, sizeof(addr));
                out.push_back(addr.sin_addr);
            }
            freeaddrinfo(list);
        }
    }
    return out;
}

// Connexion TCP avec délai maximal, jamais bloquante ensuite ; -1 si impossible (err rempli).
int connectTcp(const std::string& host, uint16_t port, std::string& err) {
    int error = 0;
    const std::vector<in_addr> found = addressesOf(host, port, error);
    if (found.empty()) {
        err = withCode(sb::tr("The 3DS cannot find Google's address: check the DNS in its Internet settings (Auto-Obtain DNS: Yes)"), error);
        return -1;
    }
    const u64 deadline = osGetTime() + kConnectMs;
    for (const in_addr& ip : found) {
        const int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) {
            error = errno;
            continue;
        }
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port);
        addr.sin_addr = ip;
        const int flags = fcntl(fd, F_GETFL, 0);
        if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0) {
            error = errno;
        } else if (sb::net::connectWithin(fd, &addr, sizeof(addr), kAddressMs, error)) {
            const int one = 1;
            setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
            return fd;
        }
        close(fd);
        if (osGetTime() >= deadline) break;
    }
    err = offline(error);
    return -1;
}

class TlsConnection : public sb::http::Connection {
public:
    explicit TlsConnection(int fd) : fd_(fd) { mbedtls_ssl_init(&ssl_); }
    ~TlsConnection() override {
        if (open_) mbedtls_ssl_close_notify(&ssl_);
        mbedtls_ssl_free(&ssl_);
        close(fd_);
    }
    TlsConnection(const TlsConnection&) = delete;
    TlsConnection& operator=(const TlsConnection&) = delete;

    // resumed : reprise d'une session, à refaire entièrement en cas d'échec.
    bool handshake(const std::string& host, bool& resumed, std::string& err) {
        resumed = false;
        int rc = mbedtls_ssl_setup(&ssl_, &g_engine.conf);
        if (rc == 0) rc = mbedtls_ssl_set_hostname(&ssl_, host.c_str());
        if (rc != 0) {
            err = withCode(failed(), rc);
            return false;
        }
        mbedtls_ssl_set_bio(&ssl_, &fd_, sendBytes, recvBytes, nullptr);
        resumed = g_engine.resume(host, ssl_);
        const u64 deadline = osGetTime() + kConnectMs;
        while ((rc = mbedtls_ssl_handshake(&ssl_)) != 0) {
            if (!again(rc, deadline)) break;
        }
        if (rc == 0 && mbedtls_ssl_get_verify_result(&ssl_) == 0) {
            open_ = true;
            g_engine.remember(host, ssl_);
            return true;
        }
        g_engine.forget(host);
        if (rc == 0 || rc == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED) {
            err = sb::tr("Secure connection refused: Google's certificate could not be verified (check the date and time of the console)");
        } else if (rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE) {
            err = sb::tr("Google is not answering (timeout)");
        } else {
            err = withCode(failed(), rc);
        }
        return false;
    }

    long long read(void* buf, size_t len, std::string& err) override {
        if (len == 0) return 0;
        const u64 deadline = osGetTime() + kReadMs;
        while (true) {
            const int rc = mbedtls_ssl_read(&ssl_, static_cast<unsigned char*>(buf), len);
            if (rc > 0) return rc;
            if (rc == 0 || rc == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) return 0;
            if (again(rc, deadline)) continue;
            open_ = false;
            err = rc == MBEDTLS_ERR_SSL_WANT_READ || rc == MBEDTLS_ERR_SSL_WANT_WRITE
                      ? std::string(sb::tr("Google is not answering (timeout)"))
                      : withCode(sb::tr("Connection to Google interrupted"), rc);
            return -1;
        }
    }

    bool write(const void* data, size_t len, std::string& err) override {
        const auto* p = static_cast<const unsigned char*>(data);
        u64 deadline = osGetTime() + kReadMs;
        while (len > 0) {
            const int rc = mbedtls_ssl_write(&ssl_, p, len);
            if (rc > 0) {
                p += rc;
                len -= static_cast<size_t>(rc);
                deadline = osGetTime() + kReadMs;
                continue;
            }
            if (rc < 0 && again(rc, deadline)) continue;
            open_ = false;
            err = withCode(sb::tr("Connection to Google interrupted"), rc);
            return false;
        }
        return true;
    }

private:
    // L'opération attend-elle seulement le réseau ? Si oui, attend avec elle.
    bool again(int rc, u64 deadline) const {
        if (rc == MBEDTLS_ERR_SSL_WANT_READ) return waitFor(fd_, POLLIN, deadline);
        if (rc == MBEDTLS_ERR_SSL_WANT_WRITE) return waitFor(fd_, POLLOUT, deadline);
        return false;
    }
    static int sendBytes(void* ctx, const unsigned char* buf, size_t len) {
        const ssize_t n = send(*static_cast<int*>(ctx), buf, len, 0);
        if (n >= 0) return static_cast<int>(n);
        return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? MBEDTLS_ERR_SSL_WANT_WRITE : kNetError;
    }
    static int recvBytes(void* ctx, unsigned char* buf, size_t len) {
        const ssize_t n = recv(*static_cast<int*>(ctx), buf, len, 0);
        if (n >= 0) return static_cast<int>(n);
        return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR ? MBEDTLS_ERR_SSL_WANT_READ : kNetError;
    }
    static constexpr int kNetError = -0x0050;  // comme MBEDTLS_ERR_NET_CONN_RESET

    int fd_;
    bool open_ = false;
    mbedtls_ssl_context ssl_{};
};

}  // namespace

std::unique_ptr<sb::http::Connection> tlsConnect(const std::string& host, uint16_t port, std::string& err) {
    if (!g_engine.ready(err)) return nullptr;
    for (int tries = 0; tries < 2; ++tries) {
        const int fd = connectTcp(host, port, err);
        if (fd < 0) return nullptr;
        auto connection = std::make_unique<TlsConnection>(fd);
        bool resumed = false;
        if (connection->handshake(host, resumed, err)) return connection;
        if (!resumed) break;  // refusé pour de bon
    }
    return nullptr;
}

void tlsExit() { g_engine.clear(); }

}  // namespace ctr
