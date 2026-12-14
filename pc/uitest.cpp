// Captures d'écran des interfaces, sans fenêtre : les vrais écrans (PC et Switch)
// tournent avec le vrai contrôleur du PC et une fausse Switch, sont dessinés par le
// rendu logiciel et enregistrés en PNG.
//
//   mistyfile-uitest <dossier de sortie>
//
// Mode Switch : l'app Switch (SwitchApp) se connecte au contrôleur du PC comme la
// vraie (dernière IP, connexion agent + contrôle) et on la pilote à la "manette".

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <set>
#include <thread>

#include "agent.hpp"
#include "cloud_model.hpp"
#include "control_server.hpp"
#include "controller.hpp"
#include "crypto.hpp"
#include "drive_list.hpp"
#include "drive_model.hpp"
#include "fake_backend.hpp"
#include "fake_google.hpp"
#include "fs_tree.hpp"
#include "google_page.hpp"
#include "i18n.hpp"
#include "icons.hpp"
#include "imgui.h"
#include "imgui_internal.h"  // curseur de la manette (NavCursorVisible)
#include "net.hpp"
#include "pc_util.hpp"
#include "png.hpp"
#include "png_write.hpp"
#include "screens.hpp"
#include "secure.hpp"
#include "soft_render.hpp"
#include "sound.hpp"
#include "switch_app.hpp"
#include "widgets.hpp"

using namespace sb;
namespace fs = std::filesystem;

namespace {

int g_failures = 0;
fs::path g_out;
// Textes raccourcis par « … » pendant les tests (langue | texte) : un texte de l'interface ne
// doit jamais l'être (les noms et chemins longs, si).
std::set<std::string> g_cut;
void noteCut(const std::string& text) { g_cut.insert(std::string(i18n::language()) + " | " + text); }

void check(bool ok, const std::string& what) {
    std::cout << (ok ? "  OK     " : "  ECHEC  ") << what << std::endl;
    if (!ok) ++g_failures;
}

void writeFile(const fs::path& path, const std::string& content) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << content;
}

void sleepMs(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

// Sons de l'interface (Switch) : notés ici au lieu d'être joués.
std::vector<ui::Sound> g_heard;
bool heard(ui::Sound s) { return std::find(g_heard.begin(), g_heard.end(), s) != g_heard.end(); }
std::string heardText() {
    static const char* const kNames[] = {"tic", "select", "retour", "bump", "termine", "erreur"};
    std::string out;
    for (ui::Sound s : g_heard) out += std::string(out.empty() ? "" : ", ") + kNames[static_cast<int>(s)];
    return " [" + out + "]";
}

// Sons calculés : courts, audibles sans saturer, et qui commencent et finissent à zéro.
void checkSoundShapes() {
    static const char* const kNames[] = {"tic", "select", "retour", "bump", "termine", "erreur"};
    for (int i = 0; i < ui::kSoundCount; ++i) {
        const std::vector<int16_t> pcm = ui::makeSound(static_cast<ui::Sound>(i));
        int peak = 0;
        for (int16_t v : pcm) peak = std::max(peak, std::abs(static_cast<int>(v)));
        const bool shortEnough = !pcm.empty() && pcm.size() <= static_cast<size_t>(ui::kSoundRate * 61 / 100);
        const bool edges = !pcm.empty() && std::abs(pcm.front()) < 200 && std::abs(pcm.back()) < 200;
        check(shortEnough && peak > 3000 && peak < 29000 && edges,
              std::string("son « ") + kNames[i] + " » : " + std::to_string(pcm.size() * 1000 / ui::kSoundRate) +
                  " ms, pic " + std::to_string(peak));
    }
}

// Image de jeu inventée : dégradé + disque, pour tester l'affichage des images.
std::string fakeIconJpeg(uint8_t r0, uint8_t g0, uint8_t b0, uint8_t r1, uint8_t g1, uint8_t b1) {
    pc::Image img;
    img.width = img.height = 256;
    img.rgba.resize(256 * 256 * 4);
    for (int y = 0; y < 256; ++y) {
        for (int x = 0; x < 256; ++x) {
            const float t = static_cast<float>(x + y) / 510.0f;
            const float dx = static_cast<float>(x) - 150.0f, dy = static_cast<float>(y) - 110.0f;
            const bool disc = dx * dx + dy * dy < 60.0f * 60.0f;
            uint8_t* p = &img.rgba[static_cast<size_t>(y * 256 + x) * 4];
            p[0] = disc ? 255 : static_cast<uint8_t>(r0 + (r1 - r0) * t);
            p[1] = disc ? 236 : static_cast<uint8_t>(g0 + (g1 - g0) * t);
            p[2] = disc ? 160 : static_cast<uint8_t>(b0 + (b1 - b0) * t);
            p[3] = 255;
        }
    }
    std::string jpeg, err;
    pc::encodeJpeg(img, jpeg, err);
    return jpeg;
}

std::string makeNro(const std::string& jpeg) {
    std::string nro(0x80, '\0');
    nro.replace(0x10, 4, "NRO0");
    auto put32 = [](std::string& s, size_t at, uint32_t v) {
        for (int i = 0; i < 4; ++i) s[at + i] = static_cast<char>((v >> (8 * i)) & 0xFF);
    };
    put32(nro, 0x18, 0x80);
    std::string asset(0x38, '\0');
    asset.replace(0, 4, "ASET");
    put32(asset, 0x08, 0x38);
    put32(asset, 0x10, static_cast<uint32_t>(jpeg.size()));
    return nro + asset + jpeg;
}

// ---------------------------------------------------------------- Rendu sans fenêtre

class Canvas {
public:
    // fontFile : police seule (une seule, comme la police système de la Switch) ; vide : Segoe UI.
    // rendererAfterFont : rendu logiciel préparé après l'ajout de la police (ordre suivi un temps
    // par la console, qui plantait au premier agrandissement de l'image des polices).
    Canvas(int w, int h, ui::Device device, float fontSize, const char* fontFile = nullptr,
           bool rendererAfterFont = false)
        : w_(w), h_(h), px_(static_cast<size_t>(w) * h) {
        ctx_ = ImGui::CreateContext();
        ImGui::SetCurrentContext(ctx_);  // CreateContext garde l'ancien contexte actif s'il y en a un
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(static_cast<float>(w), static_cast<float>(h));
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
        io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
        if (!rendererAfterFont) soft_.init();
        ImFontConfig cfg;
        cfg.OversampleH = cfg.OversampleV = 1;
        cfg.PixelSnapH = true;
        ImGui::GetStyle().FontSizeBase = fontSize;
        ImFont* regular = io.Fonts->AddFontFromFileTTF(fontFile ? fontFile : "C:\\Windows\\Fonts\\segoeui.ttf", fontSize, &cfg);
        ImFont* bold = fontFile ? regular : io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\seguisb.ttf", fontSize, &cfg);
        if (!regular) regular = io.Fonts->AddFontDefault();
        io.FontDefault = regular;
        ui::setup(device, regular, device == ui::Device::Switch ? regular : bold);
        if (rendererAfterFont) soft_.init();
    }
    ~Canvas() {
        ImGui::SetCurrentContext(ctx_);  // une autre toile a pu être créée (et détruite) entre-temps
        soft_.shutdown();
        ImGui::DestroyContext(ctx_);
    }

    void press(ImGuiKey key) {
        ImGui::GetIO().AddKeyEvent(key, true);
        ImGui::GetIO().AddKeyEvent(key, false);
    }

    void frame(const std::function<void()>& draw) {
        ImGuiIO& io = ImGui::GetIO();
        io.DeltaTime = 1.0f / 60.0f;
        ImGui::NewFrame();
        draw();
        ImGui::Render();
        std::fill(px_.begin(), px_.end(), IM_COL32(45, 45, 45, 255));
        soft_.render(ImGui::GetDrawData(), px_.data(), w_, h_, w_);
    }

    void save(const std::string& name) {
        std::string err;
        const fs::path file = g_out / (name + ".png");
        check(ui::writePng(pc::pathToUtf8(file), px_.data(), w_, h_, w_, err), "capture " + name + ".png " + err);
    }

private:
    int w_, h_;
    std::vector<uint32_t> px_;
    ImGuiContext* ctx_ = nullptr;
    ui::SoftRenderer soft_;
};

class TestPlatform : public ui::Platform {
public:
    explicit TestPlatform(bool pc) : pc_(pc) {}
    bool hasFileDialogs() const override { return pc_; }
    ImTextureID createTexture(int w, int h, const uint8_t* rgba) override {
        return ui::SoftRenderer::createTexture(w, h, rgba);
    }
    void destroyTexture(ImTextureID id) override { ui::SoftRenderer::destroyTexture(id); }
    std::string pickPcFolder(const std::string&, const std::string&) override { return folder; }
    std::string pickSaveFile(const std::string&, const std::string& suggestion, const std::string&) override {
        suggested = suggestion;
        return file;
    }

    std::string folder, file;  // réponses des fenêtres de Windows ("" : annulé)
    std::string suggested;     // nom proposé pour une save DS

private:
    bool pc_;
};

// Fausse Switch (connexion agent seulement), dans un thread. Elle est associée au
// contrôleur à sa création (comme après le bon code tapé sur la Switch).
class FakeAgent {
public:
    FakeAgent(pc::FakeBackend& backend, const proto::Ports& ports, pc::Controller& controller)
        : backend_(backend), ports_(ports) {
        me_ = {secure::newId(), std::string(consoleName(backend.console())) + " de test"};
        crypto::randomBytes(key_.data(), key_.size());
        pcId_ = controller.identity().id;
        if (auto request = controller.requestPairing(me_.id, me_.name, "127.0.0.1")) {
            controller.finishPairing(request, true, key_, "");
        }
        thread_ = std::thread([this] { run(); });
    }
    ~FakeAgent() {
        stop_ = true;
        thread_.join();
    }

private:
    void run() {
        std::string err;
        auto conn = net::TcpStream::connectTo("127.0.0.1", ports_.tcp, err);
        const secure::KeyLookup keyFor = [this](const std::string& id, crypto::Key& key) {
            if (id != pcId_) return false;
            key = key_;
            return true;
        };
        secure::Identity server;
        if (!conn || secure::openSession(*conn, me_, keyFor, server, err) != secure::Result::Ok) return;
        agent::Hooks hooks;
        while (!stop_) {
            if (!conn->waitReadable(30)) continue;
            proto::Request req;
            if (!proto::recvRequest(*conn, req) || !agent::handleRequest(*conn, backend_, req, hooks)) return;
        }
    }
    pc::FakeBackend& backend_;
    proto::Ports ports_;
    secure::Identity me_;
    crypto::Key key_{};
    std::string pcId_;
    std::thread thread_;
    std::atomic<bool> stop_{false};
};

// Une Switch et un PC avec trois jeux aux statuts différents.
struct Fixture {
    fs::path root;
    fs::path swRoot;
    std::vector<model::NewGame> games;

    explicit Fixture(const fs::path& dir) : root(dir), swRoot(dir / "switch") {
        const std::string userId = pc::FakeBackend::kUserId;
        // Homebrew avec image (.nro), même save des deux côtés : à jour.
        writeFile(swRoot / "sd" / "switch" / "Dusklight" / "saves" / "slot0.sav", std::string(120000, 'd'));
        writeFile(swRoot / "sd" / "switch" / "Dusklight" / "Dusklight.nro",
                  makeNro(fakeIconJpeg(40, 30, 110, 210, 90, 60)));
        writeFile(root / "pc" / "Dusklight" / "slot0.sav", std::string(120000, 'd'));
        // Homebrew sans image, rien sur le PC : à récupérer.
        writeFile(swRoot / "sd" / "switch" / "PixelQuest" / "save" / "game.dat", std::string(3000, 'p'));
        // Jeu officiel avec image, saves différentes : conflit.
        const std::string tid = "0100ABCD12340000";
        writeFile(swRoot / "official" / tid / "name.txt", "Aventure Officielle");
        writeFile(swRoot / "official" / tid / "icon.jpg", fakeIconJpeg(20, 120, 60, 230, 220, 120));
        writeFile(swRoot / "official" / tid / userId / "save.bin", std::string(50000, 'a'));
        writeFile(root / "pc" / "Aventure" / "save.bin", std::string(50000, 'b'));
        // Une app installée de plus (liste "Jeux et apps").
        writeFile(swRoot / "apps" / "0100FFFF00000000" / "name.txt", "Lecteur de musique");
        // Forwarder de PixelQuest (homebrew installé sur l'écran d'accueil), avec son image.
        writeFile(swRoot / "apps" / "0500C0DE00000000" / "name.txt", "Pixel Quest");
        writeFile(swRoot / "apps" / "0500C0DE00000000" / "icon.jpg", fakeIconJpeg(200, 60, 140, 250, 200, 90));
        // Nom de PC fixe : les captures ne montrent pas le nom de la machine qui lance les tests.
        writeFile(root / "data" / "config.ini", "[app]\npc_name=Mon PC\n");

        model::NewGame dusk;
        dusk.name = "Dusklight";
        dusk.sdPath = "sdmc:/switch/Dusklight/saves";
        dusk.pcDir = pc::pathToUtf8(root / "pc" / "Dusklight");
        model::NewGame pixel;
        pixel.name = "Pixel Quest";
        pixel.sdPath = "sdmc:/switch/PixelQuest/save";
        pixel.pcDir = pc::pathToUtf8(root / "pc" / "PixelQuest");
        model::NewGame official;
        official.official = true;
        official.titleId = tid;
        official.userId = userId;
        official.titleName = "Aventure Officielle";
        official.userName = "Joueur test";
        official.pcDir = pc::pathToUtf8(root / "pc" / "Aventure");
        games = {dusk, pixel, official};
    }
};

bool waitFor(const std::function<void()>& pump, const std::function<bool()>& cond, int ms) {
    for (int waited = 0; waited < ms; waited += 10) {
        pump();
        if (cond()) return true;
        sleepMs(10);
    }
    return false;
}

bool settled(const ui::Model& m, size_t count) {
    if (m.games().size() != count) return false;
    for (const auto& g : m.games()) {
        if (g.pending > 0 || g.verdict == model::Verdict::Unknown) return false;
        if (g.iconSource.empty()) return false;  // image automatique pas encore cherchée
    }
    return true;
}

// ================================================================= App PC

void runPc(const fs::path& work) {
    std::cout << "Interface PC" << std::endl;
    Fixture fx(work / "pc-mode");
    pc::FakeBackend backend(fx.swRoot);
    const proto::Ports ports = proto::Ports::fromBase(47960);

    pc::Controller controller;
    pc::ControllerOptions co;
    co.localOnly = true;
    co.ports = ports;
    co.dataDir = fx.root / "data";
    std::string err;
    check(controller.start(co, err), "controleur " + err);
    FakeAgent agentSide(backend, ports, controller);
    auto pump = [&] { controller.tick(); };
    check(waitFor(pump, [&] { return controller.online(); }, 5000), "fausse Switch connectee");
    for (const auto& g : fx.games) check(!controller.addGame(g, err).empty(), "ajout de " + g.name + " " + err);
    check(waitFor(pump, [&] { return settled(controller, 3); }, 15000), "statuts et images prets");

    Canvas canvas(1180, 760, ui::Device::Pc, 17.0f);
    TestPlatform platform(true);
    {
        // Accueil (choix du mode). Le mode Google Drive du PC : voir runPcDrive.
        ui::Home home(platform);
        home.setVersion("1.0.0");
        home.focus(ui::AppMode::Local);
        ui::AppMode chosen = ui::AppMode::Cloud;
        bool picked = false;
        for (int i = 0; i < 3; ++i) canvas.frame([&] { picked = home.draw(chosen) || picked; });
        check(!picked, "PC : accueil affiche, rien de choisi tout seul");
        canvas.save("pc_accueil");
        canvas.press(ImGuiKey_GamepadFaceDown);
        for (int i = 0; i < 3; ++i) canvas.frame([&] { picked = home.draw(chosen) || picked; });
        check(picked && chosen == ui::AppMode::Local, "PC : A choisit la case qui a le curseur (reseau local)");
        home.releaseTextures();
    }
    {
        ui::Screens screens(controller, platform);
        screens.setVersion("1.0.0");
        bool wentHome = false;
        screens.setHomeHandler([&wentHome] { wentHome = true; });
        auto frames = [&](int n) {
            for (int i = 0; i < n; ++i) {
                controller.tick();
                canvas.frame([&] { screens.draw(); });
            }
        };
        frames(3);
        canvas.save("pc_tous_les_jeux");
        screens.select("game:" + controller.games()[0].id);
        frames(3);
        canvas.save("pc_jeu_a_jour");
        screens.select("game:" + controller.games()[2].id);
        frames(3);
        canvas.save("pc_jeu_conflit");
        // Bas de la page du jeu : réglages, dont les copies de sécurité propres au jeu.
        ImGui::GetIO().AddMousePosEvent(800.0f, 450.0f);
        for (int i = 0; i < 6; ++i) {
            ImGui::GetIO().AddMouseWheelEvent(0.0f, -5.0f);
            frames(2);
        }
        frames(10);
        canvas.save("pc_jeu_reglages");
        ImGui::GetIO().AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        screens.select("add");
        frames(3);
        canvas.save("pc_ajouter");
        screens.select("settings");
        frames(3);
        canvas.save("pc_parametres");
        screens.select("game:" + controller.games()[1].id);
        screens.confirm("Receive from Switch?", "\"Pixel Quest\": the PC's save data will be replaced by the Switch's.",
                        "Receive from Switch", [] {});
        frames(4);
        canvas.save("pc_confirmation");
        ui::buttons().back = true;
        frames(3);

        // Français : choisi dans les paramètres du PC.
        model::Settings fr = controller.settings();
        fr.language = "fr";
        check(controller.setSettings(fr, err) && std::string(i18n::language()) == "fr", "PC : francais applique");
        screens.select("all");
        frames(3);
        canvas.save("pc_tous_les_jeux_fr");
        screens.select("game:" + controller.games()[2].id);
        frames(3);
        canvas.save("pc_jeu_conflit_fr");
        screens.select("settings");
        frames(3);
        canvas.save("pc_parametres_fr");
        fr.language = "en";
        check(controller.setSettings(fr, err) && std::string(i18n::language()) == "en", "PC : retour a l'anglais");
        check(!wentHome, "PC : pas de retour a l'accueil tout seul");
        screens.releaseTextures();
    }
    controller.stop();

    // Switch pas connectée, pare-feu Windows qui la bloque : aide sous la note « hors ligne ».
    {
        pc::Controller alone;
        pc::ControllerOptions ao = co;
        ao.ports = proto::Ports::fromBase(47965);
        ao.dataDir = fx.root / "data-seul";
        writeFile(ao.dataDir / "config.ini", "[app]\npc_name=Mon PC\n");
        check(alone.start(ao, err), "PC seul " + err);
        ui::Screens screens(alone, platform);
        screens.setVersion("1.0.0");
        ui::FirewallNotice notice = ui::FirewallNotice::Blocked;
        ui::FirewallAction action = ui::FirewallAction::None;
        screens.setOfflineHelp([&] {
            const ui::FirewallAction a = ui::drawFirewallNotice(notice, false);
            if (a != ui::FirewallAction::None) action = a;
        });
        auto frames = [&](int n) {
            for (int i = 0; i < n; ++i) {
                alone.tick();
                canvas.frame([&] { screens.draw(); });
            }
        };
        for (const char* lang : {"en", "fr"}) {
            const std::string suffix = std::string(lang) == "en" ? "" : "_fr";
            model::Settings s = alone.settings();
            s.language = lang;
            check(alone.setSettings(s, err), std::string("PC seul : langue ") + lang);
            notice = ui::FirewallNotice::Blocked;
            screens.select("all");
            frames(3);
            check(!alone.online(), "PC seul : Switch pas connectee");
            canvas.save("pc_pare_feu_bloque" + suffix);
            notice = ui::FirewallNotice::PublicNetwork;
            frames(3);
            canvas.save("pc_pare_feu_reseau_public" + suffix);
        }
        // A sur le bouton (curseur de la manette dans la page) : l'app reçoit l'action.
        notice = ui::FirewallNotice::Blocked;
        ImGui::GetCurrentContext()->NavCursorVisible = true;
        screens.select("settings");
        frames(2);
        screens.select("all", true);
        frames(4);
        for (int i = 0; i < 6 && action == ui::FirewallAction::None; ++i) {
            canvas.press(ImGuiKey_GamepadFaceDown);
            frames(2);
            if (action == ui::FirewallAction::None) canvas.press(ImGuiKey_GamepadDpadDown);
            frames(2);
        }
        check(action == ui::FirewallAction::Allow, "PC seul : « Autoriser sur les reseaux prives » choisi");
        model::Settings s = alone.settings();
        s.language = "en";
        check(alone.setSettings(s, err), "PC seul : retour a l'anglais");
        screens.releaseTextures();
        alone.stop();
    }
}

// ================================================================= App PC : mode Google Drive

const model::GameInfo* gameNamed(const ui::Model& m, const std::string& name) {
    for (const auto& g : m.games()) {
        if (g.name == name) return &g;
    }
    return nullptr;
}

model::Verdict verdictOf(const ui::Model& m, const std::string& name) {
    const model::GameInfo* g = gameNamed(m, name);
    return g ? g->verdict : model::Verdict::Error;
}

// Image affichée pour un jeu (nullptr : aucune).
const ui::IconImage* iconNamed(ui::Model& m, const std::string& name) {
    const model::GameInfo* g = gameNamed(m, name);
    return g && g->iconVersion != 0 ? m.icon(g->id) : nullptr;
}

// Image de test en PNG : moitié gauche d'une couleur, moitié droite d'une autre.
void writeTestPng(const fs::path& file, int side, const uint8_t (&left)[4], const uint8_t (&right)[4]) {
    std::vector<uint8_t> rgba(static_cast<size_t>(side) * side * 4);
    for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) std::memcpy(&rgba[(static_cast<size_t>(y) * side + x) * 4], x < side / 2 ? left : right, 4);
    }
    std::string data;
    png::encode(side, side, rgba.data(), data);
    writeFile(file, data);
}

