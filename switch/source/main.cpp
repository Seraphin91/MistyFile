// MistyFile — app Switch (homebrew .nro).
//
// Mêmes écrans que l'app PC (dessinés par le processeur, voir ui/soft_render) :
//  - à gauche : Les jeux, Ajouter un jeu, Connexion au PC, Copies de sécurité, Journal, Paramètres ;
//  - la connexion au PC (association avec code la 1re fois, puis liaison chiffrée) et le
//    pilotage sont dans remote/switch_app ; ici, ce qui dépend de la console :
//    écran, manette, écran tactile, clavier, réseau, saves (backend.cpp).

#include <switch.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "backend.hpp"
#include "crypto.hpp"
#include "http1.hpp"
#include "https_nx.hpp"
#include "i18n.hpp"
#include "imgui.h"
#include "net.hpp"
#include "nx_fs.hpp"
#include "nx_sound.hpp"
#include "nx_titles.hpp"
#include "soft_render.hpp"
#include "switch_app.hpp"
#include "widgets.hpp"

namespace {

constexpr const char* kVersion = "1.0.0";
constexpr int kWidth = 1280;
constexpr int kHeight = 720;
constexpr float kFontSize = 21.0f;

// ================================================================= Services système

struct Services {
    std::string error;
    bool account = false, ns = false, pmdmnt = false, pminfo = false, sockets = false, pl = false, nifm = false;

    bool init() {
        Result rc = accountInitialize(AccountServiceType_Administrator);
        if (R_FAILED(rc)) rc = accountInitialize(AccountServiceType_System);
        if (R_FAILED(rc)) return fail(sb::tr("Account service unavailable"), rc);
        account = true;
        if (R_FAILED(rc = nsInitialize())) return fail(sb::tr("ns service unavailable"), rc);
        ns = true;
        pmdmnt = R_SUCCEEDED(pmdmntInitialize());
        pminfo = R_SUCCEEDED(pminfoInitialize());
        nifm = R_SUCCEEDED(nifmInitialize(NifmServiceType_User));
        // Grands tampons TCP : les transferts ne sont pas freinés par la latence du Wi-Fi.
        SocketInitConfig net = *socketGetDefaultInitConfig();
        net.tcp_tx_buf_size = 0x20000;
        net.tcp_rx_buf_size = 0x20000;
        net.tcp_tx_buf_max_size = 0x100000;
        net.tcp_rx_buf_max_size = 0x100000;
        net.sb_efficiency = 4;
        if (R_FAILED(socketInitialize(&net)) && R_FAILED(rc = socketInitializeDefault())) {
            return fail(sb::tr("Network unavailable"), rc);
        }
        sockets = true;
        return true;
    }
    bool initFont() {
        pl = R_SUCCEEDED(plInitialize(PlServiceType_User));
        return pl;
    }
    bool fail(const char* what, Result rc) {
        char buf[16];
        std::snprintf(buf, sizeof(buf), " (0x%X).", static_cast<unsigned>(rc));
        error = std::string(what) + buf;
        return false;
    }
    ~Services() {
        nx::tlsExit();  // avant les sockets
        if (sockets) socketExit();
        if (nifm) nifmExit();
        if (pminfo) pminfoExit();
        if (pmdmnt) pmdmntExit();
        if (ns) nsExit();
        if (account) accountExit();
        if (pl) plExit();
    }
};

// ================================================================= Écran

class Screen {
public:
    bool init() {
        if (R_FAILED(framebufferCreate(&fb_, nwindowGetDefault(), kWidth, kHeight, PIXEL_FORMAT_RGBA_8888, 2))) {
            return false;
        }
        framebufferMakeLinear(&fb_);
        ready_ = true;
        last_ = std::chrono::steady_clock::now();
        return true;
    }
    ~Screen() {
        if (ready_) framebufferClose(&fb_);
    }

    sb::ui::SoftRenderer& renderer() { return soft_; }

