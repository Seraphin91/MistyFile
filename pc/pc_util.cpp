#include "pc_util.hpp"

#include "fs_tree.hpp"
#include "net.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <iostream>
#include <memory>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <shellapi.h>
#include <shlobj.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace sb::pc {

void setupConsole() {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
}

#ifdef _WIN32
static std::string wideToUtf8(const wchar_t* text, int len) {
    if (len == 0) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text, len, nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, len, &out[0], size, nullptr, nullptr);
    return out;
}
#endif

std::vector<std::string> utf8Args(int argc, char** argv) {
    std::vector<std::string> out;
#ifdef _WIN32
    int count = 0;
    LPWSTR* wide = CommandLineToArgvW(GetCommandLineW(), &count);
    if (wide) {
        for (int i = 0; i < count; ++i) out.push_back(wideToUtf8(wide[i], static_cast<int>(wcslen(wide[i]))));
        LocalFree(wide);
        return out;
    }
#endif
    for (int i = 0; i < argc; ++i) out.emplace_back(argv[i]);
    return out;
}

std::string readLine() {
#ifdef _WIN32
    // ReadConsoleW lit correctement les accents, contrairement à std::cin.
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    if (in != INVALID_HANDLE_VALUE && GetConsoleMode(in, &mode)) {
        std::wstring line;
        wchar_t buf[512];
        DWORD read = 0;
        while (ReadConsoleW(in, buf, 512, &read, nullptr) && read > 0) {
            line.append(buf, read);
            if (!line.empty() && line.back() == L'\n') break;
        }
        while (!line.empty() && (line.back() == L'\n' || line.back() == L'\r')) line.pop_back();
        return wideToUtf8(line.c_str(), static_cast<int>(line.size()));
    }
#endif
    std::string line;
    std::getline(std::cin, line);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    return line;
}

#ifdef _WIN32
fs::path knownFolder(KnownFolder which) {
    const KNOWNFOLDERID* id = &FOLDERID_Documents;
    switch (which) {
        case KnownFolder::Desktop: id = &FOLDERID_Desktop; break;
        case KnownFolder::Documents: id = &FOLDERID_Documents; break;
        case KnownFolder::Downloads: id = &FOLDERID_Downloads; break;
        case KnownFolder::SavedGames: id = &FOLDERID_SavedGames; break;
        case KnownFolder::Pictures: id = &FOLDERID_Pictures; break;
    }
    PWSTR raw = nullptr;
    fs::path out;
    if (SUCCEEDED(SHGetKnownFolderPath(*id, 0, nullptr, &raw)) && raw) out = fs::path(raw);
    if (raw) CoTaskMemFree(raw);
    return out;
}
#endif

fs::path appDataDir() {
    // Pour les tests : MISTYFILE_DATA_DIR remplace le dossier de données.
    if (const char* overrideDir = std::getenv("MISTYFILE_DATA_DIR")) {
        if (overrideDir[0] != '\0') return pathFromUtf8(overrideDir);
    }
#ifdef _WIN32
    const wchar_t* base = _wgetenv(L"APPDATA");
    const fs::path root = base ? fs::path(base) : fs::current_path();
#else
    const char* xdg = std::getenv("XDG_DATA_HOME");
    const char* home = std::getenv("HOME");
    const fs::path root = xdg ? fs::path(xdg) : home ? fs::path(home) / ".local" / "share" : fs::current_path();
#endif
    const fs::path dir = root / "MistyFile";
    // Anciens noms du projet : on reprend leurs réglages, jeux, associations et copies de sécurité.
    std::error_code ec;
    for (const char* oldName : {"NimbusNX", "SaveBridge"}) {
        const fs::path old = root / oldName;
        if (!fs::exists(dir, ec) && fs::is_directory(old, ec)) fs::rename(old, dir, ec);
    }
    return dir;
}

