#pragma once

// HTTPS sur le PC avec WinHTTP (inclus dans Windows) : certificats vérifiés par Windows,
// TLS 1.2 au minimum, proxy du système pris en compte.

#include <string>

#include "http.hpp"

namespace sb::pc {

class WinHttpClient : public http::Client {
public:
    explicit WinHttpClient(const std::string& userAgent);
    ~WinHttpClient() override;
    WinHttpClient(const WinHttpClient&) = delete;
    WinHttpClient& operator=(const WinHttpClient&) = delete;

    bool send(const http::Request& req, http::Response& resp, std::string& err, const http::Sink& sink = nullptr,
              const Progress& upload = nullptr) override;

private:
    void* session_ = nullptr;  // HINTERNET
};

}  // namespace sb::pc
