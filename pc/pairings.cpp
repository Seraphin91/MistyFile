#include "pairings.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>

#include "config.hpp"
#include "i18n.hpp"
#include "secure.hpp"

#ifdef _WIN32
#include <windows.h>
#include <wincrypt.h>
#endif

namespace sb::pc {
namespace fs = std::filesystem;

namespace {

std::string trim(const std::string& text) {
    const size_t a = text.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    const size_t b = text.find_last_not_of(" \t\r\n");
    return text.substr(a, b - a + 1);
}

std::string oneLine(std::string text) {
    std::replace(text.begin(), text.end(), '\n', ' ');
    std::replace(text.begin(), text.end(), '\r', ' ');
    return text;
}

}  // namespace

// ================================================================= DPAPI

bool protectSecret(const std::string& plain, std::string& out) {
#ifdef _WIN32
    DATA_BLOB in{static_cast<DWORD>(plain.size()), reinterpret_cast<BYTE*>(const_cast<char*>(plain.data()))};
    DATA_BLOB sealed{};
    if (!CryptProtectData(&in, L"MistyFile", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &sealed)) {
        return false;
    }
    out.assign(reinterpret_cast<const char*>(sealed.pbData), sealed.cbData);
    LocalFree(sealed.pbData);
    return true;
#else
    out = plain;
    return true;
#endif
}

bool unprotectSecret(const std::string& sealedText, std::string& out) {
#ifdef _WIN32
    DATA_BLOB in{static_cast<DWORD>(sealedText.size()),
                 reinterpret_cast<BYTE*>(const_cast<char*>(sealedText.data()))};
    DATA_BLOB plain{};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &plain)) {
        return false;
    }
    out.assign(reinterpret_cast<const char*>(plain.pbData), plain.cbData);
    SecureZeroMemory(plain.pbData, plain.cbData);
    LocalFree(plain.pbData);
    return true;
#else
    out = sealedText;
    return true;
#endif
}

// ================================================================= Fichier

bool PairingStore::load(const fs::path& file, std::string& err) {
    std::lock_guard<std::mutex> lock(mutex_);
    file_ = file;
    items_.clear();
    pcId_.clear();
    std::ifstream in(file, std::ios::binary);
    if (in) {
        std::string line;
        std::string section;
        Item* current = nullptr;
        bool currentKeyOk = false;
        auto closeCurrent = [&] {
            if (current && (!currentKeyOk || !secure::isValidId(current->info.id))) items_.pop_back();
            current = nullptr;
            currentKeyOk = false;
        };
        while (std::getline(in, line)) {
            line = trim(line);
            if (line.empty() || line[0] == ';' || line[0] == '#') continue;
            if (line.front() == '[' && line.back() == ']') {
                closeCurrent();
                section = line.substr(1, line.size() - 2);
                if (section == "switch") {
                    items_.emplace_back();
                    current = &items_.back();
                }
                continue;
            }
            const size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            const std::string key = trim(line.substr(0, eq));
            const std::string value = trim(line.substr(eq + 1));
            if (section == "pc" && key == "id") pcId_ = value;
            if (!current) continue;
            if (key == "id") current->info.id = value;
            else if (key == "name") current->info.name = value;
            else if (key == "added") current->info.added = value;
            else if (key == "seen") current->info.lastSeen = value;
            else if (key == "key") {
                // "dpapi:<hex>" (Windows) ou "plain:<hex>"
                const size_t colon = value.find(':');
                std::string sealed(value.size() / 2, '\0');
                if (colon == std::string::npos) continue;
                const std::string hex = value.substr(colon + 1);
                sealed.assign(hex.size() / 2, '\0');
                if (!crypto::fromHex(hex, reinterpret_cast<uint8_t*>(&sealed[0]), sealed.size())) continue;
                std::string plain;
                const bool ok = value.compare(0, colon, "dpapi") == 0 ? unprotectSecret(sealed, plain)
                                                                       : (plain = sealed, true);
                if (ok && plain.size() == current->key.size()) {
                    std::copy(plain.begin(), plain.end(), current->key.begin());
                    currentKeyOk = true;
                }
                crypto::wipe(&plain[0], plain.size());
            }
        }
        closeCurrent();
    }
    if (!secure::isValidId(pcId_)) {
        pcId_ = secure::newId();
        if (pcId_.empty()) {
            err = tr("System random generator unavailable: unable to create the PC identity");
            return false;
        }
        return saveLocked(err);
    }
    return true;
}

