#include "app.hpp"

#include <d3d11.h>
#include <shellapi.h>

#include "imgui.h"
#include "fs_tree.hpp"
#include "google_page.hpp"
#include "i18n.hpp"
#include "pc_util.hpp"
#include "widgets.hpp"

namespace sb::gui {

App::~App() { shutdown(); }

bool App::init(HWND hwnd, ID3D11Device* device, const AppOptions& options, std::string& err) {
    hwnd_ = hwnd;
    device_ = device;
    options_ = options;

    const std::function<void()> wake = [hwnd] { PostMessageW(hwnd, WM_APP, 0, 0); };
    if (!startPart(Console::Switch, options, wake, err)) return false;
    // Partie 3DS : si elle ne démarre pas (ports déjà pris), le reste de l'app marche quand même.
    Part& n3ds = part(Console::N3ds);
    if (!startPart(Console::N3ds, options, wake, n3ds.startError)) {
        main().addLog(trf("3DS on the local network unavailable: {0}", n3ds.startError));
    }
    shared_ = sharedOf(parts_[0]);  // réglages de l'app : ceux de la partie Switch au départ
    if (n3ds.started) applyShared(n3ds, shared_);

    // Mode Google Drive : jeux synchronisés avec Google Drive.
    cloud_ = std::make_unique<pc::CloudModel>(main());
    if (n3ds.started) cloud_->addLocal(n3ds.controller);
    pc::CloudOptions cloudOptions;
    cloudOptions.wake = wake;
    std::string cloudErr;
    if (!cloud_->start(cloudOptions, cloudErr)) main().addLog("Google Drive · " + cloudErr);
    for (Part& p : parts_) makeScreens(p);

    home_ = std::make_unique<ui::Home>(*this);
    home_->setVersion(kAppVersion);
    home_->focus(ui::modeFromKey(main().homeMode()));
    return true;
}

bool App::startPart(Console console, const AppOptions& options, const std::function<void()>& wake, std::string& err) {
    Part& p = part(console);
    p.console = console;
    const i18n::ConsoleScope scope(consoleName(console));
    pc::ControllerOptions co;
    co.localOnly = options.localOnly;
    co.console = console;
    co.ports = proto::Ports::forConsole(console);
    co.setLanguage = console == Console::Switch;
    co.wake = wake;
    if (!p.controller.start(co, err)) return false;
    p.started = true;
    const std::string bindIp = options.localOnly ? "127.0.0.1" : "0.0.0.0";
    if (!p.control.start(p.controller, bindIp, co.ports.control, p.controller.settings().pcName, p.controlError)) {
        p.controller.addLog(trf("Remote control from the Switch unavailable: {0}", p.controlError));
    }
    return true;
}

void App::makeScreens(Part& p) {
    const i18n::ConsoleScope scope(consoleName(p.console));
    p.local = std::make_unique<ui::Screens>(p.controller, *this);
    p.local->setConsole(p.console);
    p.local->setVersion(kAppVersion);
    p.local->setExtras({{"log", N_("Log"), ui::Glyph::Log, [this, &p] { drawLogPage(p.controller); }, true}});
    p.local->setSettingsExtra([this, &p] { drawSettingsExtra(p); });
    p.local->setHomeHandler([this] { goHome(); });
    if (!options_.localOnly) p.local->setOfflineHelp([this] { drawFirewallHelp(); });

    p.cloud = std::make_unique<ui::Screens>(*cloud_, *this);
    p.cloud->setCloud(true);
    p.cloud->setConsole(p.console);
    p.cloud->setVersion(kAppVersion);
    p.cloud->setExtras({{"google", N_("Google account"), ui::Glyph::Cloud, [this, &p] { drawGooglePage(p); }, false},
                        {"log", N_("Log"), ui::Glyph::Log, [this] { drawLogPage(main()); }, true}});
    p.cloud->setSettingsExtra([this, &p] { drawCloudSettingsExtra(p); });
    p.cloud->setHomeHandler([this] { goHome(); });
    // Pas encore connecté : la page du compte Google s'ouvre d'abord.
    if (!cloud_->online()) p.cloud->select("x:google");
}

ui::Screens& App::shownScreens() {
    Part& p = part(console_);
    return view_ == View::Cloud ? *p.cloud : *p.local;
}

// Nom du PC, langue, taille du texte et nombre de copies : changés dans une partie (ou depuis une
// console), ils changent dans l'autre.
App::Shared App::sharedOf(const Part& part) {
    const model::Settings& s = part.controller.settings();
    return Shared{s.pcName, s.language, s.backupsToKeep, s.textScale};
}

void App::applyShared(Part& part, const Shared& shared) {
    model::Settings s = part.controller.settings();
    s.pcName = shared.pcName;
    s.language = shared.language;
    s.backupsToKeep = shared.backups;
    s.textScale = shared.textScale;
    std::string ignored;
    part.controller.setSettings(s, ignored);
}

void App::shareSettings() {
    for (Part& p : parts_) {
        if (!p.started) continue;
        const Shared now = sharedOf(p);
        if (now == shared_) continue;
        shared_ = now;
        for (Part& other : parts_) {
            if (&other != &p && other.started) applyShared(other, now);
        }
        return;
    }
}

void App::shutdown() {
    if (home_) {
        home_->releaseTextures();
        home_.reset();
    }
    for (Part& p : parts_) {
        for (auto* screens : {&p.local, &p.cloud}) {
            if (!*screens) continue;
            (*screens)->releaseTextures();
            screens->reset();
        }
    }
    if (cloud_) {
        cloud_->stop();  // avant les contrôleurs, dont il lit la configuration
        cloud_.reset();
    }
    for (Part& p : parts_) {
        p.control.stop();
        if (p.started) p.controller.stop();
        p.started = false;
    }
}

void App::tick() {
    if (!parts_[0].started) return;
    for (Part& p : parts_) {
        if (p.started) p.controller.tick();
    }
    shareSettings();
    if (cloud_) cloud_->tick();
    watchFirewall();
}

// Pare-feu Windows : la console se connecte à ce PC sur le réseau local (rien à ouvrir sur la box).
void App::watchFirewall() {
    using namespace std::chrono;
    if (options_.localOnly) return;
    if (firewallCheck_.valid() && firewallCheck_.wait_for(seconds(0)) == std::future_status::ready) {
        firewall_ = firewallCheck_.get();
    }
    if (firewallAllow_.valid() && firewallAllow_.wait_for(seconds(0)) == std::future_status::ready) {
        const std::string err = firewallAllow_.get();
        if (err.empty()) main().addLog(tr("Windows Firewall: MistyFile allowed on private networks (local network only)."));
        else part(console_).local->message(tr("Windows Firewall"), err);
        firewallNext_ = {};  // vérifié de nouveau tout de suite
    }
    // Le réseau peut changer (profil passé en « Privé »...) : vérifié de temps en temps.
    const auto now = steady_clock::now();
    if (view_ != View::Local || part(console_).controller.online() || firewallCheck_.valid() || firewallAllow_.valid() ||
        now < firewallNext_) {
        return;
    }
    // Bloqué : l'utilisateur est peut-être en train de corriger, on suit de près.
    const bool blocked = firewall_ == firewall::State::Blocked || firewall_ == firewall::State::PublicNetwork;
    firewallNext_ = now + seconds(blocked ? 15 : 60);
    const HWND hwnd = hwnd_;
    firewallCheck_ = std::async(std::launch::async, [hwnd] {
        const firewall::State state = firewall::check();
        PostMessageW(hwnd, WM_APP, 0, 0);  // résultat affiché sans attendre
        return state;
    });
}

void App::drawFirewallHelp() {
    const ui::FirewallNotice notice = firewall_ == firewall::State::Blocked         ? ui::FirewallNotice::Blocked
                                      : firewall_ == firewall::State::PublicNetwork ? ui::FirewallNotice::PublicNetwork
                                                                                    : ui::FirewallNotice::None;
    switch (ui::drawFirewallNotice(notice, firewallAllow_.valid())) {
        case ui::FirewallAction::OpenNetworkSettings:
            ShellExecuteW(hwnd_, L"open", L"ms-settings:network-status", nullptr, nullptr, SW_SHOWNORMAL);
            break;
        case ui::FirewallAction::Allow: {
            const HWND hwnd = hwnd_;
            firewallAllow_ = std::async(std::launch::async, [hwnd] {
                std::string err;
                firewall::requestAllow(hwnd, err);
                PostMessageW(hwnd, WM_APP, 0, 0);
                return err;
            });
            break;
        }
        case ui::FirewallAction::None: break;
    }
}

void App::frame() {
    ImGui::GetStyle().FontScaleMain = main().settings().textScale;
    for (Part& p : parts_) {
        if (p.started) watchPairing(p);
    }
    switch (view_) {
        case View::Home:
            if (!home_->draw(mode_)) break;
            main().setHomeMode(ui::modeKey(mode_));
            home_->focusConsole(main().homeConsole());
            view_ = View::Consoles;
            break;
        case View::Consoles: {
            Console console = Console::Switch;
            bool back = false;
            if (home_->drawConsoles(mode_, console, back)) openConsole(console);
            else if (back) goHome();
            break;
        }
        case View::Cloud:
        case View::Local: {
            const i18n::ConsoleScope scope(consoleName(console_));
            shownScreens().draw();
            break;
        }
    }
}

void App::openConsole(Console console) {
    main().setHomeConsole(console);
    console_ = console;
    cloud_->setConsole(console);
    view_ = mode_ == ui::AppMode::Cloud ? View::Cloud : View::Local;
    if (view_ == View::Cloud) cloud_->activate();
    Part& p = part(console);
    if (view_ == View::Local && !p.started) {
        p.local->message(tr("Local network"), trf("3DS on the local network unavailable: {0}", p.startError));
    }
}

void App::goHome() {
    home_->focus(mode_);
    view_ = View::Home;
}

namespace {

std::string pairingText(const pc::PairingRequest& r) {
    std::string text = trf("\"{0}\" ({1}) wants to connect to this PC.\nEnter this code on the Switch:", r.switchName, r.ip);
    const int left = r.triesLeft.load();
    if (left < secure::kMaxCodeTries) text += "\n\n" + trn("Wrong code. {0} try left.", "Wrong code. {0} tries left.", left);
    return text;
}

}  // namespace

// Une console demande à s'associer : on affiche le code qu'il faut taper dessus.
void App::watchPairing(Part& p) {
    const i18n::ConsoleScope scope(consoleName(p.console));
    auto pending = p.controller.pendingPairing();
    if (pending && pending != p.shownPairing && !pending->finished) {
        // Le code s'affiche dans les écrans du mode local de cette console.
        mode_ = ui::AppMode::Local;
        console_ = p.console;
        cloud_->setConsole(p.console);
        view_ = View::Local;
        p.shownPairing = pending;
        p.shownTries = pending->triesLeft.load();
        ui::DialogSpec d;
        d.tag = "pairing";
        d.title = tr("New Switch");
        d.text = pairingText(*pending);
        d.highlight = secure::formatCode(pending->code);
        d.noLabel = tr("Refuse");
        d.onNo = [&p] { p.controller.answerPairing(false); };
        p.local->ask(std::move(d));
        if (hwnd_ && GetForegroundWindow() != hwnd_) {
            FLASHWINFO flash{sizeof(FLASHWINFO), hwnd_, FLASHW_ALL | FLASHW_TIMERNOFG, 0, 0};
            FlashWindowEx(&flash);
        }
    }
    if (p.shownPairing && !p.shownPairing->finished && p.shownPairing->triesLeft.load() != p.shownTries) {
        p.shownTries = p.shownPairing->triesLeft.load();
        p.local->setDialogText("pairing", pairingText(*p.shownPairing));
    }
    if (p.shownPairing && p.shownPairing->finished) {
        p.local->dismiss("pairing");
        if (p.shownPairing->success) {
            p.local->message(tr("Switch paired"),
                              trf("\"{0}\" is now paired with this PC over an encrypted connection. It will reconnect automatically. To unpair it: Settings, \"Paired Switch consoles\".",
                                  p.shownPairing->switchName));
        } else if (p.shownPairing->decision.load() != 0) {
            p.local->message(tr("Pairing cancelled"), p.shownPairing->why);
        }
        p.shownPairing.reset();
    }
}

bool App::requestClose() {
    const Part* working = nullptr;  // partie qui transfère en mode local : celle affichée d'abord
    for (const Part* p : {&part(console_), &parts_[0], &parts_[1]}) {
        if (!working && p->started && p->controller.working()) working = p;
    }
    const bool drive = cloud_ && cloud_->transferring();
    if (!working && !drive) return true;
    // La question s'affiche dans le mode qui transfère (celui affiché s'il transfère aussi).
    const bool shownWorks = view_ == View::Cloud ? drive : view_ == View::Local && working && working->console == console_;
    if (!shownWorks) {
        if (working) {
            console_ = working->console;
            cloud_->setConsole(console_);
        }
        view_ = working ? View::Local : View::Cloud;
        mode_ = working ? ui::AppMode::Local : ui::AppMode::Cloud;
    }
    const i18n::ConsoleScope scope(consoleName(console_));
    ui::Screens& screens = shownScreens();
    if (!screens.dialogOpen()) {
        screens.confirm(tr("Quit MistyFile?"),
                        tr("A transfer is in progress. If you quit now, it is cancelled and the destination save data is left untouched."),
                        tr("Quit"), [this] { closeConfirmed_ = true; }, true);
    }
    return false;
}

bool App::isActive() const {
    for (const Part& p : parts_) {
        if (p.started && p.controller.working()) return true;
        if ((p.local && p.local->dialogOpen()) || (p.cloud && p.cloud->dialogOpen())) return true;
    }
    return cloud_ && cloud_->active();
}

// ================================================================= Pages propres au PC

void App::drawLogPage(const pc::Controller& controller) {
    using namespace ui;
    bigTitle(tr("Log"), 1.45f);
    textDim(tr("Events since MistyFile was opened (most recent first)."));
    spacing(0.6f);
    const auto& log = controller.log();
    if (log.empty()) {
        textDim(tr("Nothing yet."));
        return;
    }
    for (auto it = log.rbegin(); it != log.rend(); ++it) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(it->c_str());
        ImGui::PopTextWrapPos();
        separator();
    }
}