    // Une image complète : ImGui, puis dessin dans l'écran de la console.
    void frame(const std::function<void()>& draw) {
        ImGuiIO& io = ImGui::GetIO();
        const auto now = std::chrono::steady_clock::now();
        io.DeltaTime = std::max(0.001f, std::chrono::duration<float>(now - last_).count());
        last_ = now;
        ImGui::NewFrame();
        draw();
        ImGui::Render();
        if (!ready_) return;
        u32 strideBytes = 0;
        auto* px = static_cast<uint32_t*>(framebufferBegin(&fb_, &strideBytes));
        const int stride = static_cast<int>(strideBytes / 4);
        for (int y = 0; y < kHeight; ++y) std::fill(px + y * stride, px + y * stride + kWidth, sb::ui::col::kBg);
        soft_.render(ImGui::GetDrawData(), px, kWidth, kHeight, stride);
        framebufferEnd(&fb_);
    }

private:
    Framebuffer fb_{};
    bool ready_ = false;
    sb::ui::SoftRenderer soft_;
    std::chrono::steady_clock::time_point last_;
};

// ================================================================= Manette et écran tactile

class Input {
public:
    void init() {
        padConfigureInput(1, HidNpadStyleSet_NpadStandard);
        padInitializeDefault(&pad_);
        hidInitializeTouchScreen();
    }

    // Renvoie les boutons qui viennent d'être appuyés.
    u64 update() {
        padUpdate(&pad_);
        const u64 held = padGetButtons(&pad_);
        const u64 down = padGetButtonsDown(&pad_);
        ImGuiIO& io = ImGui::GetIO();
        struct Map {
            u64 buttons;
            ImGuiKey key;
        };
        static const Map kMap[] = {
            {HidNpadButton_A, ImGuiKey_GamepadFaceDown},  // A : valider
            {HidNpadButton_X, ImGuiKey_GamepadFaceUp},
            {HidNpadButton_Y, ImGuiKey_GamepadFaceLeft},
            {HidNpadButton_L, ImGuiKey_GamepadL1},
            {HidNpadButton_R, ImGuiKey_GamepadR1},
            {HidNpadButton_ZL, ImGuiKey_GamepadL2},
            {HidNpadButton_ZR, ImGuiKey_GamepadR2},
        };
        for (const auto& m : kMap) io.AddKeyEvent(m.key, (held & m.buttons) != 0);
        // Croix ou stick gauche : une seule direction à la fois (voir DirectionFilter).
        unsigned dirs = 0;
        if (held & (HidNpadButton_Up | HidNpadButton_StickLUp)) dirs |= sb::ui::kDirUp;
        if (held & (HidNpadButton_Down | HidNpadButton_StickLDown)) dirs |= sb::ui::kDirDown;
        if (held & (HidNpadButton_Left | HidNpadButton_StickLLeft)) dirs |= sb::ui::kDirLeft;
        if (held & (HidNpadButton_Right | HidNpadButton_StickLRight)) dirs |= sb::ui::kDirRight;
        dirs = directions_.update(dirs);
        io.AddKeyEvent(ImGuiKey_GamepadDpadUp, (dirs & sb::ui::kDirUp) != 0);
        io.AddKeyEvent(ImGuiKey_GamepadDpadDown, (dirs & sb::ui::kDirDown) != 0);
        io.AddKeyEvent(ImGuiKey_GamepadDpadLeft, (dirs & sb::ui::kDirLeft) != 0);
        io.AddKeyEvent(ImGuiKey_GamepadDpadRight, (dirs & sb::ui::kDirRight) != 0);
        // B : retour, géré par les écrans (pas par ImGui, qui enlèverait le curseur).
        if (down & HidNpadButton_B) sb::ui::buttons().back = true;

        HidTouchScreenState touch{};
        if (hidGetTouchScreenStates(&touch, 1) && touch.count > 0) {
            io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
            io.AddMousePosEvent(static_cast<float>(touch.touches[0].x), static_cast<float>(touch.touches[0].y));
            if (!touching_) io.AddMouseButtonEvent(0, true);
            touching_ = true;
        } else if (touching_) {
            io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
            io.AddMouseButtonEvent(0, false);
            touching_ = false;
        }
        return down;
    }

private:
    PadState pad_{};
    sb::ui::DirectionFilter directions_;
    bool touching_ = false;
};

// ================================================================= Console -> app

class NxHost : public sb::remote::SwitchHost {
public:
    NxHost(nx::SwitchBackend& backend, std::string name, Screen& screen)
        : backend_(backend), name_(std::move(name)), screen_(screen) {}