// Couleur de l'image à mi-hauteur, à la fraction fx de sa largeur (à peu près : mise à l'échelle).
bool colorAt(const ui::IconImage& image, float fx, const uint8_t (&c)[4]) {
    if (image.width <= 0 || image.height <= 0) return false;
    const int x = std::clamp(static_cast<int>(fx * image.width), 0, image.width - 1);
    const uint8_t* p = &image.rgba[(static_cast<size_t>(image.height / 2) * image.width + x) * 4];
    for (int i = 0; i < 4; ++i) {
        if (std::abs(int(p[i]) - int(c[i])) > 12) return false;
    }
    return true;
}

constexpr uint8_t kRed[4] = {230, 40, 40, 255};
constexpr uint8_t kYellow[4] = {250, 200, 30, 255};
constexpr uint8_t kGreen[4] = {30, 160, 60, 255};
constexpr uint8_t kBlue[4] = {40, 90, 220, 255};
constexpr uint8_t kPurple[4] = {120, 40, 200, 255};
// Couleurs des images de la Switch simulée (fakeIconJpeg) à 10 % de la largeur, au milieu.
constexpr uint8_t kDuskNro[4] = {91, 48, 95, 255};        // Dusklight.nro
constexpr uint8_t kPixelApp[4] = {215, 102, 125, 255};    // forwarder de Pixel Quest
constexpr uint8_t kAventureIcon[4] = {83, 150, 78, 255};  // jeu officiel

// Jeu du mode réseau local d'un PC, avec une image choisie sur le PC ("" : pas ajouté).
std::string localGameWithImage(pc::Controller& ctl, const std::string& name, const std::string& sdPath,
                               const fs::path& dir, const fs::path& png) {
    model::NewGame g;
    g.name = name;
    g.sdPath = sdPath;
    g.pcDir = pc::pathToUtf8(dir);
    std::string err;
    const std::string id = ctl.addGame(g, err);
    if (!id.empty()) ctl.setIcon(id, "file", pc::pathToUtf8(png));
    return ctl.icon(id) ? id : std::string();
}

// Plus rien en cours (vérifié plusieurs fois de suite : les résultats arrivent par messages).
bool settleCloud(const std::function<void()>& pump, const pc::CloudModel& cm, int ms = 30000) {
    int calm = 0;
    return waitFor(
        pump,
        [&] {
            bool pending = cm.active();
            for (const auto& g : cm.games()) pending = pending || g.pending > 0;
            calm = pending ? 0 : calm + 1;
            return calm >= 5;
        },
        ms);
}

// Un PC qui utilise le mode Google Drive (contrôleur + modèle Drive), branché sur le faux Google.
struct DrivePc {
    pc::Controller controller;
    pc::CloudModel cloud{controller};

    bool start(const fs::path& root, const char* name, uint16_t portBase,
               const std::shared_ptr<pc::testing::FakeGoogle>& google, std::string& err) {
        writeFile(root / "data" / "config.ini", std::string("[app]\npc_name=") + name + "\n");
        pc::ControllerOptions co;
        co.localOnly = true;
        co.ports = proto::Ports::fromBase(portBase);
        co.dataDir = root / "data";
        if (!controller.start(co, err)) return false;
        pc::CloudOptions o;
        o.dataDir = root / "data";
        o.tempDir = root / "temp";
        o.http = google;
        o.client = pc::testing::kTestClient;
        return cloud.start(o, err);
    }
    void pump() {
        controller.tick();
        cloud.tick();
    }
    // Connexion complète : code demandé, accord donné sur la « page de Google ».
    bool signIn(pc::testing::FakeGoogle& google) {
        cloud.signIn();
        auto p = [this] { pump(); };
        if (!waitFor(p, [&] { return cloud.account().state == pc::GoogleAccount::State::Waiting; }, 10000)) return false;
        google.approveNow();
        return waitFor(p, [&] { return cloud.online(); }, 15000);
    }
    std::string add(const std::string& name, const std::string& sdPath, const fs::path& dir) {
        model::NewGame g;
        g.name = name;
        g.sdPath = sdPath;
        g.pcDir = pc::pathToUtf8(dir);
        std::string err;
        return cloud.addGame(g, err);
    }
    void stop() {
        cloud.stop();
        controller.stop();
    }
};