void App::drawSettingsExtra(Part& p) {
    using namespace ui;
    sectionTitle(tr("Paired Switch consoles"));
    textDim(tr("A paired Switch reconnects automatically. All traffic is encrypted (ChaCha20-Poly1305) and MistyFile refuses anything that does not come from the local network."));
    spacing(0.3f);
    const auto paired = p.controller.pairedSwitches();
    if (paired.empty()) {
        textDim(tr("None yet. On the Switch, enter this PC's IP address: a code will appear here, then enter it on the Switch."));
    }
    const std::string connectedId = p.controller.engineStatus().peerId;
    for (const auto& sw : paired) {
        std::string sub = sw.id == connectedId ? std::string(tr("Connected now")) : trf("Paired on {0}", i18n::date(sw.added));
        if (sw.id != connectedId && !sw.lastSeen.empty()) sub += " · " + trf("last seen {0}", i18n::date(sw.lastSeen));
        if (listRowSub(("##pair" + sw.id).c_str(), sw.name, sub, tr("Unpair"), col::kRed)) {
            const std::string id = sw.id;
            p.local->confirm(trf("Unpair \"{0}\"?", sw.name),
                              tr("It is disconnected right away (after the current transfer). To connect again, a new code will have to be entered on the Switch."),
                              tr("Unpair"), [&p, id] { p.controller.forgetSwitch(id); }, true);
        }
    }
    drawFolderRows(p.controller);
    for (const std::string* why : {&p.startError, &p.controlError}) {
        if (why->empty()) continue;
        spacing(0.4f);
        textColored(col::kOrange, trf("Remote control from the Switch unavailable: {0}", *why));
    }
    if (options_.localOnly) {
        spacing(0.4f);
        textColored(col::kOrange, tr("Test mode: MistyFile only listens on this PC (127.0.0.1)."));
    }
}

