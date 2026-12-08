#include "http_win.hpp"

#ifdef _WIN32

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <cctype>
#include <vector>

#include "i18n.hpp"

#ifndef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
#define WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3 0x00002000
#endif

namespace sb::pc {
namespace {

std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

std::string narrow(const std::wstring& s) {
    if (s.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}

struct Handle {
    HINTERNET h = nullptr;
    explicit Handle(HINTERNET handle) : h(handle) {}
    ~Handle() {
        if (h) WinHttpCloseHandle(h);
    }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
};

// Message clair pour les pannes les plus courantes.
std::string describe(DWORD code) {
    switch (code) {
        case ERROR_WINHTTP_NAME_NOT_RESOLVED:
        case ERROR_WINHTTP_CANNOT_CONNECT:
        case ERROR_WINHTTP_CONNECTION_ERROR:
            return tr("No Internet connection (Google cannot be reached)");
        case ERROR_WINHTTP_TIMEOUT:
            return tr("Google is not answering (timeout)");
        case ERROR_WINHTTP_SECURE_FAILURE:
        case ERROR_WINHTTP_SECURE_INVALID_CA:
        case ERROR_WINHTTP_SECURE_CERT_DATE_INVALID:
        case ERROR_WINHTTP_SECURE_CERT_CN_INVALID:
        case ERROR_WINHTTP_SECURE_INVALID_CERT:
        case ERROR_WINHTTP_SECURE_CERT_REVOKED:
            return tr("Secure connection refused: Google's certificate could not be verified (check the date and time of the PC)");
        case ERROR_WINHTTP_OPERATION_CANCELLED:
            return tr("Transfer cancelled");
        default:
            return trf("Network error {0}", std::to_string(code));
    }
}

}  // namespace

WinHttpClient::WinHttpClient(const std::string& userAgent) {
    const std::wstring agent = widen(userAgent);
    // Proxy automatique (Windows 8.1 et plus), sinon celui de la configuration.
    HINTERNET s = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                              WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) s = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                            WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) return;
    DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
    if (!WinHttpSetOption(s, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols))) {
        protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;  // Windows sans TLS 1.3
        WinHttpSetOption(s, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
    }
    // Résolution, connexion, envoi, réception (ms).
    WinHttpSetTimeouts(s, 15000, 15000, 60000, 60000);
    session_ = s;
}

WinHttpClient::~WinHttpClient() {
    if (session_) WinHttpCloseHandle(static_cast<HINTERNET>(session_));
}