// Mode Google Drive de l'app PC, avec un faux Google : chaque étape de la connexion, les jeux
// aux statuts variés (dont un envoyé par un autre PC), l'ajout, les paramètres, en deux langues.
void runPcDrive(const fs::path& work) {
    std::cout << "Interface PC : mode Google Drive" << std::endl;
    const fs::path root = work / "pc-drive";
    auto google = std::make_shared<pc::testing::FakeGoogle>();
    google->pendingPolls = 1000000;  // le code reste affiché jusqu'à approveNow()
    std::string err;
    DrivePc me;
    const bool started = me.start(root / "pc", "Mon PC", 47900, google, err);  // avant de lire err
    check(started, "Drive : mode Google Drive demarre " + err);
    auto pump = [&] { me.pump(); };

    Canvas canvas(1180, 760, ui::Device::Pc, 17.0f);
    TestPlatform platform(true);
    pc::CloudModel bare(me.controller);  // jamais démarré : comme une copie sans identifiant Google Cloud
    pc::CloudModel* pageModel = &me.cloud;
    std::vector<std::string> opened;
    std::vector<std::string> copied;  // presse-papiers simulé (le vrai reste intact)
    ui::Screens screens(me.cloud, platform);
    screens.setCloud(true);
    screens.setVersion("1.0.0");
    screens.setExtras({{"google", N_("Google account"), ui::Glyph::Cloud,
                        [&] {
                            ui::drawGooglePage(
                                *pageModel, screens,
                                [&opened](const std::string& url) {
                                    opened.push_back(url);
                                    return true;
                                },
                                [&copied](const std::string& text) {
                                    copied.push_back(text);
                                    return true;
                                });
                        },
                        false}});
    screens.setSettingsExtra([&] { ui::drawGoogleSettingsRows(me.cloud, screens); });
    auto frames = [&](int n) {
        for (int i = 0; i < n; ++i) {
            me.pump();
            canvas.frame([&] { screens.draw(); });
        }
    };
    // Curseur de la manette affiché : select(..., true) le met dans la page (premier bouton).
    auto focusPage = [&](const std::string& key) {
        ImGui::GetCurrentContext()->NavCursorVisible = true;
        screens.select(key, true);
        frames(4);
    };
    auto setLanguage = [&](const char* code) {
        model::Settings s = me.controller.settings();
        s.language = code;
        return me.controller.setSettings(s, err) && std::string(i18n::language()) == code;
    };

    // --- Connexion, en anglais puis en français
    screens.select("x:google");
    pageModel = &bare;
    frames(3);
    check(!bare.hasClient(), "Drive : copie sans identifiant Google Cloud, explication affichee");
    canvas.save("pc_drive_sans_identifiant");
    pageModel = &me.cloud;
    frames(3);
    check(me.cloud.hasClient() && me.cloud.account().state == pc::GoogleAccount::State::SignedOut,
          "Drive : pas connecte, page du compte Google");
    canvas.save("pc_drive_compte");
    me.cloud.signIn();
    check(waitFor(pump, [&] { return me.cloud.account().state == pc::GoogleAccount::State::Waiting; }, 10000),
          "Drive : code affiche");
    focusPage("x:google");
    canvas.save("pc_drive_code");
    check(!me.cloud.status().busy && !me.cloud.active(),
          "Drive : attente de l'accord sur la page de Google : ni « transfert en cours », ni dessin continu");
    canvas.press(ImGuiKey_GamepadFaceDown);  // le lien, premier élément de la page
    frames(3);
    check(opened.size() == 1 && opened[0] == "https://www.google.com/device",
          "Drive : le lien ouvre la page de Google (" + (opened.empty() ? std::string() : opened[0]) + ")");
    canvas.press(ImGuiKey_GamepadDpadRight);  // « Copier », à droite du lien
    frames(2);
    canvas.press(ImGuiKey_GamepadFaceDown);
    frames(3);
    check(copied.size() == 1 && copied[0] == "https://www.google.com/device",
          "Drive : « Copier » a cote du lien copie l'adresse complete (" + (copied.empty() ? std::string() : copied[0]) + ")");
    canvas.press(ImGuiKey_GamepadDpadDown);  // « Copier », à droite du code
    frames(2);
    canvas.press(ImGuiKey_GamepadFaceDown);
    frames(3);
    const std::string userCode = me.cloud.account().userCode;
    check(copied.size() == 2 && !userCode.empty() && copied[1] == userCode,
          "Drive : « Copier » a cote du code copie le code (" + (copied.size() < 2 ? std::string() : copied[1]) + ")");
    canvas.save("pc_drive_code_copie");
    check(opened.size() == 1 && me.cloud.account().state == pc::GoogleAccount::State::Waiting,
          "Drive : copier n'ouvre rien et n'annule pas la connexion");
    frames(130);  // « Copié » s'efface après 2 secondes
    canvas.save("pc_drive_code_copie_fin");
    check(setLanguage("fr"), "Drive : francais applique");
    frames(3);
    canvas.save("pc_drive_code_fr");
    pageModel = &bare;
    frames(3);
    canvas.save("pc_drive_sans_identifiant_fr");
    pageModel = &me.cloud;
    check(setLanguage("en"), "Drive : retour a l'anglais");
    google->approveNow();
    check(waitFor(pump, [&] { return me.cloud.online(); }, 15000), "Drive : connecte apres l'accord sur la page de Google");
    frames(3);
    canvas.save("pc_drive_connecte");

    // --- Des jeux aux statuts variés. Un autre PC partage le même Drive.
    DrivePc other;
    const bool otherReady = other.start(root / "autre", "Autre PC", 47910, google, err) && other.signIn(*google);
    check(otherReady, "Drive : un autre PC connecte au meme compte " + err);
    auto otherPump = [&] { other.pump(); };
    const fs::path mine = root / "pc" / "jeux";
    const fs::path theirs = root / "autre" / "jeux";
    writeFile(mine / "Dusklight" / "slot0.sav", std::string(120000, 'd'));
    writeFile(mine / "Aventure" / "save.bin", std::string(50000, 'a'));
    writeFile(mine / "Lumen" / "lumen.dat", std::string(8000, 'l'));
    writeFile(mine / "StarGarden" / "garden.sav", std::string(2000, 's'));
    const std::string dusk = me.add("Dusklight", "sdmc:/switch/Dusklight/saves", mine / "Dusklight");
    const std::string aventure = me.add("Aventure Officielle", "sdmc:/switch/Aventure/save", mine / "Aventure");
    const std::string lumen = me.add("Lumen", "sdmc:/switch/Lumen", mine / "Lumen");
    check(!me.add("Star Garden", "sdmc:/switch/StarGarden", mine / "StarGarden").empty() && !dusk.empty() &&
              !aventure.empty() && !lumen.empty(),
          "Drive : jeux du PC ajoutes");
    settleCloud(pump, me.cloud);
    for (const auto& id : {dusk, aventure, lumen}) me.cloud.sync(id, model::SyncMode::Smart);
    check(settleCloud(pump, me.cloud) && verdictOf(me.cloud, "Lumen") == model::Verdict::UpToDate,
          "Drive : trois jeux envoyes sur Google Drive");

    writeFile(theirs / "Dusklight" / "slot0.sav", std::string(130000, 'D'));
    writeFile(theirs / "Aventure" / "save.bin", std::string(50000, 'A'));
    writeFile(theirs / "PixelQuest" / "game.dat", std::string(3000, 'p'));
    const std::string theirDusk = other.add("Dusklight", "sdmc:/switch/Dusklight/saves", theirs / "Dusklight");
    const std::string theirAventure = other.add("Aventure Officielle", "sdmc:/switch/Aventure/save", theirs / "Aventure");
    const std::string theirPixel = other.add("Pixel Quest", "sdmc:/switch/PixelQuest/save", theirs / "PixelQuest");
    // L'autre PC a une image pour Pixel Quest (jeu de son mode local, même emplacement) : elle
    // part sur le Drive avec la save.
    writeTestPng(root / "autre" / "pixel.png", 64, kGreen, kBlue);
    const bool otherImage = !localGameWithImage(other.controller, "Pixel Quest", "sdmc:/switch/PixelQuest/save",
                                                theirs / "PixelQuest", root / "autre" / "pixel.png").empty();
    settleCloud(otherPump, other.cloud);
    other.cloud.sync(theirDusk, model::SyncMode::Push);
    other.cloud.sync(theirAventure, model::SyncMode::Push);
    other.cloud.sync(theirPixel, model::SyncMode::Smart);
    check(settleCloud(otherPump, other.cloud) && verdictOf(other.cloud, "Pixel Quest") == model::Verdict::UpToDate,
          "Drive : l'autre PC envoie ses saves");
    check(otherImage && google->count("icon") == 1 && iconNamed(other.cloud, "Pixel Quest"),
          "Drive : l'image de l'autre PC part sur le Drive avec la save (" + std::to_string(google->count("icon")) + ")");
    other.stop();

    writeFile(mine / "Aventure" / "save.bin", std::string(50000, 'b'));  // modifiée des deux côtés : conflit
    me.cloud.checkAll();
    settleCloud(pump, me.cloud);
    std::string seen;  // statuts obtenus, affichés en cas d'échec
    for (const auto& g : me.cloud.games()) seen += " " + g.name + "=" + std::to_string(static_cast<int>(g.verdict));
    const bool statusesOk = verdictOf(me.cloud, "Dusklight") == model::Verdict::SwitchNewer &&
                            verdictOf(me.cloud, "Aventure Officielle") == model::Verdict::Conflict &&
                            verdictOf(me.cloud, "Lumen") == model::Verdict::UpToDate &&
                            verdictOf(me.cloud, "Star Garden") == model::Verdict::OnlyPc &&
                            verdictOf(me.cloud, "Pixel Quest") == model::Verdict::NotConfigured;  // pas de dossier PC
    check(statusesOk, "Drive : statuts plus recent sur le Drive, conflit, a jour, seulement sur le PC, a installer" +
                          (statusesOk ? std::string() : " (" + seen + " )"));
    const model::GameInfo* pixel = gameNamed(me.cloud, "Pixel Quest");
    const std::string pixelKey = pixel ? "game:" + pixel->id : std::string("all");
    {
        const ui::IconImage* image = iconNamed(me.cloud, "Pixel Quest");
        std::error_code ec;
        size_t kept = 0;
        for (const auto& e : fs::directory_iterator(root / "pc" / "data" / "drive_icons", ec)) kept += e.is_regular_file() ? 1 : 0;
        check(image && image->width == pc::kIconSize && colorAt(*image, 0.25f, kGreen) && colorAt(*image, 0.75f, kBlue) &&
                  kept == 1 && !iconNamed(me.cloud, "Lumen"),
              "Drive : image de l'autre PC recue, affichee et gardee (drive_icons) ; pas d'image inventee pour les autres");
    }

    // Un jeu du mode réseau local (liste séparée) : absent de la liste Google Drive (les jeux de ce
    // mode s'ajoutent sur la Switch).
    {
        model::NewGame luna;
        luna.name = "Luna Tales";
        luna.sdPath = "sdmc:/switch/LunaTales/save";
        luna.pcDir = pc::pathToUtf8(mine / "LunaTales");
        fs::create_directories(mine / "LunaTales");
        const bool added = !me.controller.addGame(luna, err).empty();
        check(added && !gameNamed(me.cloud, "Luna Tales"), "Drive : jeu du mode local absent de la liste Google Drive " + err);
    }

    // Retirer un jeu qui est aussi sur le Drive : trois choix (annuler, retirer de la liste, effacer
    // aussi du Drive). Le curseur part sur « Annuler ».
    for (const char* lang : {"en", "fr"}) {
        const std::string suffix = std::string(lang) == "en" ? "" : "_fr";
        check(setLanguage(lang), std::string("Drive : langue ") + lang);
        focusPage("game:" + lumen);
        for (int i = 0; i < 25; ++i) {
            canvas.press(ImGuiKey_GamepadDpadDown);
            frames(4);
        }
        canvas.save("pc_drive_jeu_reglages" + suffix);  // copies sur ce PC, puis sur Google Drive
        canvas.press(ImGuiKey_GamepadFaceDown);  // dernière ligne : « Retirer ce jeu de la liste »
        frames(4);
        check(screens.dialogOpen(), std::string("Drive : retrait d'un jeu, trois choix affiches (") + lang + ")");
        canvas.save("pc_drive_retirer" + suffix);
        canvas.press(ImGuiKey_GamepadFaceDown);  // A sur « Annuler »
        frames(3);
        check(!screens.dialogOpen() && gameNamed(me.cloud, "Lumen"), std::string("Drive : retrait annule (") + lang + ")");
    }
    check(setLanguage("en"), "Drive : retour a l'anglais");
    {
        const size_t saves = google->count("save");
        check(me.cloud.updateGame(lumen, "remove-drive", {}, err) && settleCloud(pump, me.cloud) &&
                  !gameNamed(me.cloud, "Lumen") && google->count("save") + 1 == saves,
              "Drive : jeu retire de la liste et efface du Drive (corbeille) " + err);
    }

    // --- Captures, en anglais puis en français
    for (const char* lang : {"en", "fr"}) {
        const std::string suffix = std::string(lang) == "en" ? "" : "_fr";
        check(setLanguage(lang), std::string("Drive : langue ") + lang);
        screens.select("all");
        frames(3);
        canvas.save("pc_drive_tous_les_jeux" + suffix);
        screens.select("game:" + dusk);
        frames(3);
        canvas.save("pc_drive_jeu_plus_recent" + suffix);
        screens.select("game:" + aventure);
        frames(3);
        canvas.save("pc_drive_jeu_conflit" + suffix);
        screens.select(pixelKey);
        frames(3);
        canvas.save("pc_drive_jeu_a_installer" + suffix);
        screens.select("add");
        frames(3);
        canvas.save("pc_drive_ajouter" + suffix);
        screens.select("settings");
        frames(3);
        canvas.save("pc_drive_parametres" + suffix);
        screens.select("all");
        frames(2);
        focusPage("x:google");
        canvas.save("pc_drive_compte_connecte" + suffix);
        canvas.press(ImGuiKey_GamepadFaceDown);  // « Se déconnecter » : demande confirmation
        frames(4);
        check(screens.dialogOpen(), std::string("Drive : deconnexion demandee, confirmation affichee (") + lang + ")");
        canvas.save("pc_drive_deconnexion" + suffix);
        ui::buttons().back = true;  // B : annulé
        frames(3);
        check(!screens.dialogOpen() && me.cloud.online(), std::string("Drive : deconnexion annulee, toujours connecte (") + lang + ")");
    }
    check(setLanguage("en"), "Drive : retour a l'anglais");
    screens.releaseTextures();
    me.stop();
}

// ================================================================= App Switch (simulée)

class SimHost : public remote::SwitchHost {
public:
    SimHost(pc::FakeBackend& backend, Canvas& canvas) : backend_(backend), canvas_(canvas) {}
    agent::Backend& backend() override { return backend_; }
    std::string deviceName() override { return "Switch de test"; }
    std::string loadText(const std::string& name) override {
        auto it = files.find(name);
        return it == files.end() ? std::string() : it->second;
    }
    bool saveText(const std::string& name, const std::string& text) override {
        files[name] = text;
        return true;
    }
    bool removeFile(const std::string& name) override { return files.erase(name) > 0; }
    std::vector<std::string> broadcastTargets() override { return {"127.0.0.1"}; }
    bool askIp(const std::string&, std::string& out) override {
        ++ipAsked;
        out = "127.0.0.1";
        return true;
    }
    // Code tapé : d'abord une faute de frappe (si demandé), puis celui affiché par le PC.
    bool askCode(const std::string& header, const std::string&, std::string& out) override {
        codeHeaders.push_back(header);
        std::string code = codeSource ? codeSource() : std::string();
        if (typoFirst && codeHeaders.size() == 1 && !code.empty()) code[0] = static_cast<char>('0' + (code[0] - '0' + 1) % 10);
        out = code;
        return true;
    }
    bool hasKeyboard() const override { return true; }
    bool keyboard(const std::string& title, const std::string& initial, std::string& out) override {
        keyboardTitles.push_back(title);
        out = typed.empty() ? initial : typed;
        return true;
    }
    void renderFrame() override {
        ++progressFrames;
        if (app) canvas_.frame([this] { app->draw(); });
    }
    ImTextureID createTexture(int w, int h, const uint8_t* rgba) override {
        return ui::SoftRenderer::createTexture(w, h, rgba);
    }
    void destroyTexture(ImTextureID id) override { ui::SoftRenderer::destroyTexture(id); }
    void setGameBackups(const std::map<std::string, int>& byLocation) override { gameBackups = byLocation; }
    std::string tempDir() override {
        if (temp.empty()) return "";
        std::error_code ec;
        fs::create_directories(temp, ec);
        return ec ? std::string() : pc::pathToUtf8(temp);
    }
    bool deviceSecret(std::string& out) override {
        out = "secret-de-la-console-de-test";
        return true;
    }

    fs::path temp;  // fichiers de passage du mode Google Drive (vide : indisponible)
    // Fichiers de l'app sur la "carte SD" (vide : premier lancement).
    std::map<std::string, int> gameBackups;  // copies propres aux jeux, reçues par la console
    std::map<std::string, std::string> files;
    int ipAsked = 0;
    std::vector<std::string> codeHeaders;
    std::function<std::string()> codeSource;
    bool typoFirst = true;
    std::string typed;
    std::vector<std::string> keyboardTitles;
    int progressFrames = 0;
    remote::SwitchApp* app = nullptr;

private:
    pc::FakeBackend& backend_;
    Canvas& canvas_;
};