void App::drawFolderRows(const pc::Controller& controller) {
    using namespace ui;
    sectionTitle(tr("Folders"));
    if (listRow("##backups", tr("PC backups"), tr("Open"))) {
        const auto dir = controller.backupRoot();
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        openFolder(pc::pathToUtf8(dir));
    }
    if (listRow("##data", tr("MistyFile settings and log"), tr("Open"))) openFolder(pc::pathToUtf8(controller.dataDir()));
}

// ================================================================= Mode Google Drive

void App::drawGooglePage(Part& p) {
    ui::drawGooglePage(*cloud_, *p.cloud, openWebPage,
                       [this](const std::string& text) { return copyToClipboard(hwnd_, text); });
}

void App::drawCloudSettingsExtra(Part& p) {
    ui::drawGoogleSettingsRows(*cloud_, *p.cloud);
    drawFolderRows(main());
}

// ================================================================= ui::Platform

std::string App::pickPcFolder(const std::string& initial, const std::string& title) {
    return pickFolder(hwnd_, initial, title);
}

std::string App::pickSaveFile(const std::string& initial, const std::string& suggestion, const std::string& title) {
    return gui::pickSaveFile(hwnd_, initial, suggestion, title);
}

std::string App::emulatorSaveDir(const std::string& titleId) { return pc::emulatorSaveDir(titleId); }