    void setApp(sb::remote::SwitchApp* app) { app_ = app; }
    bool exitRequested() const { return exitRequested_; }

    sb::agent::Backend& backend() override { return backend_; }
    std::string deviceName() override { return name_; }

    std::string loadText(const std::string& name) override { return nx::readTextFile(nx::kAppDir + "/" + name); }
    bool saveText(const std::string& name, const std::string& text) override {
        // Écrit à côté puis remplace : un fichier à moitié écrit ne remplace jamais le bon.
        const std::string path = nx::kAppDir + "/" + name;
        const std::string tmp = path + ".tmp";
        if (!nx::writeTextFile(tmp, text)) return false;
        std::remove(path.c_str());
        return std::rename(tmp.c_str(), path.c_str()) == 0;
    }
    bool removeFile(const std::string& name) override {
        return std::remove((nx::kAppDir + "/" + name).c_str()) == 0;
    }

    std::vector<std::string> broadcastTargets() override {
        std::vector<std::string> out = {"255.255.255.255"};
        u32 ip = 0, mask = 0, gateway = 0, dns1 = 0, dns2 = 0;
        if (R_SUCCEEDED(nifmGetCurrentIpConfigInfo(&ip, &mask, &gateway, &dns1, &dns2)) && ip != 0) {
            in_addr broadcast{};
            broadcast.s_addr = ip | ~mask;  // adresses en ordre réseau
            char text[INET_ADDRSTRLEN] = {};
            if (inet_ntop(AF_INET, &broadcast, text, sizeof(text))) out.push_back(text);
        }
        return out;
    }

    bool askIp(const std::string& initial, std::string& out) override {
        SwkbdConfig kbd;
        if (R_FAILED(swkbdCreate(&kbd, 0))) return false;
        swkbdConfigMakePresetDefault(&kbd);
        swkbdConfigSetType(&kbd, SwkbdType_NumPad);
        swkbdConfigSetLeftOptionalSymbolKey(&kbd, ".");
        swkbdConfigSetHeaderText(&kbd, sb::tr("PC IP address (shown in the PC app's settings)"));
        swkbdConfigSetGuideText(&kbd, sb::tr("e.g. 192.168.1.20"));
        swkbdConfigSetInitialText(&kbd, initial.c_str());
        swkbdConfigSetStringLenMax(&kbd, 15);
        char buf[32] = {};
        const Result rc = swkbdShow(&kbd, buf, sizeof(buf));
        swkbdClose(&kbd);
        if (R_FAILED(rc)) return false;
        out = buf;
        return true;
    }

    bool askCode(const std::string& header, const std::string& guide, std::string& out) override {
        SwkbdConfig kbd;
        if (R_FAILED(swkbdCreate(&kbd, 0))) return false;
        swkbdConfigMakePresetDefault(&kbd);
        swkbdConfigSetType(&kbd, SwkbdType_NumPad);
        swkbdConfigSetHeaderText(&kbd, header.c_str());
        swkbdConfigSetSubText(&kbd, sb::tr("The code is shown in the MistyFile app on the PC."));
        swkbdConfigSetGuideText(&kbd, guide.c_str());
        swkbdConfigSetStringLenMin(&kbd, 6);
        swkbdConfigSetStringLenMax(&kbd, 6);
        char buf[16] = {};
        const Result rc = swkbdShow(&kbd, buf, sizeof(buf));
        swkbdClose(&kbd);
        if (R_FAILED(rc)) return false;
        out = buf;
        return true;
    }

    bool hasKeyboard() const override { return true; }
    bool keyboard(const std::string& title, const std::string& initial, std::string& out) override {
        SwkbdConfig kbd;
        if (R_FAILED(swkbdCreate(&kbd, 0))) return false;
        swkbdConfigMakePresetDefault(&kbd);
        swkbdConfigSetHeaderText(&kbd, title.c_str());
        swkbdConfigSetInitialText(&kbd, initial.c_str());
        swkbdConfigSetStringLenMax(&kbd, 500);
        std::vector<char> buf(2048, '\0');
        const Result rc = swkbdShow(&kbd, buf.data(), buf.size());
        swkbdClose(&kbd);
        if (R_FAILED(rc)) return false;
        out = buf.data();
        return true;
    }

