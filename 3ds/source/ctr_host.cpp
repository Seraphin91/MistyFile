#include "ctr_host.hpp"

#include <arpa/inet.h>
#include <malloc.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <algorithm>
#include <cstdio>

#include "crypto.hpp"
#include "ctr_fs.hpp"
#include "ds_media.hpp"
#include "i18n.hpp"

namespace ctr {
namespace {

constexpr u32 kSocketMemory = 1024 * 1024;  // multiple de 4 Ko, aligné sur 4 Ko
constexpr u64 kRetryMs = 2000;

// Clavier de la console : volumineux, donc jamais sur la pile.
std::unique_ptr<SwkbdState> keyboardOf(SwkbdType type, int maxLength) {
    auto kbd = std::make_unique<SwkbdState>();
    swkbdInit(kbd.get(), type, 2, maxLength);
    swkbdSetFeatures(kbd.get(), SWKBD_ALLOW_HOME | SWKBD_ALLOW_POWER | SWKBD_DEFAULT_QWERTY);
    swkbdSetButton(kbd.get(), SWKBD_BUTTON_LEFT, sb::tr("Cancel"), false);
    swkbdSetButton(kbd.get(), SWKBD_BUTTON_RIGHT, "OK", true);
    return kbd;
}

}  // namespace

// ---------------------------------------------------------------- Réseau

bool Network::connected() {
    u32 status = 0;
    return R_FAILED(ACU_GetWifiStatus(&status)) || status != 0;
}

bool Network::open() {
    if (!buffer_) buffer_ = static_cast<u32*>(memalign(0x1000, kSocketMemory));
    ready_ = buffer_ && R_SUCCEEDED(socInit(buffer_, kSocketMemory));
    nextTry_ = osGetTime() + kRetryMs;
    return ready_;
}

void Network::stop() {
    if (ready_) socExit();
    ready_ = false;
    if (buffer_) free(buffer_);
    buffer_ = nullptr;
}

void Network::poll(bool idle) {
    if (stale_ && idle) {
        stale_ = false;
        if (ready_) socExit();
        ready_ = false;
        nextTry_ = 0;
    }
    if (!ready_ && osGetTime() >= nextTry_) open();
}

// ---------------------------------------------------------------- Services

bool Services::start(std::string& err) {
    cfg_ = R_SUCCEEDED(cfguInit());
    u8 language = CFG_LANGUAGE_EN;
    if (cfg_ && R_SUCCEEDED(CFGU_GetSystemLanguage(&language))) language_ = language;
    ac_ = R_SUCCEEDED(acInit());
    ssl_ = R_SUCCEEDED(sslcInit(0));  // hasard de la console (clés, jetons)
    am_ = R_SUCCEEDED(amInit());
    char code[16];
    const Result sd = openCard();
    if (R_FAILED(sd)) {
        std::snprintf(code, sizeof(code), "0x%08lX", static_cast<unsigned long>(sd));
        err = sb::trf("{0} (error {1})", sb::tr("SD card unavailable"), std::string(code));
        return false;
    }
    if (!am_ || !ssl_) {
        err = sb::tr("3DS services unavailable");
        return false;
    }
    return true;
}

Services::~Services() {
    card().close();
    if (am_) amExit();
    if (ssl_) sslcExit();
    if (ac_) acExit();
    if (cfg_) cfguExit();
}

std::string Services::deviceName() const {
    u16 name[0x1C / 2 + 1] = {};  // pseudo de la console : 10 caractères
    constexpr u32 kUserName = 0x000A0000;
    if (!cfg_ || R_FAILED(CFGU_GetConfigInfoBlk2(0x1C, kUserName, name)) || name[0] == 0) return "3DS";
    return sb::trf("{0}'s Switch", sb::dsmedia::utf16ToUtf8(name, 10));
}

// ---------------------------------------------------------------- Fichiers

std::string CtrHost::loadText(const std::string& name) { return readText(kAppDir + "/" + name); }
bool CtrHost::saveText(const std::string& name, const std::string& text) { return writeText(kAppDir + "/" + name, text); }
bool CtrHost::removeFile(const std::string& name) {
    card().removeFile(kAppDir + "/" + name + ".new");  // reste d'une écriture coupée
    return card().removeFile(kAppDir + "/" + name);
}

// Fichiers de passage du mode Google Drive (zips) : un dossier à nous, vidé une fois par lancement
// de ce qu'une session coupée a pu laisser.
std::string CtrHost::tempDir() {
    const std::string dir = kAppDir + "/drive-tmp";
    if (!tempReady_) {
        std::string err;
        tempReady_ = card().makeDirs(dir) && card().removeContents(dir, err);
    }
    return tempReady_ ? "sdmc:" + dir : std::string();
}

// Identifiant propre à la console : jamais écrit par MistyFile sur la carte SD. Sert seulement à
// tirer la clé qui chiffre le compte Google gardé sur la carte.
bool CtrHost::deviceSecret(std::string& out) {
    constexpr u32 kSalt = 0x4D46;  // propre à MistyFile
    u64 hash = 0;
    if (R_FAILED(CFGU_GenHashConsoleUnique(kSalt, &hash)) || hash == 0) return false;
    char text[24];
    std::snprintf(text, sizeof(text), "3ds:%08lX%08lX", static_cast<unsigned long>(hash >> 32),
                  static_cast<unsigned long>(hash & 0xFFFFFFFFu));
    out = text;
    sb::crypto::wipe(text, sizeof(text));
    return true;
}

// Dossiers habituels des jeux DS, leurs sous-dossiers directs (un par région, par exemple), et le
// dossier "saves" que TWiLight Menu++ crée à côté des ROM.
std::vector<std::string> CtrHost::ndsFolders() {
    constexpr size_t kMax = 48;
    std::vector<std::string> out;
    const auto add = [&out](const std::string& dir) {
        if (out.size() < kMax && card().isDir(dir)) out.push_back("sdmc:" + dir);
    };
    for (const char* base : {"/roms/nds", "/roms/ds", "/nds", "/games/nds", "/ds"}) {
        std::vector<DirItem> items;
        if (!card().list(base, items)) continue;
        out.push_back(std::string("sdmc:") + base);
        for (const auto& item : items) {
            if (!item.isDir) continue;
            const std::string dir = std::string(base) + "/" + item.name;
            add(dir);
            add(dir + "/saves");
        }
    }
    return out;
}

bool CtrHost::gameIcon(const sb::agent::Location& loc, sb::ui::IconImage& out) {
    int side = 0;
    if (!backend_.gameImage(loc, side, out.rgba)) return false;
    out.width = out.height = side;
    return true;
}

// ---------------------------------------------------------------- Réseau local

std::string CtrHost::networkProblem() {
    if (Network::connected()) return "";
    return sb::tr("The 3DS is not connected to the Internet: check its Wi-Fi (wireless communication on, and an access point set up in System Settings).");
}

std::vector<std::string> CtrHost::broadcastTargets() {
    std::vector<std::string> out = {"255.255.255.255"};
    in_addr ip{}, mask{}, broadcast{};
    char text[INET_ADDRSTRLEN] = {};
    if (SOCU_GetIPInfo(&ip, &mask, &broadcast) == 0 && broadcast.s_addr != 0 &&
        inet_ntop(AF_INET, &broadcast, text, sizeof(text)) && out.front() != text) {
        out.push_back(text);
    }
    return out;
}

// ---------------------------------------------------------------- Claviers

bool CtrHost::input(SwkbdState& kbd, const std::string& title, const std::string& text, size_t bytes, std::string& out) {
    if (aptShouldClose()) return false;  // la console ferme l'app : plus aucun clavier
    if (onPrompt) onPrompt(title, text);
    std::vector<char> buf(bytes + 1, '\0');
    const SwkbdButton button = swkbdInputText(&kbd, buf.data(), buf.size());
    if (button != SWKBD_BUTTON_RIGHT) return false;
    out = buf.data();
    return true;
}

bool CtrHost::askIp(const std::string& initial, std::string& out) {
    const auto kbd = keyboardOf(SWKBD_TYPE_NUMPAD, 15);
    swkbdSetNumpadKeys(kbd.get(), '.', 0);
    swkbdSetValidation(kbd.get(), SWKBD_NOTEMPTY_NOTBLANK, 0, 0);
    swkbdSetInitialText(kbd.get(), initial.c_str());
    const std::string guide = sb::tr("e.g. 192.168.1.20");
    swkbdSetHintText(kbd.get(), guide.c_str());
    return input(*kbd, sb::tr("PC IP address (shown in the PC app's settings)"), guide, 15, out);
}

bool CtrHost::askCode(const std::string& header, const std::string& guide, std::string& out) {
    const auto kbd = keyboardOf(SWKBD_TYPE_NUMPAD, 6);
    swkbdSetValidation(kbd.get(), SWKBD_FIXEDLEN, 0, 0);
    swkbdSetHintText(kbd.get(), guide.c_str());
    return input(*kbd, header, sb::tr("The code is shown in the MistyFile app on the PC."), 6, out);
}

bool CtrHost::keyboard(const std::string& title, const std::string& initial, std::string& out) {
    constexpr int kMax = 250;
    const auto kbd = keyboardOf(SWKBD_TYPE_WESTERN, kMax);
    swkbdSetInitialText(kbd.get(), initial.c_str());
    swkbdSetHintText(kbd.get(), title.c_str());
    return input(*kbd, title, initial, kMax * 3, out);
}

}  // namespace ctr