void runSwitch(const fs::path& work) {
    std::cout << "Interface Switch" << std::endl;
    Fixture fx(work / "switch-mode");
    pc::FakeBackend backend(fx.swRoot);
    const proto::Ports ports = proto::Ports::fromBase(47970);

    // Le PC : contrôleur dans son propre thread (comme la boucle de la fenêtre).
    pc::Controller controller;
    pc::ControllerOptions co;
    co.localOnly = true;
    co.ports = ports;
    co.dataDir = fx.root / "data";
    std::string err;
    check(controller.start(co, err), "controleur " + err);
    pc::ControlServer server;
    check(server.start(controller, "127.0.0.1", ports.control, "PC de test", err), "serveur de controle " + err);
    std::atomic<bool> stopTick{false};
    std::thread ticker([&] {
        while (!stopTick) {
            controller.tick();
            sleepMs(4);
        }
    });

    // MISTYFILE_UITEST_FONT : autre police (plus large, comme celle de la Switch) pour relever
    // les textes qui seraient raccourcis sur la console. Vide : Segoe UI.
    const char* switchFont = std::getenv("MISTYFILE_UITEST_FONT");
    if (switchFont && !*switchFont) switchFont = nullptr;
    Canvas canvas(1280, 720, ui::Device::Switch, 21.0f, switchFont);
    SimHost host(backend, canvas);
    remote::SwitchAppOptions so;
    so.ports = ports;
    so.version = "1.0.0";

    // 1er lancement : aucun PC associé. L'app demande l'adresse IP du PC, le PC affiche un
    // code, on le tape sur la Switch (une faute de frappe d'abord), et c'est connecté.
    host.codeSource = [&] {
        auto r = controller.pendingPairing();
        return r ? r->code : std::string();
    };
    {
        remote::SwitchApp app(host, so);
        host.app = &app;
        app.start();
        auto frame = [&] {
            app.update();
            canvas.frame([&] { app.draw(); });
        };
        // Accueil d'abord : rien ne se connecte et rien n'est demandé avant le choix du mode.
        for (int i = 0; i < 4; ++i) frame();
        check(app.atHome() && !app.connecting() && host.ipAsked == 0,
              "premier lancement : accueil, aucune connexion avant le choix du mode");
        canvas.save("switch_accueil");
        canvas.press(ImGuiKey_GamepadFaceDown);  // curseur sur « Réseau local » au 1er lancement
        frame();
        check(app.localMode(), "accueil : A sur « Reseau local » (curseur dessus au premier lancement)");
        frame();
        canvas.save("switch_premier_lancement");
        if (waitFor(frame, [&] { return app.connecting(); }, 3000)) {
            frame();
            canvas.save("switch_premiere_connexion");
        }
        check(waitFor(frame, [&] { return app.connected() && app.model().online(); }, 15000),
              "premier lancement : IP demandee, code du PC tape sur la Switch, connexion chiffree " + app.lastError());
        check(host.ipAsked == 1, "adresse IP demandee une fois, toute seule");
        check(host.codeHeaders.size() == 2 && host.codeHeaders[1].find("Wrong code") != std::string::npos,
              "faute de frappe : le code est redemande (" + (host.codeHeaders.size() > 1 ? host.codeHeaders[1] : "") +
                  ")");
        check(controller.pairedSwitches().size() == 1, "Switch enregistree sur le PC");
        check(host.files.count("pcs.txt") && host.files.count("device_id.txt"), "PC associe garde sur la Switch");
        host.app = nullptr;
    }

    // Accueil : B depuis la liste de gauche y revient (connexion au PC fermée) ; la case Google
    // Drive ouvre la page d'attente ; la dernière case choisie est retenue sur la carte SD.
    {
        remote::SwitchApp app(host, so);
        host.app = &app;
        app.start();
        auto frame = [&] {
            app.update();
            canvas.frame([&] { app.draw(); });
        };
        auto frames = [&](int n) {
            for (int i = 0; i < n; ++i) frame();
        };
        frames(4);
        check(app.atHome() && !app.connecting(), "relance : accueil, pas de connexion avant le choix");
        canvas.press(ImGuiKey_GamepadFaceDown);
        check(waitFor(frame, [&] { return app.connected() && app.model().online() && !app.model().status().busy; },
                      15000),
              "accueil, reseau local : connexion au PC associe");
        frames(4);
        for (int i = 0; i < 3 && !app.atHome(); ++i) {  // page -> liste de gauche -> accueil
            ui::buttons().back = true;
            frames(4);
        }
        check(app.atHome() && !app.connected() && !app.connecting(), "B depuis la liste : accueil, connexion fermee");
        frames(30);
        check(!app.connecting() && !app.connected(), "a l'accueil : pas de reconnexion toute seule");
        canvas.press(ImGuiKey_GamepadDpadLeft);
        frames(3);
        canvas.press(ImGuiKey_GamepadFaceDown);
        frames(4);
        check(app.cloudMode(), "case Google Drive : mode Google Drive");
        check(host.files["settings.txt"].find("mode=cloud") != std::string::npos, "dernier mode garde sur la carte SD");
        canvas.save("switch_drive_depuis_accueil");
        ui::buttons().back = true;
        frames(4);
        check(app.atHome(), "B sur la page d'attente : retour a l'accueil");
        canvas.save("switch_accueil_drive");
        host.app = nullptr;
    }
    {
        remote::SwitchApp app(host, so);
        host.app = &app;
        app.start();
        for (int i = 0; i < 4; ++i) {
            app.update();
            canvas.frame([&] { app.draw(); });
        }
        canvas.press(ImGuiKey_GamepadFaceDown);
        for (int i = 0; i < 3; ++i) {
            app.update();
            canvas.frame([&] { app.draw(); });
        }
        check(!app.atHome() && !app.localMode() && !app.connecting(),
              "relance : curseur sur la derniere case choisie (Google Drive)");
        host.app = nullptr;
    }
    // Manette après l'accueil (plantage vu sur la console) : réseau local direct, ou Google Drive
    // puis retour et réseau local ; ensuite la croix / le stick dans tous les sens, partout.
    for (int path = 0; path < 2; ++path) {
        remote::SwitchApp app(host, so);
        host.app = &app;
        app.start();
        auto frame = [&] {
            app.update();
            canvas.frame([&] { app.draw(); });
        };
        auto frames = [&](int n) {
            for (int i = 0; i < n; ++i) frame();
        };
        auto tap = [&](ImGuiKey key, int n = 1) {
            for (int i = 0; i < n; ++i) {
                canvas.press(key);
                frames(3);
            }
        };
        auto hold = [&](ImGuiKey key, int n) {  // maintenu : répétition
            ImGui::GetIO().AddKeyEvent(key, true);
            frames(n);
            ImGui::GetIO().AddKeyEvent(key, false);
            frames(2);
        };
        auto touch = [&](float x, float y) {
            ImGuiIO& io = ImGui::GetIO();
            io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
            io.AddMousePosEvent(x, y);
            io.AddMouseButtonEvent(0, true);
            frames(2);
            io.AddMouseSourceEvent(ImGuiMouseSource_TouchScreen);
            io.AddMouseButtonEvent(0, false);
            frames(2);
            io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
            frames(1);
        };
        auto otherButtons = [&](bool withTouch) {  // Y (maintenu ou non), X, L, R, ZL, ZR, puis le doigt
            hold(ImGuiKey_GamepadFaceLeft, 40);
            ImGui::GetIO().AddKeyEvent(ImGuiKey_GamepadFaceLeft, true);
            frames(30);
            tap(ImGuiKey_GamepadR1, 2);
            tap(ImGuiKey_GamepadL1, 3);
            tap(ImGuiKey_GamepadDpadDown, 2);
            ImGui::GetIO().AddKeyEvent(ImGuiKey_GamepadFaceLeft, false);
            frames(3);
            tap(ImGuiKey_GamepadFaceLeft, 2);
            tap(ImGuiKey_GamepadFaceUp, 2);
            for (ImGuiKey k : {ImGuiKey_GamepadL1, ImGuiKey_GamepadR1, ImGuiKey_GamepadL2, ImGuiKey_GamepadR2}) {
                tap(k);
                hold(k, 20);
            }
            tap(ImGuiKey_GamepadDpadDown, 3);
            tap(ImGuiKey_GamepadDpadUp, 2);
            if (!withTouch) return;
            touch(150.0f, 180.0f);
            touch(700.0f, 300.0f);
            touch(150.0f, 420.0f);
            touch(700.0f, 500.0f);
            ui::buttons().back = true;
            frames(3);
            if (app.atHome()) {
                touch(830.0f, 400.0f);  // case Réseau local
            }
        };
        auto wander = [&] {
            otherButtons(true);
            tap(ImGuiKey_GamepadDpadDown, 9);
            tap(ImGuiKey_GamepadDpadUp, 9);
            hold(ImGuiKey_GamepadDpadDown, 60);
            hold(ImGuiKey_GamepadDpadUp, 60);
            tap(ImGuiKey_GamepadDpadRight, 2);
            tap(ImGuiKey_GamepadFaceDown);
            tap(ImGuiKey_GamepadDpadDown, 6);
            tap(ImGuiKey_GamepadDpadRight, 2);
            tap(ImGuiKey_GamepadDpadLeft, 3);
            hold(ImGuiKey_GamepadDpadDown, 40);
            tap(ImGuiKey_GamepadDpadLeft, 2);
            for (int i = 0; i < 8; ++i) {  // chaque rubrique : A, on bouge dedans, puis retour
                tap(ImGuiKey_GamepadDpadDown);
                tap(ImGuiKey_GamepadFaceDown);
                if (app.atHome()) {  // A sur « Accueil » : on y retourne, puis réseau local
                    tap(ImGuiKey_GamepadDpadRight);
                    tap(ImGuiKey_GamepadFaceDown);
                    continue;
                }
                hold(ImGuiKey_GamepadDpadDown, 30);
                tap(ImGuiKey_GamepadDpadUp, 3);
                tap(ImGuiKey_GamepadDpadLeft);
                ui::buttons().back = true;
                frames(3);
                ui::buttons().back = true;  // fenêtre ou sous-page éventuelle
                frames(3);
                if (app.atHome()) {
                    tap(ImGuiKey_GamepadDpadRight);
                    tap(ImGuiKey_GamepadFaceDown);
                }
            }
        };
        frames(4);
        otherButtons(false);  // à l'accueil aussi
        if (!app.atHome()) {
            ui::buttons().back = true;
            frames(3);
        }
        if (path == 1) {
            tap(ImGuiKey_GamepadDpadLeft);
            tap(ImGuiKey_GamepadFaceDown);  // Google Drive
            otherButtons(false);
            check(!app.atHome() && !app.localMode(), "manette : page Google Drive ouverte");
            tap(ImGuiKey_GamepadDpadDown, 3);
            tap(ImGuiKey_GamepadDpadLeft, 2);
            ui::buttons().back = true;
            frames(3);
        }
        tap(ImGuiKey_GamepadDpadRight);
        tap(ImGuiKey_GamepadFaceDown);  // Réseau local
        check(app.localMode(), std::string("manette : reseau local ") + (path ? "apres Google Drive" : "direct"));
        wander();  // pendant la connexion
        waitFor(frame, [&] { return app.connected() && app.model().online(); }, 10000);
        wander();  // connecté
        check(true, std::string("manette partout sans plantage, ") + (path ? "apres Google Drive" : "reseau local direct"));
        host.app = nullptr;
    }

    so.home = false;  // suite des tests : directement le mode local

    // Relance : connexion directe au PC associé (dernière IP), sans rien demander.
    {
        remote::SwitchApp app(host, so);
        host.app = &app;
        app.start();
        auto frame = [&] {
            app.update();
            canvas.frame([&] { app.draw(); });
        };
        auto frames = [&](int n) {
            for (int i = 0; i < n; ++i) {
                frame();
                sleepMs(5);
            }
        };
        frame();
        canvas.save("switch_lancement");
        check(waitFor(frame, [&] { return app.connected() && app.model().online(); }, 10000),
              "relance : connexion directe au PC associe (derniere IP)");
        check(host.keyboardTitles.empty() && host.ipAsked == 1 && host.codeHeaders.size() == 2 && !app.connecting(),
              "relance : connexion toute seule, sans rien demander (ni IP, ni code)");

        // Jeux ajoutés depuis la Switch.
        for (const auto& g : fx.games) {
            check(!app.model().addGame(g, err).empty(), "ajout de " + g.name + " depuis la Switch " + err);
        }
        check(waitFor(frame, [&] { return settled(app.model(), 3); }, 20000), "statuts et images recus du PC");
        frames(30);  // images reçues une par une
        canvas.save("switch_les_jeux");

        // Copies propres à un jeu (choisies dans sa page) : la console les applique à ses propres copies.
        {
            const model::GameInfo* official = nullptr;
            for (const auto& g : app.model().games()) {
                if (g.official) official = &g;
            }
            const std::string officialId = official ? official->id : "";
            agent::Location loc;
            loc.kind = agent::Location::Kind::Official;
            loc.titleId = official ? official->titleId : "";
            loc.userId = official ? official->userId : "";
            check(official && app.model().updateGame(officialId, "backups", {"2"}, err), "copies du jeu choisies (2) " + err);
            frames(3);
            check(host.gameBackups.size() == 1 && host.gameBackups.count(loc.key()) && host.gameBackups[loc.key()] == 2,
                  "copies du jeu : la console garde 2 copies pour cette save");
            check(app.model().updateGame(officialId, "backups", {"-1"}, err), "copies du jeu : reglage general " + err);
            frames(3);
            check(host.gameBackups.empty(), "copies du jeu : retour au reglage de la Switch");
        }

        // Sons de l'interface, notés pendant la suite (A, B, flèches, fin de copie).
        ui::setSoundPlayer([](ui::Sound s) { g_heard.push_back(s); });
        frames(2);  // messages déjà affichés : notés sans son
        g_heard.clear();

        // Manette : A sur « Les jeux » -> curseur dans la liste ; A sur un jeu -> sa page ;
        // B -> retour à la liste.
        canvas.press(ImGuiKey_GamepadFaceDown);
        frames(4);
        check(app.screens().selected() == "all" && app.screens().depth() == 0, "A : curseur sur le premier jeu");
        check(heard(ui::Sound::Select) && !heard(ui::Sound::Move), "son : A -> « select », sans « tic »" + heardText());
        canvas.save("switch_les_jeux_curseur");
        canvas.press(ImGuiKey_GamepadFaceDown);
        frames(4);
        check(app.screens().selected() == "all" && app.screens().depth() == 1, "A : page du jeu ouverte depuis la liste");
        canvas.save("switch_jeu_page");
        g_heard.clear();
        ui::buttons().back = true;
        frames(3);
        check(app.screens().depth() == 0, "B : retour a la liste");
        check(g_heard.size() == 1 && heard(ui::Sound::Back), "son : B -> « retour » seul" + heardText());
        g_heard.clear();
        canvas.press(ImGuiKey_GamepadDpadDown);
        frames(3);
        check(g_heard.size() == 1 && heard(ui::Sound::Move), "son : bas -> « tic »" + heardText());
        canvas.press(ImGuiKey_GamepadDpadDown);
        frames(3);
        canvas.press(ImGuiKey_GamepadFaceDown);
        frames(4);
        canvas.save("switch_jeu_conflit");
        ui::buttons().back = true;
        frames(3);

        // "Envoyer vers le PC" sur Pixel Quest : la save va sur le PC. Avant, « Recevoir du PC »
        // échoue (rien sur le PC) : son « erreur » ; puis l'envoi réussi : son « terminé ».
        const model::GameInfo* pixel = nullptr;
        for (const auto& g : app.model().games()) {
            if (g.name == "Pixel Quest") pixel = &g;
        }
        const std::string pixelId = pixel ? pixel->id : "";
        g_heard.clear();
        app.model().sync(pixelId, model::SyncMode::Push);
        check(waitFor(frame,
                      [&] {
                          const model::GameInfo* g = app.model().find(pixelId);
                          return g && g->pending == 0 && !g->lastMessage.empty() && !g->lastOk;
                      },
                      15000),
              "« Recevoir du PC » sans save sur le PC : refuse");
        frames(2);
        check(heard(ui::Sound::Error) && !heard(ui::Sound::Done), "son : copie ratee -> « erreur »" + heardText());
        g_heard.clear();
        app.model().sync(pixelId, model::SyncMode::Pull);
        check(waitFor(frame,
                      [&] {
                          const model::GameInfo* g = app.model().find(pixelId);
                          return g && g->pending == 0 && g->verdict == model::Verdict::UpToDate;
                      },
                      15000),
              "« Envoyer vers le PC » depuis la Switch");
        check(fs::exists(fx.root / "pc" / "PixelQuest" / "game.dat"), "save arrivee sur le PC");
        frames(2);
        check(heard(ui::Sound::Done) && !heard(ui::Sound::Error), "son : copie reussie -> « termine »" + heardText());

        app.screens().select("add", true);
        frames(4);
        canvas.save("switch_ajouter");
        // "Forwarder (optionnel)" : liste des apps installées, puis "Pixel Quest". Le curseur
        // part de la première ligne (en haut de la page, « haut » y reste) : les trois flèches
        // vers le bas ne dépendent pas de l'image où il est entré dans la page.
        app.screens().select("add");
        g_heard.clear();
        for (int i = 0; i < 2; ++i) {
            canvas.press(ImGuiKey_GamepadDpadUp);
            frames(3);
        }
        frames(1);
        check(heard(ui::Sound::Bump), "son : haut en haut de la page -> « bump »" + heardText());
        for (int i = 0; i < 3; ++i) {
            canvas.press(ImGuiKey_GamepadDpadDown);
            frames(3);
        }
        canvas.press(ImGuiKey_GamepadFaceDown);
        frames(8);
        canvas.save("switch_forwarder");
        for (int i = 0; i < 3; ++i) {
            canvas.press(ImGuiKey_GamepadDpadDown);
            frames(3);
        }
        canvas.press(ImGuiKey_GamepadFaceDown);
        frames(5);
        canvas.save("switch_forwarder_choisi");
        // "Dossier sur le PC" : navigateur des dossiers du PC.
        canvas.press(ImGuiKey_GamepadDpadDown);
        frames(3);
        canvas.press(ImGuiKey_GamepadFaceDown);
        frames(8);
        canvas.save("switch_dossiers_pc");
        check(app.screens().depth() == 1, "dossiers du PC ouverts (sous-page)");
        canvas.press(ImGuiKey_GamepadDpadLeft);
        frames(4);
        check(app.screens().depth() == 0 && app.screens().selected() == "add", "gauche dans une sous-page : retour, comme B");

        app.screens().select("settings", true);
        frames(4);
        canvas.save("switch_parametres");

        // « Sons de l'interface » (dernière ligne des paramètres) : coupés, puis remis.
        for (int i = 0; i < 25; ++i) {
            canvas.press(ImGuiKey_GamepadDpadDown);
            frames(2);
        }
        frames(4);
        canvas.press(ImGuiKey_GamepadFaceDown);
        frames(3);
        const bool soundsOff = !ui::soundsEnabled() && host.files["settings.txt"].find("sounds=0") != std::string::npos;
        canvas.save("switch_parametres_sons");
        g_heard.clear();
        canvas.press(ImGuiKey_GamepadDpadUp);
        frames(3);
        canvas.press(ImGuiKey_GamepadDpadDown);
        frames(3);
        const bool silent = g_heard.empty();
        canvas.press(ImGuiKey_GamepadFaceDown);
        frames(3);
        check(soundsOff && silent && ui::soundsEnabled() &&
                  host.files["settings.txt"].find("sounds=1") != std::string::npos && heard(ui::Sound::Select),
              "sons de l'interface : coupes (rien ne s'entend), gardes sur la carte SD, puis remis" + heardText());
        for (int i = 0; i < 25; ++i) {  // curseur remis en haut : la suite part de « Language »
            canvas.press(ImGuiKey_GamepadDpadUp);
            frames(2);
        }
        frames(4);

        // Langue choisie sur la Switch : gardée sur la carte SD et envoyée au PC (langue commune).
        auto pickLanguage = [&](ImGuiKey move) {
            app.screens().select("settings", true);
            frames(4);
            canvas.press(ImGuiKey_GamepadFaceDown);  // « Language »
            frames(4);
            canvas.press(move);
            frames(3);
            canvas.press(ImGuiKey_GamepadFaceDown);
            frames(12);
        };
        pickLanguage(ImGuiKey_GamepadDpadDown);  // English -> Français
        check(std::string(i18n::language()) == "fr" && app.model().settings().language == "fr" &&
                  host.files["settings.txt"].find("lang=fr\nlang_pending=0") != std::string::npos,
              "langue choisie sur la Switch : francais, garde sur la carte SD et envoye au PC");
        canvas.save("switch_parametres_fr");
        app.screens().select("all", true);
        frames(6);
        canvas.save("switch_jeux_fr");
        // B sur une fenêtre de confirmation : « Annuler » (la fenêtre se ferme, rien n'est fait).
        {
            bool yes = false;
            app.screens().confirm("Test?", "B closes this window.", "Confirm", [&yes] { yes = true; });
            frames(4);
            const bool shown = app.screens().dialogOpen();
            ui::buttons().back = true;
            frames(4);
            check(shown && !app.screens().dialogOpen() && !yes, "B sur une fenetre de confirmation : annule");
        }
        // Tour en français (textes plus longs) : chaque rubrique, puis la page de chaque jeu
        // jusqu'en bas. Les textes raccourcis par « … » sont relevés (voir g_cut).
        for (const char* page : {"all", "add", "x:connect", "x:log", "settings", "home"}) {
            app.screens().select(page, false);
            frames(4);
        }
        for (const auto& g : app.model().games()) {
            app.screens().select("game:" + g.id, true);
            frames(4);
            for (int i = 0; i < 25; ++i) {
                canvas.press(ImGuiKey_GamepadDpadDown);
                frames(2);
            }
            ui::buttons().back = true;
            frames(3);
        }
        pickLanguage(ImGuiKey_GamepadDpadUp);  // Français -> English
        check(std::string(i18n::language()) == "en" && app.model().settings().language == "en" &&
                  host.files["settings.txt"].find("lang=en\nlang_pending=0") != std::string::npos,
              "retour a l'anglais depuis la Switch");

        // Navigation : « bas » en bas d'une page reste dans la page ; B et « gauche » reviennent
        // sur la rubrique choisie ; dans la liste de gauche, « bas » change de rubrique.
        auto where = [&] { return " (" + app.screens().selected() + ", zone " + std::to_string(ui::lastFocusZone()) + ")"; };
        app.screens().select("all", true);
        frames(4);
        for (int i = 0; i < 12; ++i) {
            canvas.press(ImGuiKey_GamepadDpadDown);
            frames(2);
        }
        frames(4);
        check(app.screens().selected() == "all" && ui::lastFocusZone() == 2,
              "bas sous le dernier jeu : on reste dans la liste des jeux" + where());
        ui::buttons().back = true;
        frames(4);
        check(app.screens().selected() == "all" && ui::lastFocusZone() == 1, "B : retour sur « Les jeux »" + where());
        canvas.press(ImGuiKey_GamepadDpadRight);
        frames(4);
        check(app.screens().selected() == "all" && ui::lastFocusZone() == 1,
              "droite depuis la liste de gauche : ne rentre pas dans la rubrique" + where());
        canvas.press(ImGuiKey_GamepadFaceDown);
        frames(4);
        check(ui::lastFocusZone() == 2, "A : rentre dans la rubrique" + where());
        // Appuis répétés ; faux si le curseur est passé à gauche, même une seule image.
        auto pressStaying = [&](ImGuiKey key, int count) {
            bool stayed = true;
            for (int i = 0; i < count; ++i) {
                canvas.press(key);
                for (int f = 0; f < 2; ++f) {
                    frames(1);
                    if (ui::lastFocusZone() != 2) stayed = false;
                }
            }
            frames(30);  // fin du défilement doux
            return stayed && ui::lastFocusZone() == 2;
        };
        check(pressStaying(ImGuiKey_GamepadDpadUp, 4) && app.screens().selected() == "all",
              "haut sur le premier jeu : on reste dans la liste des jeux, sans passer a gauche" + where());

        app.screens().select("add", true);
        frames(4);
        check(pressStaying(ImGuiKey_GamepadDpadUp, 4) && app.screens().selected() == "add" &&
                  app.screens().pageAtTop(),
              "haut en haut de page : on reste dans la page, sans passer a gauche" + where());
        check(pressStaying(ImGuiKey_GamepadLStickDown, 25) && app.screens().selected() == "add",
              "stick en bas en fin de page : on reste dans la page" + where());
        check(app.screens().pageAtBottom(), "stick en bas : la page defile jusqu'en bas (tout est visible)");
        check(pressStaying(ImGuiKey_GamepadLStickUp, 25) && app.screens().pageAtTop(),
              "stick en haut : la page remonte tout en haut" + where());
        check(pressStaying(ImGuiKey_GamepadDpadDown, 25) && app.screens().pageAtBottom(),
              "bas en fin de page : on reste dans la page, qui defile jusqu'en bas" + where());
        canvas.save("switch_bas_fin_de_page");
        canvas.press(ImGuiKey_GamepadDpadLeft);
        frames(5);
        check(app.screens().selected() == "add" && ui::lastFocusZone() == 1,
              "gauche : retour sur la rubrique choisie, pas sur sa voisine" + where());
        // Paramètres : descendre tout en bas puis remonter tout en haut reste dans la page.
        app.screens().select("settings", true);
        frames(4);
        check(pressStaying(ImGuiKey_GamepadDpadDown, 25) && app.screens().selected() == "settings" &&
                  app.screens().pageAtBottom(),
              "parametres : bas jusqu'en fin de page" + where());
        check(pressStaying(ImGuiKey_GamepadDpadUp, 30) && app.screens().selected() == "settings" &&
                  app.screens().pageAtTop(),
              "parametres : haut jusqu'en haut, on reste dans les parametres" + where());
        check(pressStaying(ImGuiKey_GamepadLStickUp, 10) && app.screens().selected() == "settings",
              "parametres : stick en haut, on reste dans les parametres" + where());
        // Croix maintenue (répétition), comme sur la console : en bas, puis tout en haut.
        auto holdStaying = [&](ImGuiKey key, int count) {
            bool stayed = true;
            ImGui::GetIO().AddKeyEvent(key, true);
            for (int f = 0; f < count; ++f) {
                frames(1);
                if (ui::lastFocusZone() != 2 || app.screens().selected() != "settings") stayed = false;
            }
            ImGui::GetIO().AddKeyEvent(key, false);
            frames(30);  // fin du défilement doux
            return stayed && ui::lastFocusZone() == 2 && app.screens().selected() == "settings";
        };
        check(holdStaying(ImGuiKey_GamepadDpadDown, 120) && app.screens().pageAtBottom(),
              "parametres : bas maintenu jusqu'en fin de page" + where());
        check(holdStaying(ImGuiKey_GamepadDpadUp, 120) && app.screens().pageAtTop(),
              "parametres : haut maintenu jusqu'en haut, on reste dans les parametres" + where());
        // Après un choix (sous-page des options) : retour, puis tout en haut.
        canvas.press(ImGuiKey_GamepadFaceDown);
        frames(4);
        check(app.screens().depth() == 1, "parametres : choix de la langue ouvert" + where());
        ui::buttons().back = true;
        frames(4);
        check(app.screens().depth() == 0 && holdStaying(ImGuiKey_GamepadDpadUp, 60),
              "parametres : retour du choix puis haut maintenu, on reste dans les parametres" + where());
        // Entrée par la liste de gauche (A sur « Paramètres »), puis haut.
        ui::buttons().back = true;
        frames(4);
        check(ui::lastFocusZone() == 1 && app.screens().selected() == "settings", "B : sur « Parametres » a gauche" + where());
        canvas.press(ImGuiKey_GamepadFaceDown);
        frames(4);
        check(holdStaying(ImGuiKey_GamepadDpadUp, 60), "parametres : entre avec A puis haut maintenu" + where());
        // Stick tenu vers le haut qui glisse un peu à gauche (cause du retour sur « Jeux ») : comme
        // sur la console, croix et stick passent par DirectionFilter.
        {
            ui::DirectionFilter filter;
            auto feed = [&](unsigned held) {
                const unsigned d = filter.update(held);
                ImGuiIO& io = ImGui::GetIO();
                io.AddKeyEvent(ImGuiKey_GamepadDpadUp, (d & ui::kDirUp) != 0);
                io.AddKeyEvent(ImGuiKey_GamepadDpadDown, (d & ui::kDirDown) != 0);
                io.AddKeyEvent(ImGuiKey_GamepadDpadLeft, (d & ui::kDirLeft) != 0);
                io.AddKeyEvent(ImGuiKey_GamepadDpadRight, (d & ui::kDirRight) != 0);
            };
            bool stayed = true;
            auto run = [&](unsigned held, int count) {
                for (int f = 0; f < count; ++f) {
                    feed(held);
                    frames(1);
                    if (ui::lastFocusZone() != 2 || app.screens().selected() != "settings") stayed = false;
                }
            };
            run(ui::kDirDown, 90);
            run(ui::kDirUp, 30);
            run(ui::kDirUp | ui::kDirLeft, 20);  // le stick glisse vers la gauche
            run(ui::kDirUp, 10);
            run(ui::kDirUp | ui::kDirLeft, 20);
            run(ui::kDirLeft, 2);                // relâché en passant par la gauche
            run(0, 30);                          // fin du défilement doux
            check(stayed && app.screens().pageAtTop(),
                  "parametres : stick vers le haut qui glisse a gauche, on reste dans les parametres" + where());
            run(ui::kDirLeft, 2);
            run(0, 4);
            check(ui::lastFocusZone() == 1 && app.screens().selected() == "settings",
                  "gauche franc : retour sur « Parametres » a gauche" + where());
            canvas.press(ImGuiKey_GamepadFaceDown);
            frames(4);
        }
        {
            ui::DirectionFilter f;
            const bool a = f.update(ui::kDirUp) == ui::kDirUp && f.update(ui::kDirUp | ui::kDirLeft) == ui::kDirUp &&
                           f.update(ui::kDirLeft) == 0 && f.update(0) == 0 && f.update(ui::kDirLeft) == ui::kDirLeft;
            ui::DirectionFilter g;
            const bool b = g.update(ui::kDirDown | ui::kDirRight) == ui::kDirDown && g.update(0) == 0 &&
                           g.update(ui::kDirRight) == ui::kDirRight && g.update(ui::kDirRight | ui::kDirDown) == ui::kDirRight;
            check(a && b, "une seule direction a la fois ; une direction ajoutee en cours de route est ignoree");
        }
        app.screens().select("add", true);
        frames(4);
        canvas.press(ImGuiKey_GamepadDpadDown);
        frames(3);
        ui::buttons().back = true;
        frames(5);
        check(app.screens().selected() == "add" && ui::lastFocusZone() == 1, "B : retour sur la rubrique choisie" + where());
        canvas.press(ImGuiKey_GamepadDpadDown);
        frames(5);
        check(app.screens().selected() == "x:connect", "dans la liste de gauche, bas passe a la rubrique suivante (" + app.screens().selected() + ")");
        frames(2);
        canvas.save("switch_connexion");

        // Coupure du PC (app PC fermée puis rouverte) : la Switch se reconnecte toute seule.
        server.stop();
        check(waitFor(frame, [&] { return !app.connected(); }, 15000), "coupure du PC detectee");
        frames(3);
        canvas.save("switch_reconnexion");
        // Hors ligne : les jeux restent affichés (dernier état connu), les réglages du PC sont grisés.
        check(!app.model().offlineSince().empty() && !app.model().games().empty() &&
                  host.files.count("offline.txt") && host.files["offline.txt"].find("Dusklight") != std::string::npos,
              "hors ligne : dernier etat garde (offline.txt)");
        app.screens().select("all", true);
        frames(6);
        canvas.save("switch_hors_ligne");
        app.screens().select("settings", true);
        frames(4);
        canvas.save("switch_parametres_hors_ligne");
        check(holdStaying(ImGuiKey_GamepadDpadDown, 60) && holdStaying(ImGuiKey_GamepadDpadUp, 90),
              "hors ligne : parametres, haut et bas maintenus restent dans la page" + where());
        check(pressStaying(ImGuiKey_GamepadDpadUp, 6) && app.screens().selected() == "settings",
              "hors ligne : parametres, haut en haut de page reste dans la page" + where());
        check(server.start(controller, "127.0.0.1", ports.control, "PC de test", err), "app PC relancee " + err);
        check(waitFor(frame, [&] { return app.connected() && app.model().online(); }, 20000),
              "reconnexion automatique, sans rien toucher");

        // « Déconnecter » dans les paramètres du PC : la Switch oublie ce PC et ne réessaie plus.
        controller.forgetSwitch(app.identity().id);
        check(waitFor(frame, [&] { return !app.connected() && app.knownPcs().empty(); }, 15000),
              "« Deconnecter » sur le PC : la Switch est deconnectee et oublie ce PC");
        frames(20);
        check(!app.connecting() && app.lastError().find("unpaired") != std::string::npos,
              "plus de reconnexion automatique (" + app.lastError() + ")");
        canvas.save("switch_deconnectee_par_le_pc");
        server.stop();
        stopTick = true;
        ticker.join();
        controller.stop();
        host.app = nullptr;
    }
    stopTick = true;
    if (ticker.joinable()) ticker.join();

    // Lancement sans le PC : les jeux et leurs images sont relus depuis la carte SD.
    {
        size_t iconFiles = 0;
        for (const auto& [name, data] : host.files) iconFiles += name.rfind("icon_", 0) == 0 ? 1 : 0;
        so.autoConnect = false;
        remote::SwitchApp app(host, so);
        host.app = &app;
        app.start();
        for (int i = 0; i < 4; ++i) {
            app.update();
            canvas.frame([&] { app.draw(); });
        }
        const auto& games = app.model().games();
        bool icons = !games.empty();
        bool verdicts = !games.empty();
        for (const auto& g : games) {
            icons = icons && (g.iconVersion == 0 || app.model().icon(g.id) != nullptr);
            verdicts = verdicts && g.verdict != model::Verdict::Unknown && g.swKnown && g.pcKnown;
        }
        check(verdicts, "lancement sans le PC : etats des jeux connus (pas « PC non connecte »), meme si le PC "
                        "a coupe en premier");
        check(app.screens().selected() == "all" && games.size() == 3 && !app.model().offlineSince().empty(),
              "lancement sans le PC : liste des jeux affichee tout de suite (dernier etat connu)");
        check(icons && iconFiles >= 1, "lancement sans le PC : images relues depuis la carte SD (" +
                                           std::to_string(iconFiles) + " fichiers)");
        canvas.save("switch_lancement_hors_ligne");

        // Hors ligne, A sur un jeu : sa page s'ouvre et le curseur y reste, même si tout y est grisé ;
        // on peut la parcourir jusqu'en bas, puis B revient à la liste des jeux.
        auto run = [&](int n) {
            for (int i = 0; i < n; ++i) {
                app.update();
                canvas.frame([&] { app.draw(); });
            }
        };
        bool stayed = true;
        auto runInPage = [&](int n) {
            for (int i = 0; i < n; ++i) {
                run(1);
                if (ui::lastFocusZone() != 2) stayed = false;
            }
        };
        app.screens().select("all", true);
        run(4);
        canvas.press(ImGuiKey_GamepadFaceDown);
        runInPage(8);
        const bool opened = app.screens().depth() == 1;
        int smoothFrames = 0;  // le plus d'images pendant lesquelles un seul appui fait bouger la page
        for (int i = 0; i < 15; ++i) {
            canvas.press(ImGuiKey_GamepadDpadDown);
            float last = app.screens().pageScroll();
            int moving = 0;
            for (int f = 0; f < 20; ++f) {
                runInPage(1);
                const float y = app.screens().pageScroll();
                if (y != last) ++moving;
                last = y;
            }
            smoothFrames = std::max(smoothFrames, moving);
        }
        check(opened && stayed && app.screens().pageAtBottom(),
              "hors ligne : A sur un jeu ouvre sa page, le curseur y reste et la parcourt jusqu'en bas (zone " +
                  std::to_string(ui::lastFocusZone()) + ", profondeur " + std::to_string(app.screens().depth()) + ")");
        check(smoothFrames >= 4, "defilement doux : un appui fait glisser la page sur plusieurs images, sans saut (" +
                                     std::to_string(smoothFrames) + " images)");
        canvas.save("switch_jeu_hors_ligne");

        // Glissé du doigt vers le bas puis lâché : la page suit le doigt, puis continue sur son élan
        // en ralentissant, sans ouvrir l'élément sous le doigt.
        {
            ImGuiIO& io = ImGui::GetIO();
            const float before = app.screens().pageScroll();
            io.AddMousePosEvent(800.0f, 250.0f);
            io.AddMouseButtonEvent(0, true);
            run(1);
            for (int i = 1; i <= 8; ++i) {
                io.AddMousePosEvent(800.0f, 250.0f + 12.0f * static_cast<float>(i));
                run(1);
            }
            io.AddMouseButtonEvent(0, false);
            run(1);
            const float released = app.screens().pageScroll();
            float last = released;
            int coasting = 0;
            for (int f = 0; f < 120; ++f) {
                run(1);
                const float y = app.screens().pageScroll();
                if (y != last) ++coasting;
                last = y;
            }
            io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
            run(2);
            check(released < before && last < released && coasting >= 5 && app.screens().depth() == 1,
                  "glisse du doigt : la page suit le doigt puis continue sur son elan (" + std::to_string(before) + " -> " +
                      std::to_string(released) + " -> " + std::to_string(last) + ", " + std::to_string(coasting) +
                      " images)");
        }
        ui::buttons().back = true;
        run(4);
        check(app.screens().depth() == 0 && ui::lastFocusZone() == 2, "hors ligne : B revient a la liste des jeux");
        host.app = nullptr;
    }

    // Plantage vu sur la console : comme au lancement de l'app, ImGui repart de zéro (image des
    // polices vide). 1) Google Drive, retour, réseau local, curseur descendu d'un cran dans la
    // liste de gauche. 2) Réseau local, curseur descendu, retour à l'accueil, Google Drive.
    // Plusieurs polices : l'image des polices se remplit à des moments différents.
    //
    // Cause trouvée (crash.txt de la console : « src_tex->Format == dst_tex->Format ») : la
    // console ajoutait sa police avant de préparer le rendu ; la 1re image des polices était en
    // couleur, les suivantes en Alpha8, et ImGui s'arrêtait en recopiant l'une dans l'autre au
    // premier agrandissement (Drive + « Ajouter un jeu » le remplissent avec la police Nintendo).
    // Ici : on force l'agrandissement, dans les deux ordres ; le format ne doit pas changer.
    for (const bool fontFirst : {true, false}) {
        Canvas fresh(1280, 720, ui::Device::Switch, 21.0f, nullptr, fontFirst);
        ImFontAtlas* atlas = ImGui::GetIO().Fonts;
        const ImTextureFormat before = atlas->TexData ? atlas->TexData->Format : ImTextureFormat_Alpha8;
        const int firstId = atlas->TexNextUniqueID;
        for (int f = 0; f < 8 && atlas->TexNextUniqueID == firstId; ++f) {
            fresh.frame([&] {
                ImGui::Begin("##grow");
                for (int s = 12; s <= 90; s += 2) {
                    ImGui::PushFont(nullptr, static_cast<float>(s + f));
                    ImGui::TextUnformatted("MistyFile Bientôt disponible Ajouter un jeu 0123456789");
                    ImGui::PopFont();
                }
                ImGui::End();
            });
        }
        fresh.frame([] {});
        auto name = [](ImTextureFormat f) { return std::string(f == ImTextureFormat_Alpha8 ? "Alpha8" : "RGBA32"); };
        check(atlas->TexNextUniqueID > firstId && atlas->TexData && atlas->TexData->Format == before &&
                  (fontFirst || before == ImTextureFormat_Alpha8),
              std::string("image des polices agrandie sans changer de format (") +
                  (fontFirst ? "police avant le rendu, ancien ordre de la console" : "rendu avant la police") + ", " +
                  std::to_string(atlas->TexNextUniqueID - firstId) + " agrandissement(s), " +
                  name(before) + " -> " +
                  (atlas->TexData ? name(atlas->TexData->Format) : std::string("?")) + ")");
    }
    const char* const kFonts[] = {nullptr, "C:\\Windows\\Fonts\\arial.ttf", "C:\\Windows\\Fonts\\YuGothR.ttc"};
    for (int run = 0; run < 4 * static_cast<int>(std::size(kFonts)); ++run) {
        const int path = run % 2;
        const char* font = kFonts[run / 4];
        const bool fontFirst = (run / 2) % 2 == 1;  // ancien ordre de la console : police puis rendu
        if (font && !fs::exists(font)) continue;
        Canvas fresh(1280, 720, ui::Device::Switch, 21.0f, font, fontFirst);
        SimHost h(backend, fresh);
        h.files = host.files;  // PC associé, derniers jeux connus
        h.files["settings.txt"] = "mode=local\n";
        remote::SwitchAppOptions o = so;
        o.home = true;
        remote::SwitchApp app(h, o);
        h.app = &app;
        app.start();
        auto frames = [&](int n) {
            for (int i = 0; i < n; ++i) {
                app.update();
                fresh.frame([&] { app.draw(); });
            }
        };
        auto tap = [&](ImGuiKey key, int n = 1) {
            for (int i = 0; i < n; ++i) {
                fresh.press(key);
                frames(4);
            }
        };
        auto back = [&] {
            ui::buttons().back = true;
            frames(4);
        };
        const char* name = path == 0 ? "Drive puis local" : "local puis Drive";
        frames(4);
        if (path == 0) {
            tap(ImGuiKey_GamepadDpadLeft);
            tap(ImGuiKey_GamepadFaceDown);  // Google Drive
            check(!app.atHome() && !app.localMode(), std::string("demarrage neuf, ") + name + " : page Google Drive");
            back();
            check(app.atHome(), std::string("demarrage neuf, ") + name + " : retour a l'accueil");
            tap(ImGuiKey_GamepadDpadRight);
            tap(ImGuiKey_GamepadFaceDown);  // Réseau local
            check(app.localMode(), std::string("demarrage neuf, ") + name + " : reseau local");
            frames(6);
            tap(ImGuiKey_GamepadDpadDown);
            frames(20);
            tap(ImGuiKey_GamepadDpadDown, 3);
            tap(ImGuiKey_GamepadDpadUp, 4);
        } else {
            tap(ImGuiKey_GamepadFaceDown);  // Réseau local (curseur dessus)
            check(app.localMode(), std::string("demarrage neuf, ") + name + " : reseau local");
            frames(6);
            tap(ImGuiKey_GamepadDpadDown);
            frames(20);
            for (int i = 0; i < 4 && !app.atHome(); ++i) back();
            check(app.atHome(), std::string("demarrage neuf, ") + name + " : retour a l'accueil");
            tap(ImGuiKey_GamepadDpadLeft);
            tap(ImGuiKey_GamepadFaceDown);  // Google Drive
            check(!app.atHome() && !app.localMode(), std::string("demarrage neuf, ") + name + " : page Google Drive");
            frames(20);
        }
        check(true, std::string("demarrage neuf, ") + name + " : pas de plantage (police " +
                        (font ? fs::path(font).filename().string() : std::string("segoeui.ttf")) + ", " +
                        std::to_string(ImGui::GetIO().Fonts->TexNextUniqueID - 1) + " image(s) de police" +
                        (fontFirst ? ", police avant le rendu)" : ")"));
        h.app = nullptr;
    }

    // Accueil et page Google Drive en français : aucun texte de l'interface raccourci.
    {
        Canvas fresh(1280, 720, ui::Device::Switch, 21.0f, switchFont);
        SimHost h(backend, fresh);
        h.files = host.files;
        h.files["settings.txt"] = "lang=fr\nmode=local\n";
        remote::SwitchAppOptions o = so;
        o.home = true;
        o.autoConnect = false;
        remote::SwitchApp app(h, o);
        h.app = &app;
        app.start();
        auto frames = [&](int n) {
            for (int i = 0; i < n; ++i) {
                app.update();
                fresh.frame([&] { app.draw(); });
            }
        };
        frames(4);
        fresh.save("switch_accueil_fr");
        app.chooseMode(ui::AppMode::Cloud);
        frames(4);
        fresh.save("switch_drive_compte_fr");
        check(std::string(i18n::language()) == "fr" && !app.atHome() && !app.localMode(),
              "accueil et page Google Drive en francais");
        h.app = nullptr;
        i18n::setLanguage("en");
    }
}