std::string emulatorSaveDir(const std::string& titleId) {
#ifdef _WIN32
    const wchar_t* base = _wgetenv(L"APPDATA");
    if (!base || titleId.size() != 16) return "";
    std::string id = titleId;
    for (auto& c : id) {
        if (!std::isxdigit(static_cast<unsigned char>(c))) return "";
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    const std::string zeros(32, '0');  // les émulateurs n'ont qu'une carte SD, au nom fixe
    for (const char* name : {"Azahar", "Lime3DS", "Citra"}) {
        const fs::path dir = fs::path(base) / name / "sdmc" / "Nintendo 3DS" / zeros / zeros / "title" /
                             id.substr(0, 8) / id.substr(8) / "data" / "00000001";
        std::error_code ec;
        if (fs::is_directory(dir, ec)) return pathToUtf8(dir);
    }
#else
    (void)titleId;
#endif
    return "";
}

std::string timestamp() {
    const std::time_t now = std::time(nullptr);
    char buf[32] = {};
    std::strftime(buf, sizeof(buf), "%Y-%m-%d_%H-%M-%S", std::localtime(&now));
    return buf;
}

std::string hostName() {
    char buf[256] = {};
    if (gethostname(buf, sizeof(buf) - 1) != 0 || buf[0] == '\0') return "PC";
    return buf;
}

std::vector<std::string> localIPv4Addresses() {
    std::vector<std::string> out;
    auto add = [&out](const std::string& ip) {
        if (std::find(out.begin(), out.end(), ip) == out.end()) out.push_back(ip);
    };
#ifdef _WIN32
    // Seulement les vraies cartes Wi-Fi et Ethernet en service, avec une passerelle (la box) :
    // celles qui mènent à la Switch. Les cartes virtuelles (Hyper-V, WSL, VirtualBox...) et
    // celles des VPN (Mullvad, WireGuard, OpenVPN...) ne sont pas du matériel : écartées.
    const auto hardware = [](const IP_ADAPTER_ADDRESSES* a) {
        if (a->IfType != IF_TYPE_ETHERNET_CSMACD && a->IfType != IF_TYPE_IEEE80211) return false;
        MIB_IF_ROW2 row{};
        row.InterfaceLuid = a->Luid;
        return GetIfEntry2(&row) == NO_ERROR && row.InterfaceAndOperStatusFlags.HardwareInterface;
    };
    ULONG size = 32 * 1024;
    std::vector<unsigned char> buf;
    ULONG rc = ERROR_BUFFER_OVERFLOW;
    for (int i = 0; i < 3 && rc == ERROR_BUFFER_OVERFLOW; ++i) {
        buf.resize(size);
        rc = GetAdaptersAddresses(AF_INET,
                                  GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                                      GAA_FLAG_SKIP_DNS_SERVER,
                                  nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()), &size);
    }
    if (rc == NO_ERROR) {
        for (auto* a = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buf.data()); a != nullptr; a = a->Next) {
            if (a->OperStatus != IfOperStatusUp || a->FirstGatewayAddress == nullptr || !hardware(a)) continue;
            for (auto* u = a->FirstUnicastAddress; u != nullptr; u = u->Next) {
                const auto* sin = reinterpret_cast<const sockaddr_in*>(u->Address.lpSockaddr);
                char text[64] = {};
                if (sin->sin_family != AF_INET || !inet_ntop(AF_INET, &sin->sin_addr, text, sizeof(text))) continue;
                const std::string ip = text;
                if (net::isLocalAddress(ip) && ip.rfind("127.", 0) != 0 && ip.rfind("169.254.", 0) != 0) add(ip);
            }
        }
    }
    if (rc == NO_ERROR) return out;  // aucune carte Wi-Fi ou Ethernet connectée : rien à montrer
#endif
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* result = nullptr;
    if (getaddrinfo(hostName().c_str(), nullptr, &hints, &result) != 0) return out;
    for (addrinfo* p = result; p != nullptr; p = p->ai_next) {
        char buf[64] = {};
        const auto* sin = reinterpret_cast<const sockaddr_in*>(p->ai_addr);
        if (inet_ntop(AF_INET, &sin->sin_addr, buf, sizeof(buf)) && net::isLocalAddress(buf) &&
            std::string(buf).rfind("127.", 0) != 0) {
            add(buf);
        }
    }
    freeaddrinfo(result);
    return out;
}

bool askYesNo(const std::string& question, bool autoYes) {
    std::cout << question << " [o/N] " << std::flush;
    if (autoYes) {
        std::cout << "o (automatique)\n";
        return true;
    }
    const std::string answer = readLine();
    return answer == "o" || answer == "O" || answer == "oui" || answer == "y" || answer == "yes";
}

Progress consoleProgress(const std::string& label) {
    auto last = std::make_shared<int>(-1);
    return [label, last](uint64_t done, uint64_t total) {
        const int percent = total ? static_cast<int>(done * 100 / total) : 100;
        if (percent == *last) return;
        *last = percent;
        std::cout << "\r  " << label << " : " << percent << " %  (" << humanSize(done) << " / "
                  << humanSize(total) << ")      " << std::flush;
        if (percent >= 100) std::cout << "\n";
    };
}

std::string sanitizeName(const std::string& text) {
    std::string out;
    for (char c : text) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                        c == '-' || c == '_';
        out.push_back(ok ? c : '_');
        if (out.size() >= 64) break;
    }
    return out.empty() ? "jeu" : out;
}

std::string trimPath(std::string text) {
    auto isSpace = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!text.empty() && isSpace(text.back())) text.pop_back();
    size_t start = 0;
    while (start < text.size() && isSpace(text[start])) ++start;
    text = text.substr(start);
    if (text.size() >= 2 && ((text.front() == '"' && text.back() == '"') || (text.front() == '\'' && text.back() == '\''))) {
        text = text.substr(1, text.size() - 2);
    }
    return text;
}

}  // namespace sb::pc