bool WinHttpClient::send(const http::Request& req, http::Response& resp, std::string& err, const http::Sink& sink,
                         const Progress& upload) {
    resp = http::Response();
    if (!session_) {
        err = tr("Windows network service unavailable (WinHTTP)");
        return false;
    }
    const std::wstring url = widen(req.url);
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwHostNameLength = static_cast<DWORD>(-1);
    parts.dwUrlPathLength = static_cast<DWORD>(-1);
    parts.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &parts) ||
        parts.nScheme != INTERNET_SCHEME_HTTPS) {
        err = tr("Invalid address (HTTPS only)");
        return false;
    }
    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
    path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);

    Handle connect(WinHttpConnect(static_cast<HINTERNET>(session_), host.c_str(), parts.nPort, 0));
    if (!connect.h) {
        err = describe(GetLastError());
        return false;
    }
    const std::wstring method = widen(req.method);
    Handle request(WinHttpOpenRequest(connect.h, method.c_str(), path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                      WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if (!request.h) {
        err = describe(GetLastError());
        return false;
    }
    // Lecture : jamais de redirection vers une adresse non chiffrée. Envoi : aucune redirection,
    // la réponse 308 de Google (« morceau reçu ») doit revenir telle quelle et le corps ne part
    // jamais ailleurs.
    if (req.method == "GET") {
        DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
        WinHttpSetOption(request.h, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));
    } else {
        DWORD off = WINHTTP_DISABLE_REDIRECTS;
        if (!WinHttpSetOption(request.h, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof(off))) {
            err = describe(GetLastError());
            return false;
        }
    }

    std::wstring headers;
    for (const auto& [name, value] : req.headers) headers += widen(name) + L": " + widen(value) + L"\r\n";
    const bool streamed = static_cast<bool>(req.bodyReader);
    const uint64_t length = streamed ? req.bodySize : req.body.size();
    if (length > 0xFFFFFFFFull) {
        err = tr("Request too large");
        return false;
    }
    if (!WinHttpSendRequest(request.h, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
                            headers.empty() ? 0 : static_cast<DWORD>(-1), WINHTTP_NO_REQUEST_DATA, 0,
                            static_cast<DWORD>(length), 0)) {
        err = describe(GetLastError());
        return false;
    }

    // Corps de la requête, par morceaux.
    uint64_t sent = 0;
    std::vector<char> buffer(256 * 1024);
    while (sent < length) {
        size_t n = 0;
        const char* data = nullptr;
        if (streamed) {
            const size_t want = static_cast<size_t>(std::min<uint64_t>(buffer.size(), length - sent));
            const long long got = req.bodyReader(buffer.data(), want);
            if (got <= 0) {
                err = tr("Unable to read the file to send");
                return false;
            }
            n = static_cast<size_t>(got);
            data = buffer.data();
        } else {
            n = static_cast<size_t>(std::min<uint64_t>(buffer.size(), length - sent));
            data = req.body.data() + sent;
        }
        DWORD written = 0;
        if (!WinHttpWriteData(request.h, data, static_cast<DWORD>(n), &written) || written != n) {
            err = describe(GetLastError());
            return false;
        }
        sent += n;
        if (upload) upload(sent, length);
    }

    if (!WinHttpReceiveResponse(request.h, nullptr)) {
        err = describe(GetLastError());
        return false;
    }
    DWORD status = 0;
    DWORD size = sizeof(status);
    if (!WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX)) {
        err = describe(GetLastError());
        return false;
    }
    resp.status = static_cast<int>(status);

    // En-têtes : "Nom: valeur" par ligne.
    DWORD headerBytes = 0;
    WinHttpQueryHeaders(request.h, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, nullptr,
                        &headerBytes, WINHTTP_NO_HEADER_INDEX);
    if (GetLastError() == ERROR_INSUFFICIENT_BUFFER && headerBytes > 0) {
        std::wstring raw(headerBytes / sizeof(wchar_t), L'\0');
        if (WinHttpQueryHeaders(request.h, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, raw.data(),
                                &headerBytes, WINHTTP_NO_HEADER_INDEX)) {
            const std::string text = narrow(raw.substr(0, headerBytes / sizeof(wchar_t)));
            size_t start = text.find("\r\n");  // première ligne : statut
            while (start != std::string::npos && start + 2 < text.size()) {
                start += 2;
                const size_t end = text.find("\r\n", start);
                const std::string line = text.substr(start, end == std::string::npos ? std::string::npos : end - start);
                const size_t colon = line.find(':');
                if (colon != std::string::npos) {
                    std::string name = line.substr(0, colon);
                    for (auto& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                    size_t v = colon + 1;
                    while (v < line.size() && line[v] == ' ') ++v;
                    resp.headers.emplace_back(name, line.substr(v));
                }
                start = end;
            }
        }
    }

    // Corps de la réponse.
    const bool toSink = sink && resp.ok();
    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.h, &available)) {
            err = describe(GetLastError());
            return false;
        }
        if (available == 0) break;
        if (buffer.size() < available) buffer.resize(std::min<size_t>(available, 4 * 1024 * 1024));
        DWORD read = 0;
        if (!WinHttpReadData(request.h, buffer.data(), static_cast<DWORD>(std::min<size_t>(available, buffer.size())),
                             &read)) {
            err = describe(GetLastError());
            return false;
        }
        if (read == 0) break;
        if (toSink) {
            if (!sink(buffer.data(), read)) {
                err = tr("Transfer cancelled");
                return false;
            }
        } else {
            if (resp.body.size() + read > http::kMaxMemoryBody) {
                err = tr("Answer from Google too large");
                return false;
            }
            resp.body.append(buffer.data(), read);
        }
    }
    return true;
}

}  // namespace sb::pc

#else

namespace sb::pc {
WinHttpClient::WinHttpClient(const std::string&) {}
WinHttpClient::~WinHttpClient() = default;
bool WinHttpClient::send(const http::Request&, http::Response&, std::string& err, const http::Sink&, const Progress&) {
    err = "HTTPS not available on this system";
    return false;
}
}  // namespace sb::pc

#endif