bool PairingStore::saveLocked(std::string& err) const {
    if (file_.empty()) return true;
    std::ostringstream out;
    out << "; Switch associées à MistyFile. Les clés sont chiffrées pour ta session Windows :\n"
           "; ce fichier ne sert à rien sur un autre ordinateur. Supprime une section pour\n"
           "; oublier une Switch (ou fais-le depuis Paramètres).\n\n";
    out << "[pc]\nid=" << pcId_ << "\n";
    for (const auto& item : items_) {
        std::string plain(reinterpret_cast<const char*>(item.key.data()), item.key.size());
        std::string sealed;
#ifdef _WIN32
        const char* scheme = "dpapi";
#else
        const char* scheme = "plain";
#endif
        const bool ok = protectSecret(plain, sealed);
        crypto::wipe(&plain[0], plain.size());
        if (!ok) {
            err = tr("Unable to encrypt the key (DPAPI)");
            return false;
        }
        out << "\n[switch]\nid=" << item.info.id << "\nname=" << oneLine(item.info.name)
            << "\nadded=" << oneLine(item.info.added) << "\nseen=" << oneLine(item.info.lastSeen) << "\nkey=" << scheme
            << ":" << crypto::toHex(reinterpret_cast<const uint8_t*>(sealed.data()), sealed.size()) << "\n";
    }
    std::error_code ec;
    fs::create_directories(file_.parent_path(), ec);
    const fs::path tmp = file_.string() + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        const std::string text = out.str();
        if (!f || !f.write(text.data(), static_cast<std::streamsize>(text.size()))) {
            err = trf("Unable to write: {0}", tmp.string());
            return false;
        }
    }
    fs::rename(tmp, file_, ec);
    if (ec) {
        err = trf("Unable to write: {0}", file_.string());
        return false;
    }
    return true;
}

// ================================================================= Accès

std::string PairingStore::pcId() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return pcId_;
}

bool PairingStore::find(const std::string& id, crypto::Key& key) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& item : items_) {
        if (item.info.id == id) {
            key = item.key;
            return true;
        }
    }
    return false;
}

void PairingStore::add(const std::string& id, const std::string& name, const crypto::Key& key) {
    std::lock_guard<std::mutex> lock(mutex_);
    items_.erase(std::remove_if(items_.begin(), items_.end(), [&](const Item& i) { return i.info.id == id; }),
                 items_.end());
    Item item;
    item.info.id = id;
    item.info.name = name;
    item.info.added = nowText();
    item.info.lastSeen = item.info.added;
    item.key = key;
    items_.push_back(item);
    std::string err;
    saveLocked(err);
}

bool PairingStore::remove(const std::string& id) {
    std::lock_guard<std::mutex> lock(mutex_);
    const size_t before = items_.size();
    items_.erase(std::remove_if(items_.begin(), items_.end(), [&](const Item& i) { return i.info.id == id; }),
                 items_.end());
    if (items_.size() == before) return false;
    std::string err;
    saveLocked(err);
    return true;
}

void PairingStore::seen(const std::string& id, const std::string& name) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& item : items_) {
        if (item.info.id != id) continue;
        item.info.lastSeen = nowText();
        if (!name.empty()) item.info.name = name;
        std::string err;
        saveLocked(err);
        return;
    }
}

std::vector<PairedSwitch> PairingStore::list() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<PairedSwitch> out;
    for (const auto& item : items_) out.push_back(item.info);
    return out;
}

}  // namespace sb::pc