std::string App::pickImageFile() { return gui::pickImageFile(hwnd_); }

bool App::openFolder(const std::string& path) { return openInExplorer(path); }

ImTextureID App::createTexture(int width, int height, const uint8_t* rgba) {
    if (!device_ || width <= 0 || height <= 0) return ImTextureID_Invalid;
    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = static_cast<UINT>(width);
    desc.Height = static_cast<UINT>(height);
    // Niveaux de détail (mipmaps) : l'image 256 x 256 reste nette une fois réduite dans la liste.
    desc.MipLevels = 0;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    desc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    ID3D11Texture2D* texture = nullptr;
    if (FAILED(device_->CreateTexture2D(&desc, nullptr, &texture)) || !texture) return ImTextureID_Invalid;
    D3D11_SHADER_RESOURCE_VIEW_DESC view = {};
    view.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    view.Texture2D.MipLevels = static_cast<UINT>(-1);
    ID3D11ShaderResourceView* srv = nullptr;
    device_->CreateShaderResourceView(texture, &view, &srv);
    ID3D11DeviceContext* context = nullptr;
    device_->GetImmediateContext(&context);
    if (context) {
        context->UpdateSubresource(texture, 0, nullptr, rgba, static_cast<UINT>(width) * 4, 0);
        if (srv) context->GenerateMips(srv);
        context->Release();
    }
    texture->Release();
    return srv ? static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(srv)) : ImTextureID_Invalid;
}

void App::destroyTexture(ImTextureID id) {
    if (id == ImTextureID_Invalid) return;
    reinterpret_cast<ID3D11ShaderResourceView*>(static_cast<uintptr_t>(id))->Release();
}

}  // namespace sb::gui