    // Pendant un transfert (la boucle principale attend) : on redessine quand même.
    void renderFrame() override {
        if (!appletMainLoop()) exitRequested_ = true;  // quittera après le transfert
        if (app_) screen_.frame([this] { app_->draw(); });
    }
    void setKeepAwake(bool on) override { appletSetAutoSleepDisabled(on); }
    void setBackupsToKeep(int n) override { nx::setBackupsToKeep(static_cast<size_t>(n)); }
    void setGameBackups(const std::map<std::string, int>& byLocation) override {
        std::map<std::string, size_t> counts;
        for (const auto& [key, n] : byLocation) counts[key] = static_cast<size_t>(std::max(n, 0));
        nx::setGameBackups(std::move(counts));
    }

    // Fichiers de passage du mode Google Drive (zips) : un dossier à nous, vidé une fois par
    // lancement de ce qu'une session coupée a pu laisser.
    std::string tempDir() override {
        const std::string dir = nx::kAppDir + "/drive-tmp";
        if (!tempReady_) {
            std::string err;
            tempReady_ = nx::mkdirs(dir) && nx::removeContents(dir, err);
        }
        return tempReady_ ? dir : std::string();
    }

    // Numéro de série de la console : propre à elle, jamais écrit par MistyFile sur la carte SD.
    // Sert seulement à tirer la clé qui chiffre le compte Google gardé sur la carte.
    bool deviceSecret(std::string& out) override {
        if (R_FAILED(setsysInitialize())) return false;
        SetSysSerialNumber serial{};
        const Result rc = setsysGetSerialNumber(&serial);
        setsysExit();
        if (R_FAILED(rc)) return false;
        out.assign(serial.number, strnlen(serial.number, sizeof(serial.number)));
        sb::crypto::wipe(serial.number, sizeof(serial.number));
        return !out.empty();
    }

    ImTextureID createTexture(int w, int h, const uint8_t* rgba) override {
        return sb::ui::SoftRenderer::createTexture(w, h, rgba);
    }
    void destroyTexture(ImTextureID id) override { sb::ui::SoftRenderer::destroyTexture(id); }

private:
    nx::SwitchBackend& backend_;
    std::string name_;
    Screen& screen_;
    sb::remote::SwitchApp* app_ = nullptr;
    bool exitRequested_ = false;
    bool tempReady_ = false;
};

// ================================================================= Copies de sécurité

// "2026-12-06_22-15-03" -> date dans le format de la langue ("2026-12-06 22:15", "06/12/2026 22:15").
std::string prettyDate(const std::string& stamp) {
    if (stamp.size() < 16 || stamp[4] != '-' || stamp[10] != '_') return stamp;
    return sb::i18n::date(stamp.substr(8, 2) + "/" + stamp.substr(5, 2) + "/" + stamp.substr(0, 4) + " " +
                          stamp.substr(11, 2) + ":" + stamp.substr(14, 2));
}

// Page "Copies de sécurité" : avant chaque remplacement d'une save, l'ancienne est gardée
// sur la carte SD ; on peut la remettre ici, même sans PC.
class BackupsPage {
public:
    BackupsPage(const std::vector<nx::UserInfo>& users, nx::SwitchBackend& backend, sb::remote::SwitchApp& app)
        : users_(users), backend_(backend), app_(app) {}