std::string readAll(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// Mode Google Drive de l'app Switch, avec un faux Google partagé avec un PC en mode Google Drive :
// connexion, liste propre à ce mode, jeu venu du Drive à ajouter, envoi et réception, compte
// gardé chiffré sur la carte SD, captures en deux langues.
void runSwitchDrive(const fs::path& work) {
    std::cout << "Interface Switch : mode Google Drive" << std::endl;
    Fixture fx(work / "switch-drive");
    pc::FakeBackend backend(fx.swRoot);
    auto google = std::make_shared<pc::testing::FakeGoogle>();
    google->pendingPolls = 1000000;  // le code reste affiché jusqu'à approveNow()
    std::string err;

    const char* switchFont = std::getenv("MISTYFILE_UITEST_FONT");
    if (switchFont && !*switchFont) switchFont = nullptr;
    Canvas canvas(1280, 720, ui::Device::Switch, 21.0f, switchFont);
    SimHost host(backend, canvas);
    host.temp = fx.root / "drive-tmp";
    host.files["settings.txt"] = "mode=cloud\n";
    remote::SwitchAppOptions so;
    so.ports = proto::Ports::fromBase(47950);
    so.version = "1.0.0";
    so.autoConnect = false;
    so.http = google;
    so.googleClient = pc::testing::kTestClient;

    remote::SwitchApp app(host, so);
    host.app = &app;
    app.start();
    remote::DriveModel& drive = app.drive();
    auto frames = [&](int n) {
        for (int i = 0; i < n; ++i) {
            app.update();
            canvas.frame([&] { app.draw(); });
        }
    };
    auto pump = [&] { frames(1); };
    auto tap = [&](ImGuiKey key, int n = 1) {
        for (int i = 0; i < n; ++i) {
            canvas.press(key);
            frames(4);
        }
    };
    // Plus rien en cours (vérifié plusieurs fois de suite : les résultats arrivent par messages).
    auto settle = [&] {
        int calm = 0;
        return waitFor(
            pump,
            [&] {
                bool pending = drive.active();
                for (const auto& g : drive.games()) pending = pending || g.pending > 0;
                calm = pending ? 0 : calm + 1;
                return calm >= 5;
            },
            30000);
    };
    auto verdict = [&](const std::string& name) { return verdictOf(drive, name); };

    // --- Connexion
    frames(4);
    check(app.atHome() && host.ipAsked == 0, "Drive Switch : accueil, rien demande");
    app.chooseMode(ui::AppMode::Cloud);
    frames(4);
    check(app.cloudMode() && drive.hasClient() && !drive.online() && app.screens().selected() == "x:google",
          "Drive Switch : page du compte Google, pas encore connecte");
    canvas.save("switch_drive_compte");
    drive.signIn();
    check(waitFor(pump, [&] { return drive.account().state == ui::GoogleAccount::State::Waiting; }, 10000),
          "Drive Switch : code affiche");
    frames(3);
    canvas.save("switch_drive_code");
    google->approveNow();
    check(waitFor(pump, [&] { return drive.online(); }, 15000), "Drive Switch : connecte apres l'accord sur la page de Google");
    frames(3);
    canvas.save("switch_drive_connecte");
    {
        std::string refresh;
        {
            std::lock_guard<std::mutex> lock(google->m);
            refresh = google->lastRefresh;
        }
        const std::string saved = host.files["google_account.txt"];
        check(!refresh.empty() && !saved.empty() && saved.find(refresh) == std::string::npos,
              "Drive Switch : compte garde sur la carte SD, chiffre (jeton illisible)");
    }

    // --- Les jeux de cette Switch, envoyés sur Google Drive
    std::string dusk, pixel, aventure;
    for (const auto& g : fx.games) {
        const std::string id = drive.addGame(g, err);
        (g.official ? aventure : g.name == "Dusklight" ? dusk : pixel) = id;
    }
    frames(1);  // la liste affichée est refaite à l'image suivante
    check(!dusk.empty() && !pixel.empty() && !aventure.empty() && drive.games().size() == 3,
          "Drive Switch : trois jeux de la console ajoutes " + err);
    check(drive.addGame(fx.games[0], err).empty(), "Drive Switch : meme emplacement refuse (" + err + ")");
    err.clear();
    settle();
    {
        // Comme en mode local, sans le PC : .nro rangé avec la save, forwarder du même nom, jeu officiel.
        const ui::IconImage* d = iconNamed(drive, "Dusklight");
        const ui::IconImage* p = iconNamed(drive, "Pixel Quest");
        const ui::IconImage* a = iconNamed(drive, "Aventure Officielle");
        check(d && p && a && d->width == 128 && colorAt(*d, 0.1f, kDuskNro) && colorAt(*p, 0.1f, kPixelApp) &&
                  colorAt(*a, 0.1f, kAventureIcon) && google->count("icon") == 0,
              "Drive Switch : images faites sur la Switch des l'ajout (.nro, forwarder, jeu officiel)");
    }
    drive.syncAll(model::SyncMode::Smart);
    check(settle() && verdict("Dusklight") == model::Verdict::UpToDate && verdict("Pixel Quest") == model::Verdict::UpToDate &&
              verdict("Aventure Officielle") == model::Verdict::UpToDate,
          "Drive Switch : trois saves envoyees sur Google Drive");
    check(google->count("icon") == 3, "Drive Switch : leurs images envoyees avec les saves (" +
                                          std::to_string(google->count("icon")) + ")");
    {
        cloud::GameList list;
        const bool read = cloud::listFromJson(host.files["drive_games.json"], list);
        check(read && list.games.size() == 3 && list.games[0].pcDir.empty(),
              "Drive Switch : liste propre au mode Google Drive, gardee sur la carte SD (drive_games.json)");
    }

    // --- Un PC en mode Google Drive change Dusklight et envoie un nouveau jeu.
    DrivePc pcSide;
    const fs::path pcGames = fx.root / "pcdrive" / "jeux";
    bool pcReady = pcSide.start(fx.root / "pcdrive", "Mon PC", 47940, google, err) && pcSide.signIn(*google);
    check(pcReady, "Drive Switch : un PC connecte au meme compte " + err);
    auto pcPump = [&] { pcSide.pump(); };
    writeFile(pcGames / "Dusklight" / "slot0.sav", std::string(130000, 'D'));
    writeFile(pcGames / "StarGarden" / "garden.sav", std::string(2000, 's'));
    const std::string pcDusk = pcSide.add("Dusklight", "sdmc:/switch/Dusklight/saves", pcGames / "Dusklight");
    const std::string pcStar = pcSide.add("Star Garden", "sdmc:/switch/StarGarden", pcGames / "StarGarden");
    settleCloud(pcPump, pcSide.cloud);
    pcSide.cloud.sync(pcDusk, model::SyncMode::Push);
    pcSide.cloud.sync(pcStar, model::SyncMode::Smart);
    pcReady = settleCloud(pcPump, pcSide.cloud) && verdictOf(pcSide.cloud, "Star Garden") == model::Verdict::UpToDate &&
              verdictOf(pcSide.cloud, "Dusklight") == model::Verdict::UpToDate;
    check(pcReady, "Drive Switch : le PC envoie Dusklight et Star Garden");
    // Images du PC (jeux de son mode local, mêmes emplacements) : Dusklight a déjà celle de la
    // Switch sur le Drive, que le PC reçoit et affiche ; Star Garden n'en a pas : celle du PC y va.
    writeTestPng(fx.root / "pcdrive" / "dusk.png", 64, kRed, kYellow);
    writeTestPng(fx.root / "pcdrive" / "star.png", 64, kGreen, kBlue);
    const std::string pcLocalDusk = localGameWithImage(pcSide.controller, "Dusklight", "sdmc:/switch/Dusklight/saves",
                                                       pcGames / "Dusklight", fx.root / "pcdrive" / "dusk.png");
    const bool starImage = !localGameWithImage(pcSide.controller, "Star Garden", "sdmc:/switch/StarGarden",
                                               pcGames / "StarGarden", fx.root / "pcdrive" / "star.png").empty();
    pcSide.cloud.checkAll();
    settleCloud(pcPump, pcSide.cloud);
    {
        const ui::IconImage* pcDusk = iconNamed(pcSide.cloud, "Dusklight");
        check(!pcLocalDusk.empty() && starImage && google->count("icon") == 4 && pcDusk && colorAt(*pcDusk, 0.1f, kDuskNro),
              "Drive Switch : le PC affiche l'image faite par la Switch, envoie la sienne pour le jeu qui n'en a pas (" +
                  std::to_string(google->count("icon")) + ")");
    }

    writeFile(fx.swRoot / "sd" / "switch" / "PixelQuest" / "save" / "game.dat", std::string(3500, 'q'));
    drive.checkAll();
    settle();
    const model::GameInfo* star = gameNamed(drive, "Star Garden");
    const std::string starId = star ? star->id : std::string();
    std::string seen;  // statuts obtenus, affichés en cas d'échec
    for (const auto& g : drive.games()) seen += " " + g.name + "=" + std::to_string(static_cast<int>(g.verdict));
    const bool statusesOk = verdict("Dusklight") == model::Verdict::SwitchNewer &&
                            verdict("Pixel Quest") == model::Verdict::PcNewer &&
                            verdict("Aventure Officielle") == model::Verdict::UpToDate && star && star->driveOnly;
    check(statusesOk, "Drive Switch : plus recent sur le Drive, plus recent sur la Switch, a jour, seulement sur le Drive" +
                          (statusesOk ? std::string() : " (" + seen + " )"));
    {
        const ui::IconImage* duskIcon = iconNamed(drive, "Dusklight");
        const ui::IconImage* starIcon = iconNamed(drive, "Star Garden");
        check(duskIcon && starIcon && duskIcon->width == 128 && duskIcon->height == 128 && colorAt(*duskIcon, 0.1f, kDuskNro) &&
                  starIcon->width == 128 && colorAt(*starIcon, 0.25f, kGreen) && colorAt(*starIcon, 0.75f, kBlue),
              "Drive Switch : image du PC recue pour le jeu seulement sur le Drive (128 x 128), la sienne gardee");
        size_t kept = 0;
        for (const auto& [name, text] : host.files) kept += name.rfind("dicon_", 0) == 0 && text.size() == 12 + 128 * 128 * 4;
        check(kept == 4 && host.files.count("drive_icons.txt"), "Drive Switch : images gardees sur la carte SD");
    }

    // --- Captures, en anglais puis en français
    ui::Screens& screens = app.screens();
    for (const char* lang : {"en", "fr"}) {
        const std::string suffix = std::string(lang) == "en" ? "" : "_fr";
        i18n::setLanguage(lang);
        ImGui::GetCurrentContext()->NavCursorVisible = true;  // curseur de la manette affiché
        screens.select("all");
        frames(4);
        canvas.save("switch_drive_tous_les_jeux" + suffix);
        screens.select("game:" + dusk, true);  // curseur dans la page (sinon la liste de gauche reprend « Jeux »)
        frames(4);
        canvas.save("switch_drive_jeu_plus_recent" + suffix);
        screens.select("game:" + pixel, true);
        frames(4);
        canvas.save("switch_drive_jeu_plus_recent_switch" + suffix);
        screens.select("game:" + starId, true);
        frames(4);
        canvas.save("switch_drive_jeu_a_ajouter" + suffix);
        screens.select("add");
        frames(4);
        canvas.save("switch_drive_ajouter" + suffix);
        screens.select("settings");
        frames(4);
        canvas.save("switch_drive_parametres" + suffix);
        screens.select("settings", true);
        frames(4);
        tap(ImGuiKey_GamepadDpadDown, 15);
        check(screens.pageAtBottom(), std::string("Drive Switch : bas des parametres (") + lang + ")");
        canvas.save("switch_drive_parametres_bas" + suffix);  // copies sur la carte SD, puis sur Google Drive
        screens.select("x:google");
        frames(4);
        canvas.save("switch_drive_compte_connecte" + suffix);
        // « Recevoir » sur Dusklight : la save de cette Switch serait remplacée, confirmation.
        // Ce bouton est à droite de « Envoyer » (une ligne) ou sous « Synchroniser » (deux
        // lignes) : la disposition dépend de la longueur des textes.
        const std::string receive = i18n::translate("Receive from Google Drive");
        bool asked = false;
        for (const auto& path : {std::vector<ImGuiKey>{ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadDpadRight},
                                 std::vector<ImGuiKey>{ImGuiKey_GamepadDpadDown}}) {
            screens.select("game:" + dusk, true);
            frames(4);
            for (ImGuiKey k : path) tap(k);
            tap(ImGuiKey_GamepadFaceDown);
            asked = screens.dialogTitle().find(receive) != std::string::npos;
            if (asked) break;
            if (screens.dialogOpen()) {  // autre bouton (« Envoyer ») : annulé
                ui::buttons().back = true;
                frames(4);
            }
        }
        check(asked, std::string("Drive Switch : recevoir demande confirmation (") + lang + ")");
        canvas.save("switch_drive_confirmation" + suffix);
        ui::buttons().back = true;  // B : annulé
        frames(4);
        check(!screens.dialogOpen() && verdict("Dusklight") == model::Verdict::SwitchNewer,
              std::string("Drive Switch : reception annulee, rien change (") + lang + ")");
        // « Retirer ce jeu de la liste » (dernière ligne de la page) : trois choix, curseur sur « Annuler ».
        screens.select("game:" + pixel, true);
        frames(4);
        tap(ImGuiKey_GamepadDpadDown, 25);
        canvas.save("switch_drive_jeu_reglages" + suffix);  // copies sur la carte SD, puis sur Google Drive
        tap(ImGuiKey_GamepadFaceDown);
        check(screens.dialogOpen() && screens.dialogTitle().find("Pixel Quest") != std::string::npos,
              std::string("Drive Switch : retrait, trois choix affiches (") + lang + ")");
        canvas.save("switch_drive_retirer" + suffix);
        ui::buttons().back = true;  // B : annulé
        frames(4);
        check(!screens.dialogOpen() && gameNamed(drive, "Pixel Quest"), std::string("Drive Switch : retrait annule (") + lang + ")");
        // Tour de chaque page (textes raccourcis relevés, voir g_cut).
        std::vector<std::string> ids;  // copie : la liste peut être refaite pendant les images
        for (const auto& g : drive.games()) ids.push_back(g.id);
        for (const auto& id : ids) {
            screens.select("game:" + id, true);
            frames(4);
        }
    }
    i18n::setLanguage("en");
    screens.select("all");
    frames(3);

    // --- Image changée sur le PC : remplacée sur le Drive, puis sur la Switch à sa vérification.
    {
        const model::GameInfo* before = gameNamed(drive, "Dusklight");
        const uint32_t oldVersion = before ? before->iconVersion : 0;
        writeTestPng(fx.root / "pcdrive" / "dusk2.png", 64, kPurple, kPurple);
        pcSide.controller.setIcon(pcLocalDusk, "file", pc::pathToUtf8(fx.root / "pcdrive" / "dusk2.png"));
        pcSide.cloud.checkAll();
        settleCloud(pcPump, pcSide.cloud);
        check(google->count("icon") == 4, "Drive Switch : image changee sur le PC, remplacee sur le Drive (pas en double)");
        drive.checkAll();
        settle();
        const model::GameInfo* after = gameNamed(drive, "Dusklight");
        const ui::IconImage* image = iconNamed(drive, "Dusklight");
        check(after && after->iconVersion != oldVersion && image && colorAt(*image, 0.5f, kPurple),
              "Drive Switch : nouvelle image sur la Switch apres sa verification");
    }
    // --- Image choisie sur la Switch (le forwarder de Pixel Quest pour Dusklight) : faite ici, elle
    // remplace celle du Drive, puis le PC la reçoit.
    {
        drive.setIcon(dusk, "title", "0500C0DE00000000");
        settle();
        const model::GameInfo* g = gameNamed(drive, "Dusklight");
        const ui::IconImage* image = iconNamed(drive, "Dusklight");
        check(g && g->iconSource == "title:0500C0DE00000000" && image && colorAt(*image, 0.1f, kPixelApp) &&
                  google->count("icon") == 4,
              "Drive Switch : forwarder choisi pour l'image, faite sur la Switch et remplacee sur le Drive");
        pcSide.cloud.checkAll();
        settleCloud(pcPump, pcSide.cloud);
        const ui::IconImage* pcImage = iconNamed(pcSide.cloud, "Dusklight");
        check(pcImage && colorAt(*pcImage, 0.1f, kPixelApp) && google->count("icon") == 4,
              "Drive Switch : le PC recoit l'image choisie sur la Switch (et ne renvoie pas la sienne)");
    }
    // --- Copies sur Google Drive : un seul réglage, enregistré sur le Drive, le même sur la Switch
    // et sur le PC. Les copies de chaque appareil restent réglées à part.
    {
        const int pcOwn = pcSide.controller.settings().backupsToKeep;
        const int swOwn = drive.settings().backupsToKeep;
        check(pcSide.cloud.settings().driveBackups == cloud::kDefaultDriveKeep &&
                  drive.settings().driveBackups == cloud::kDefaultDriveKeep,
              "Drive Switch : copies sur le Drive, 10 par defaut sur la Switch et sur le PC");
        model::Settings next = pcSide.cloud.settings();
        next.driveBackups = 3;
        check(pcSide.cloud.setSettings(next, err) && pcSide.cloud.settings().driveBackups == 3 &&
                  settleCloud(pcPump, pcSide.cloud) && pcSide.cloud.settings().driveBackups == 3 &&
                  google->find("root").size() == 1 && google->find("root")[0].props["keep"] == "3",
              "Drive Switch : le PC regle 3 copies sur le Drive (enregistre sur le Drive) " + err);
        drive.checkAll();
        settle();
        check(drive.settings().driveBackups == 3 && drive.settings().backupsToKeep == swOwn &&
                  pcSide.controller.settings().backupsToKeep == pcOwn,
              "Drive Switch : la Switch voit le reglage du PC ; les copies de chaque appareil ne changent pas");
        check(drive.updateGame(dusk, "drive-backups", {"5"}, err) && settle() && gameNamed(drive, "Dusklight") &&
                  gameNamed(drive, "Dusklight")->driveKeep == 5 && gameNamed(drive, "Dusklight")->backupsKeep == -1,
              "Drive Switch : la Switch regle 5 copies sur le Drive pour Dusklight " + err);
        check(drive.updateGame(starId, "drive-backups", {"1"}, err) && settle() && gameNamed(drive, "Star Garden") &&
                  gameNamed(drive, "Star Garden")->driveKeep == 1,
              "Drive Switch : reglable aussi pour un jeu seulement sur le Drive " + err);
        check(!drive.updateGame(dusk, "drive-backups", {"101"}, err) && !drive.updateGame(dusk, "drive-backups", {"x"}, err),
              "Drive Switch : nombre de copies douteux refuse");
        pcSide.cloud.checkAll();
        settleCloud(pcPump, pcSide.cloud);
        const model::GameInfo* pcGame = gameNamed(pcSide.cloud, "Dusklight");
        const model::GameInfo* pcStarGame = gameNamed(pcSide.cloud, "Star Garden");
        check(pcGame && pcGame->driveKeep == 5 && pcGame->backupsKeep == -1 && pcStarGame && pcStarGame->driveKeep == 1,
              "Drive Switch : le PC voit les reglages faits sur la Switch");
        err.clear();
        check(pcSide.cloud.updateGame(pcStar, "drive-backups", {"-1"}, err) && settleCloud(pcPump, pcSide.cloud) &&
                  gameNamed(pcSide.cloud, "Star Garden")->driveKeep == -1,
              "Drive Switch : le PC remet Star Garden au reglage general " + err);
        drive.checkAll();
        settle();
        check(gameNamed(drive, "Star Garden") && gameNamed(drive, "Star Garden")->driveKeep == -1,
              "Drive Switch : la Switch le voit aussi");
    }
    pcSide.stop();

    // --- Jeu venu du Drive ajouté à cette Switch, puis reçu ; les autres synchronisés.
    err.clear();
    check(drive.updateGame(starId, "add", {}, err), "Drive Switch : Star Garden ajoute a cette Switch " + err);
    settle();
    star = gameNamed(drive, "Star Garden");
    check(star && !star->driveOnly && drive.games().size() == 4, "Drive Switch : Star Garden dans la liste de la Switch");
    drive.syncAll(model::SyncMode::Smart);
    const bool synced = settle() && verdict("Star Garden") == model::Verdict::UpToDate &&
                        verdict("Dusklight") == model::Verdict::UpToDate && verdict("Pixel Quest") == model::Verdict::UpToDate;
    check(synced, "Drive Switch : tout synchronise");
    check(readAll(fx.swRoot / "sd" / "switch" / "StarGarden" / "garden.sav") == std::string(2000, 's') &&
              readAll(fx.swRoot / "sd" / "switch" / "Dusklight" / "saves" / "slot0.sav") == std::string(130000, 'D'),
          "Drive Switch : saves recues sur la Switch, a l'identique");
    {
        std::error_code ec;
        check(fs::is_empty(host.temp, ec) && !ec, "Drive Switch : aucun fichier de passage laisse");
    }

    // --- Retour à l'accueil puis au mode Google Drive : compte et liste relus sur la carte SD.
    app.goHome();
    frames(4);
    check(app.atHome(), "Drive Switch : retour a l'accueil");
    app.chooseMode(ui::AppMode::Cloud);
    check(waitFor(pump, [&] { return drive.online() && drive.games().size() == 4; }, 15000),
          "Drive Switch : de retour, toujours connecte, avec ses 4 jeux");
    settle();
    {
        const ui::IconImage* dusk = iconNamed(drive, "Dusklight");
        const ui::IconImage* star = iconNamed(drive, "Star Garden");
        check(dusk && star && colorAt(*dusk, 0.1f, kPixelApp) && colorAt(*star, 0.75f, kBlue),
              "Drive Switch : de retour, images relues sur la carte SD");
    }

    // --- Déconnexion : les images de ce compte sont effacées de la carte SD.
    drive.signOut();
    settle();
    {
        bool left = host.files.count("drive_icons.txt") > 0;
        for (const auto& [name, text] : host.files) left = left || name.rfind("dicon_", 0) == 0;
        check(!drive.online() && !left && !iconNamed(drive, "Dusklight"), "Drive Switch : deconnexion, images effacees");
    }
    host.app = nullptr;
}

}  // namespace

// Choix de la console (app PC), puis partie 3DS / DS : mode local avec une fausse 3DS, et mode
// Google Drive. Comme dans l'app, les écrans de cette partie sont dessinés dans un ConsoleScope.
void runPc3ds(const fs::path& work) {
    std::cout << "Interface PC : choix de la console, partie 3DS / DS" << std::endl;
    const fs::path root = work / "pc-3ds";
    std::string err;
    Canvas canvas(1180, 760, ui::Device::Pc, 17.0f);
    TestPlatform platform(true);
    {
        ui::Home home(platform);
        home.setVersion("1.0.0");
        home.focusConsole(Console::Switch);
        Console console = Console::N3ds;
        bool picked = false, back = false;
        auto frames = [&](ui::AppMode mode) {
            for (int i = 0; i < 3; ++i) canvas.frame([&] { picked = home.drawConsoles(mode, console, back) || picked; });
        };
        frames(ui::AppMode::Cloud);
        check(!picked && !back, "choix de la console : rien de choisi tout seul");
        canvas.save("pc_consoles");
        i18n::setLanguage("fr");
        frames(ui::AppMode::Local);
        canvas.save("pc_consoles_fr");
        ui::AppMode mode = ui::AppMode::Local;
        for (int i = 0; i < 3; ++i) canvas.frame([&] { home.draw(mode); });
        canvas.save("pc_accueil_fr");
        i18n::setLanguage("en");
        home.focusConsole(Console::Switch);
        frames(ui::AppMode::Cloud);
        canvas.press(ImGuiKey_GamepadDpadRight);
        frames(ui::AppMode::Cloud);
        canvas.press(ImGuiKey_GamepadFaceDown);
        frames(ui::AppMode::Cloud);
        check(picked && console == Console::N3ds && !back, "choix de la console : droite puis A choisit la 3DS");
        ui::buttons().back = true;
        picked = false;
        frames(ui::AppMode::Cloud);
        check(back && !picked, "choix de la console : B revient a l'accueil");
        ui::buttons().back = false;
        home.releaseTextures();
    }

    // --- Mode local
    const std::string tid = "0004000000ABCD00", tid2 = "0004000000EF0100";
    const fs::path console = root / "console";
    writeFile(console / "3ds" / tid / "name.txt", "Aventure 3DS");
    writeFile(console / "3ds" / tid / "icon.jpg", fakeIconJpeg(200, 60, 40, 250, 190, 80));
    writeFile(console / "3ds" / tid / "save" / "main", std::string(90000, 'm'));
    writeFile(console / "card" / tid / "name.txt", "Aventure 3DS");
    writeFile(console / "card" / tid / "save" / "main", std::string(40000, 'k'));
    writeFile(console / "3ds" / tid2 / "name.txt", "Course 3DS");
    writeFile(console / "3ds" / tid2 / "save" / "main", std::string(1000, 'c'));
    writeFile(console / "sd" / "roms" / "nds" / "saves" / "Aventure DS.sav", std::string(65536, 'n'));
    writeFile(console / "sd" / "roms" / "nds" / "saves" / "Puzzle DS.sav", std::string(8192, 'p'));
    writeFile(root / "pc" / "ds" / "Puzzle DS.sav", std::string(8192, 'p'));
    writeFile(root / "data" / "config.ini", "[app]\npc_name=Mon PC\n");
    pc::FakeBackend backend(console, Console::N3ds);
    pc::Controller controller;
    pc::ControllerOptions co;
    co.localOnly = true;
    co.console = Console::N3ds;
    co.ports = proto::Ports::fromBase(47920);
    co.dataDir = root / "data";
    check(controller.start(co, err), "partie 3DS demarree " + err);
    FakeAgent agentSide(backend, co.ports, controller);
    auto pump = [&] { controller.tick(); };
    check(waitFor(pump, [&] { return controller.online(); }, 5000), "fausse 3DS connectee");

    ui::Screens screens(controller, platform);
    screens.setConsole(Console::N3ds);
    screens.setVersion("1.0.0");
    auto frames = [&](int n) {
        for (int i = 0; i < n; ++i) {
            controller.tick();
            canvas.frame([&] {
                const i18n::ConsoleScope scope(consoleName(Console::N3ds));
                screens.draw();
            });
        }
    };
    auto press = [&](ImGuiKey key) {
        canvas.press(key);
        frames(3);
    };
    auto waitPage = [&] {  // listes demandées à la 3DS : le temps de la réponse
        for (int i = 0; i < 40; ++i) {
            frames(1);
            sleepMs(5);
        }
    };
    auto focusPage = [&](const std::string& key) {
        ImGui::GetCurrentContext()->NavCursorVisible = true;
        screens.select(key, true);
        frames(4);
    };
    frames(3);
    canvas.save("pc_3ds_vide");

    // Ajout d'un jeu 3DS à la manette : type déjà sur « Jeu 3DS », jeu choisi sur la 3DS, dossier du PC.
    focusPage("add");
    canvas.save("pc_3ds_ajouter");
    press(ImGuiKey_GamepadDpadDown);
    press(ImGuiKey_GamepadDpadDown);
    press(ImGuiKey_GamepadFaceDown);
    waitPage();
    canvas.save("pc_3ds_choisir_jeu");
    press(ImGuiKey_GamepadFaceDown);
    frames(4);
    canvas.save("pc_3ds_ajouter_jeu_choisi");
    platform.folder = pc::pathToUtf8(root / "pc" / "aventure");
    press(ImGuiKey_GamepadDpadDown);
    press(ImGuiKey_GamepadFaceDown);
    frames(4);
    canvas.save("pc_3ds_ajouter_pret");

    model::NewGame ctr;
    ctr.platform = Platform::Ctr;
    ctr.titleId = tid;
    ctr.name = ctr.titleName = "Aventure 3DS";
    ctr.pcDir = pc::pathToUtf8(root / "pc" / "aventure");
    const std::string ctrId = controller.addGame(ctr, err);
    check(!ctrId.empty(), "jeu 3DS ajoute " + err);
    model::NewGame puzzle;
    puzzle.platform = Platform::Nds;
    puzzle.name = "Puzzle DS";
    puzzle.sdPath = "sdmc:/roms/nds/saves/Puzzle DS.sav";
    puzzle.pcDir = pc::pathToUtf8(root / "pc" / "ds" / "Puzzle DS.sav");
    const std::string puzzleId = controller.addGame(puzzle, err);
    check(!puzzleId.empty(), "jeu DS ajoute " + err);
    ctr.card = true;  // le même jeu en cartouche
    ctr.pcDir = pc::pathToUtf8(root / "pc" / "aventure-cartouche");
    const std::string cardId = controller.addGame(ctr, err);
    check(!cardId.empty(), "jeu 3DS en cartouche ajoute " + err);
    ctr.card = false;
    check(waitFor(pump, [&] { return settled(controller, 3); }, 15000), "statuts et images prets (3DS)");
    screens.select("all");
    frames(3);
    canvas.save("pc_3ds_tous_les_jeux");
    screens.select("game:" + ctrId);
    frames(3);
    canvas.save("pc_3ds_jeu");
    screens.select("game:" + cardId);
    frames(3);
    canvas.save("pc_3ds_cartouche");
    writeFile(console / "card" / tid / "absent", "");  // cartouche retirée
    controller.check(cardId);
    check(waitFor(pump, [&] { return settled(controller, 3) && controller.find(cardId)->verdict == model::Verdict::Busy; }, 15000),
          "cartouche retiree : vue par le PC");
    frames(3);
    canvas.save("pc_3ds_cartouche_absente");
    screens.select("game:" + puzzleId);
    frames(3);
    canvas.save("pc_3ds_jeu_ds");

    // Ajout d'un jeu DS : son fichier .sav sur la 3DS, puis celui du PC (nom proposé : le même).
    focusPage("add");
    press(ImGuiKey_GamepadDpadDown);
    press(ImGuiKey_GamepadFaceDown);
    canvas.save("pc_3ds_ajouter_ds");
    press(ImGuiKey_GamepadDpadDown);
    press(ImGuiKey_GamepadFaceDown);
    waitPage();
    canvas.save("pc_3ds_choisir_sav");

    for (const char* lang : {"fr"}) {
        model::Settings s = controller.settings();
        s.language = lang;
        check(controller.setSettings(s, err), "partie 3DS : francais");
        frames(3);
        canvas.save("pc_3ds_choisir_sav_fr");
        screens.select("game:" + puzzleId);
        frames(3);
        canvas.save("pc_3ds_jeu_ds_fr");
        screens.select("game:" + ctrId);
        frames(3);
        canvas.save("pc_3ds_jeu_fr");
        screens.select("game:" + cardId);
        frames(3);
        canvas.save("pc_3ds_cartouche_absente_fr");
        screens.select("add");
        frames(3);
        canvas.save("pc_3ds_ajouter_fr");
        screens.select("settings");
        frames(3);
        canvas.save("pc_3ds_parametres_fr");
        s.language = "en";
        controller.setSettings(s, err);
    }
    screens.releaseTextures();

    // --- Mode Google Drive : la partie 3DS de la même liste
    auto google = std::make_shared<pc::testing::FakeGoogle>();
    google->pendingPolls = 1000000;
    pc::Controller swController;
    pc::ControllerOptions so;
    so.localOnly = true;
    so.ports = proto::Ports::fromBase(47925);
    so.dataDir = root / "drive-data";
    writeFile(so.dataDir / "config.ini", "[app]\npc_name=Mon PC\n");
    check(swController.start(so, err), "partie Switch demarree " + err);
    pc::CloudModel cloud(swController);
    cloud.addLocal(controller);
    pc::CloudOptions o;
    o.dataDir = so.dataDir;
    o.tempDir = root / "temp";
    o.http = google;
    o.client = pc::testing::kTestClient;
    check(cloud.start(o, err), "mode Google Drive demarre " + err);
    auto cloudPump = [&] {
        controller.tick();
        swController.tick();
        cloud.tick();
    };
    cloud.signIn();
    waitFor(cloudPump, [&] { return cloud.account().state == pc::GoogleAccount::State::Waiting; }, 10000);
    google->approveNow();
    check(waitFor(cloudPump, [&] { return cloud.online(); }, 15000), "3DS, mode Google Drive : connecte");
    cloud.setConsole(Console::N3ds);
    ctr.pcDir = pc::pathToUtf8(root / "pc" / "aventure-drive");
    writeFile(root / "pc" / "aventure-drive" / "main", std::string(90000, 'x'));
    const std::string cloudCtr = cloud.addGame(ctr, err);
    const std::string cloudNds = cloud.addGame(puzzle, err);
    settleCloud(cloudPump, cloud);
    cloud.syncAll(model::SyncMode::Smart);
    check(settleCloud(cloudPump, cloud) && verdictOf(cloud, "Puzzle DS") == model::Verdict::UpToDate &&
              verdictOf(cloud, "Aventure 3DS") == model::Verdict::UpToDate,
          "3DS, mode Google Drive : jeux envoyes");
    check(iconNamed(cloud, "Aventure 3DS"), "3DS, mode Google Drive : image du jeu du mode local reprise");
    ui::Screens cloudScreens(cloud, platform);
    cloudScreens.setCloud(true);
    cloudScreens.setConsole(Console::N3ds);
    cloudScreens.setVersion("1.0.0");
    auto cloudFrames = [&](int n) {
        for (int i = 0; i < n; ++i) {
            cloudPump();
            canvas.frame([&] {
                const i18n::ConsoleScope scope(consoleName(Console::N3ds));
                cloudScreens.draw();
            });
        }
    };
    cloudFrames(3);
    canvas.save("pc_3ds_drive_jeux");
    i18n::setLanguage("fr");
    cloudScreens.select("game:" + cloudNds);
    cloudFrames(3);
    canvas.save("pc_3ds_drive_jeu_ds_fr");
    cloudScreens.select("add");
    cloudFrames(3);
    canvas.save("pc_3ds_drive_ajouter_fr");
    i18n::setLanguage("en");
    cloudScreens.releaseTextures();
    cloud.stop();
    swController.stop();
    controller.stop();
}