    void draw() {
        using namespace sb::ui;
        // Liste relue à chaque arrivée sur la page.
        const int frame = ImGui::GetFrameCount();
        if (frame - lastFrame_ > 2) {
            sets_ = nx::listBackups(users_);
            open_ = -1;
        }
        lastFrame_ = frame;

        if (open_ >= 0 && open_ < static_cast<int>(sets_.size())) return drawSet(sets_[static_cast<size_t>(open_)]);
        open_ = -1;
        bigTitle(sb::tr("Backups"), 1.45f);
        textDim(sb::tr("Before replacing a save, MistyFile keeps the old one on the SD card (see Settings). Choose a game to restore one, even without the PC."));
        spacing(0.6f);
        if (sets_.empty()) {
            textDim(sb::tr("No backups yet."));
            return;
        }
        for (size_t i = 0; i < sets_.size(); ++i) {
            const auto& set = sets_[i];
            const std::string id = "##set" + std::to_string(i);
            const std::string count = sb::trn("{0} backup", "{0} backups", set.copies.size());
            const std::string latest = set.copies.empty() ? "" : sb::trf("Latest: {0}", prettyDate(set.copies.front()));
            if (listRowSub(id.c_str(), set.label, latest, count)) {
                open_ = static_cast<int>(i);
                focusNext();
            }
        }
    }

private:
    void drawSet(const nx::BackupSet& set) {
        using namespace sb::ui;
        bigTitle(set.label, 1.45f);
        textDim(sb::tr("Choose the backup to restore. The current save data is kept as a backup first, so it is not lost."));
        spacing(0.6f);
        if (listRow("##back", sb::tr("Back to the list"), "", col::kValue)) {
            open_ = -1;
            focusNext();
            return;
        }
        spacing(0.4f);
        for (size_t i = 0; i < set.copies.size(); ++i) {
            const std::string& copy = set.copies[i];
            const std::string id = "##copy" + std::to_string(i);
            if (!listRow(id.c_str(), prettyDate(copy), i == 0 ? sb::tr("most recent") : "", col::kTextDim)) continue;
            const nx::BackupSet chosen = set;
            app_.screens().confirm(sb::tr("Restore this backup?"),
                                   sb::trf("\"{0}\": the current save data will be replaced by the backup from {1}. It is kept as a backup first.",
                                           set.label, prettyDate(copy)),
                                   sb::tr("Restore this backup"), [this, chosen, copy] { restore(chosen, copy); }, true);
        }
    }

    void restore(const nx::BackupSet& set, const std::string& copy) {
        // Une copie avec Google Drive utilise les saves en ce moment : jamais deux à la fois.
        std::unique_lock<std::mutex> lock;
        if (!app_.backendFree(lock)) {
            app_.screens().message(sb::tr("Transfer in progress…"), sb::tr("Transfer in progress, please wait."));
            return;
        }
        if (backend_.isBusy(set.loc)) {
            app_.screens().message(sb::tr("Game running"), sb::tr("Close the game completely (HOME, then X), then try again."));
            return;
        }
        std::string note, err;
        if (nx::restoreBackup(set, copy, note, err)) {
            app_.log(sb::trf("Backup from {0} restored: {1}", prettyDate(copy), set.label));
            app_.screens().message(sb::tr("Backup restored"), note.empty() ? std::string(sb::tr("The backup was restored.")) : note);
        } else {
            app_.log(sb::trf("Restore failed: {0}", err));
            app_.screens().message(sb::tr("Restore failed"), err);
        }
        lastFrame_ = -100;  // relit la liste
    }

    const std::vector<nx::UserInfo>& users_;
    nx::SwitchBackend& backend_;
    sb::remote::SwitchApp& app_;
    std::vector<nx::BackupSet> sets_;
    int open_ = -1;
    int lastFrame_ = -100;
};

// ================================================================= Lancement

// Anciens noms (SaveBridge 0.1 / 0.2, NimbusNX 0.3) : on reprend leur dossier (copies de sécurité, PC associés).
void migrateOldFolder() {
    for (const char* old : {"sdmc:/config/NimbusNX", "sdmc:/config/SaveBridge"}) {
        if (nx::isDirectory(old) && !nx::pathExists(nx::kAppDir)) nx::movePath(old, nx::kAppDir);
    }
}

// Langue choisie (lang= dans settings.txt) dès le lancement : les premiers textes sont déjà traduits.
void loadLanguage() {
    const std::string text = "\n" + nx::readTextFile(nx::kAppDir + "/settings.txt");
    const size_t at = text.find("\nlang=");
    if (at == std::string::npos) return;
    const size_t from = at + 6;
    const size_t end = text.find_first_of("\r\n", from);
    sb::i18n::setLanguage(sb::i18n::normalize(text.substr(from, end == std::string::npos ? end : end - from)));
}

// Le rendu est préparé avant d'ajouter la police : l'image des polices est créée dès l'ajout,
// et doit l'être directement au format du rendu (Alpha8).
void setupImGui(Services& services, sb::ui::SoftRenderer& renderer) {
    ImGui::CreateContext();
    renderer.init();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.DisplaySize = ImVec2(static_cast<float>(kWidth), static_cast<float>(kHeight));
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    ImGui::GetStyle().FontSizeBase = kFontSize;

    ImFont* font = nullptr;
    PlFontData data{};
    if (services.initFont() && R_SUCCEEDED(plGetSharedFontByType(&data, PlSharedFontType_Standard))) {
        ImFontConfig cfg;
        cfg.FontDataOwnedByAtlas = false;  // la police appartient au système
        cfg.OversampleH = cfg.OversampleV = 1;
        cfg.PixelSnapH = true;
        font = io.Fonts->AddFontFromMemoryTTF(data.address, static_cast<int>(data.size), kFontSize, &cfg);
    }
    if (!font) font = io.Fonts->AddFontDefault();
    io.FontDefault = font;
    sb::ui::setup(sb::ui::Device::Switch, font, font);
}

// Reprise après la veille ou le menu HOME (appelé dans appletMainLoop, même thread).
bool g_resumed = false;
void onAppletHook(AppletHookType hook, void* /*param*/) {
    if (hook == AppletHookType_OnResume) g_resumed = true;
    if (hook == AppletHookType_OnFocusState && appletGetFocusState() == AppletFocusState_InFocus) g_resumed = true;
}

// Écran d'erreur au démarrage (service indisponible...) : + pour quitter.
void showFatal(Screen& screen, Input& input, const std::string& text) {
    while (appletMainLoop()) {
        if (input.update() & HidNpadButton_Plus) return;
        screen.frame([&] {
            const ImGuiViewport* vp = ImGui::GetMainViewport();
            ImGui::SetNextWindowPos(vp->Pos);
            ImGui::SetNextWindowSize(vp->Size);
            ImGui::Begin("##fatal", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground);
            ImGui::SetCursorPos(ImVec2(80, 80));
            sb::ui::bigTitle(std::string("MistyFile ") + kVersion, 1.45f);
            ImGui::SetCursorPosX(80);
            sb::ui::textColored(sb::ui::col::kRed, text);
            ImGui::SetCursorPosX(80);
            sb::ui::textDim(sb::tr("Press + to exit."));
            ImGui::End();
        });
    }
}

void run() {
    Services services;
    Screen screen;
    Input input;
    input.init();
    const bool servicesOk = services.init();
    loadLanguage();
    setupImGui(services, screen.renderer());
    if (!screen.init()) {
        screen.renderer().shutdown();
        ImGui::DestroyContext();
        return;
    }

    struct Cleanup {
        Screen& screen;
        ~Cleanup() {
            screen.renderer().shutdown();
            ImGui::DestroyContext();
        }
    } cleanup{screen};

    if (!servicesOk) return showFatal(screen, input, services.error);

    // Sons de l'interface : sans service audio, l'app marche en silence.
    nx::SoundPlayer sound;
    if (sound.init()) sb::ui::setSoundPlayer([&sound](sb::ui::Sound s) { sound.play(s); });
    struct SoundOff {
        ~SoundOff() { sb::ui::setSoundPlayer(nullptr); }  // avant la fin du lecteur
    } soundOff;

    migrateOldFolder();
    nx::mkdirs(nx::kBackupDir);
    nx::mkdirs(nx::kTmpDir);

    const std::vector<nx::UserInfo> users = nx::listUsers();
    nx::SwitchBackend backend(users);
    NxHost host(backend, users.empty() ? std::string("Switch") : sb::trf("{0}'s Switch", users.front().name), screen);

    sb::remote::SwitchAppOptions options;
    options.version = kVersion;
    // Mode Google Drive : HTTPS par le service TLS de la console (certificats de son magasin).
    options.http = std::make_shared<sb::http::Http1Client>(std::string("MistyFile/") + kVersion, nx::tlsConnect);
    sb::remote::SwitchApp app(host, options);
    host.setApp(&app);
    nx::setProgressHook([&app](const std::string& label) { return app.progressFor(label); });

    BackupsPage backups(users, backend, app);
    app.addPage({"backups", sb::N_("Backups"), sb::ui::Glyph::Backup, [&backups] { backups.draw(); }, true});
    if (!app.start()) {
        nx::setProgressHook(nullptr);
        host.setApp(nullptr);
        return showFatal(screen, input, sb::tr("System random generator unavailable: unable to secure the connection."));
    }

    // Sortie de veille (ou retour du menu HOME) : la liaison avec le PC a pu mourir sans prévenir.
    appletSetRestartMessageEnabled(true);  // AppletMessage_Resume après la veille (ignoré si indisponible)
    AppletHookCookie resumeHook;
    appletHook(&resumeHook, onAppletHook, nullptr);

    bool quit = false;
    bool askedQuit = false;
    while (!quit && !host.exitRequested() && appletMainLoop()) {
        if (g_resumed) {
            g_resumed = false;
            app.onResume();
        }
        const u64 down = input.update();
        const bool copying = app.copying();
        if (!copying) askedQuit = false;
        if ((down & HidNpadButton_Plus) && !app.transferring()) {
            if (!copying) {
                quit = true;
            } else if (!askedQuit) {
                // Une copie est en cours (avec le PC ou Google Drive) : on demande avant de couper.
                askedQuit = true;
                app.screens().confirm(sb::tr("Quit now?"),
                                      sb::tr("A copy is in progress. If you quit, it is cancelled and the save data is not damaged."),
                                      sb::tr("Quit"), [&quit] { quit = true; }, true);
            }
        }
        app.update();
        screen.frame([&] { app.draw(); });
    }
    appletUnhook(&resumeHook);
    app.disconnect();
    appletSetAutoSleepDisabled(false);
    nx::setProgressHook(nullptr);
    host.setApp(nullptr);
}

// ================================================================= Diagnostic des plantages
// Une vérification interne qui échoue (assert, y compris celles d'ImGui), une erreur que rien
// n'a rattrapée ou une exception du processeur (accès mémoire invalide...) arrête l'app. Avant,
// on note où dans sdmc:/config/MistyFile/crash.txt, pour pouvoir corriger sans console de
// débogage. Les adresses « +0x... » sont relatives au début du code : elles se retrouvent dans
// le MistyFile.elf de la même compilation (aarch64-none-elf-addr2line -f -C -e MistyFile.elf).

// Écrit directement par le service de la carte SD : ni malloc ni stdio, qui peuvent être
// abîmés au moment du plantage.
void writeCrash(const char* text) {
    FsFileSystem* fs = fsdevGetDeviceFileSystem("sdmc");
    if (!fs) return;
    const char* path = "/config/MistyFile/crash.txt";
    const s64 size = static_cast<s64>(std::strlen(text));
    fsFsDeleteFile(fs, path);
    if (R_FAILED(fsFsCreateFile(fs, path, size, 0))) return;
    FsFile f;
    if (R_FAILED(fsFsOpenFile(fs, path, FsOpenMode_Write, &f))) return;
    fsFileWrite(&f, 0, text, static_cast<u64>(size), FsWriteOption_Flush);
    fsFileClose(&f);
}

// Date et heure, sans allocation.
void crashTime(char* out, size_t size) {
    const time_t now = std::time(nullptr);
    struct tm t {};
    if (!localtime_r(&now, &t) || std::strftime(out, size, "%Y-%m-%d %H:%M:%S", &t) == 0) out[0] = '\0';
}

void onTerminate() {
    char buf[768], when[32];
    crashTime(when, sizeof(when));
    std::string what = "unknown";
    try {
        if (std::exception_ptr e = std::current_exception()) std::rethrow_exception(e);
        what = "std::terminate without exception";
    } catch (const std::exception& e) {
        what = e.what();
    } catch (...) {
    }
    std::snprintf(buf, sizeof(buf), "MistyFile %s, %s\nUncaught exception: %s\n", kVersion, when, what.c_str());
    writeCrash(buf);
    std::abort();
}

}  // namespace