int main(int argc, char** argv) {
    pc::setupConsole();
    const auto args = pc::utf8Args(argc, argv);
    if (args.size() < 2) {
        std::cout << "Usage : mistyfile-uitest <dossier de sortie>" << std::endl;
        return 2;
    }
    g_out = pc::normalizeDir(pc::pathFromUtf8(args[1]));
    std::error_code ec;
    fs::remove_all(g_out, ec);
    fs::create_directories(g_out);
    std::string err;
    net::init(err);
    ui::setEllipsizeHook(noteCut);
    std::cout << "Sons de l'interface" << std::endl;
    checkSoundShapes();
    runPc(g_out / "work");
    runPcDrive(g_out / "work");
    runPc3ds(g_out / "work");
    runSwitch(g_out / "work");  // sons notés à partir de là (voir g_heard)
    runSwitchDrive(g_out / "work");
    ui::setSoundPlayer(nullptr);
    ui::setEllipsizeHook(nullptr);
    std::cout << std::endl;
    for (const auto& t : g_cut) std::cout << "  raccourci : " << t << std::endl;
    check(g_cut.empty(), "aucun texte de l'interface raccourci par « … » (" + std::to_string(g_cut.size()) + ")");
    net::cleanup();
    std::cout << std::endl << (g_failures == 0 ? "TOUT EST OK" : std::to_string(g_failures) + " ECHEC(S)") << std::endl;
    return g_failures == 0 ? 0 : 1;
}