extern "C" {

void __assert_func(const char* file, int line, const char* func, const char* expr) {
    char buf[1024], when[32];
    crashTime(when, sizeof(when));
    std::snprintf(buf, sizeof(buf), "MistyFile %s, %s\nAssertion failed: %s\n%s:%d\n%s\n", kVersion, when,
                  expr ? expr : "", file ? file : "", line, func ? func : "");
    writeCrash(buf);
    std::abort();
}

// Exception du processeur : libnx appelle ce gestionnaire sur sa propre pile, puis arrête l'app
// comme avant (svcBreak, rapport d'Atmosphère) quand il rend la main.
alignas(16) u8 __nx_exception_stack[0x8000];
u64 __nx_exception_stack_size = sizeof(__nx_exception_stack);
extern char __rodata_start[];  // fin du code

void __libnx_exception_handler(ThreadExceptionDump* ctx) {
    // Début du code : la zone mémoire qui contient ce gestionnaire commence là où l'app est
    // chargée (__start__ de libnx est un symbole absolu, il vaudrait 0 ici).
    u64 base = 0;
    u64 end = reinterpret_cast<u64>(__rodata_start);
    {
        MemoryInfo code{};
        u32 info = 0;
        if (R_SUCCEEDED(svcQueryMemory(&code, &info, reinterpret_cast<u64>(&__libnx_exception_handler)))) {
            base = code.addr;
            end = std::min(end, code.addr + code.size);
        }
    }
    static char buf[4096];
    size_t n = 0;
    auto put = [&](const char* fmt, auto... args) {
        if (n + 1 >= sizeof(buf)) return;
        const int k = std::snprintf(buf + n, sizeof(buf) - n, fmt, args...);
        if (k > 0) n = std::min(sizeof(buf) - 1, n + static_cast<size_t>(k));
    };
    auto addr = [&](const char* name, u64 a) {
        if (a >= base && a < end) put("%s +0x%llx\n", name, static_cast<unsigned long long>(a - base));
        else put("%s 0x%llx\n", name, static_cast<unsigned long long>(a));
    };
    char when[32];
    crashTime(when, sizeof(when));
    put("MistyFile %s, %s\nCPU exception 0x%x, esr 0x%x, far 0x%llx\ncode 0x%llx-0x%llx rodata 0x%llx\n", kVersion,
        when, ctx->error_desc, ctx->esr, static_cast<unsigned long long>(ctx->far.x),
        static_cast<unsigned long long>(base), static_cast<unsigned long long>(end),
        static_cast<unsigned long long>(reinterpret_cast<u64>(__rodata_start)));
    addr("pc", ctx->pc.x);
    addr("lr", ctx->lr.x);
    put("sp 0x%llx fp 0x%llx\n", static_cast<unsigned long long>(ctx->sp.x), static_cast<unsigned long long>(ctx->fp.x));
    for (int i = 0; i < 29; ++i) {
        put("x%d 0x%llx%s", i, static_cast<unsigned long long>(ctx->cpu_gprs[i].x), i % 4 == 3 || i == 28 ? "\n" : "  ");
    }
    // Pile : les valeurs qui tombent dans le code sont des adresses de retour (la suite des appels).
    MemoryInfo mi{};
    u32 pageInfo = 0;
    const u64 sp = ctx->sp.x;
    if (R_SUCCEEDED(svcQueryMemory(&mi, &pageInfo, sp)) && (mi.perm & Perm_R) && mi.addr + mi.size > sp) {
        const u64 top = std::min<u64>(mi.addr + mi.size, sp + 0x20000);
        put("stack");
        int found = 0;
        for (u64 p = sp & ~u64{7}; p + 8 <= top && found < 80; p += 8) {
            const u64 v = *reinterpret_cast<const u64*>(p);
            if (v >= base && v < end) {
                put(" +0x%llx", static_cast<unsigned long long>(v - base));
                ++found;
            }
        }
        put("\n");
    }
    writeCrash(buf);
}

}  // extern "C"

int main(int /*argc*/, char** /*argv*/) {
    std::set_terminate(onTerminate);
    run();
    return 0;
}
