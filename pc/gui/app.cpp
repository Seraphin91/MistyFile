#include "app.hpp"

#include <d3d11.h>

#include "imgui.h"
#include "fs_tree.hpp"
#include "i18n.hpp"
#include "pc_util.hpp"
#include "widgets.hpp"

namespace sb::gui {

App::~App() { shutdown(); }

bool App::init(HWND hwnd, ID3D11Device* device, const AppOptions& options, std::string& err) {
    hwnd_ = hwnd;
    device_ = device;
    options_ = options;

    pc::ControllerOptions co;
    co.localOnly = options.localOnly;
    co.wake = [hwnd] { PostMessageW(hwnd, WM_APP, 0, 0); };
    if (!controller_.start(co, err)) return false;
    started_ = true;
    const std::string bindIp = options.localOnly ? "127.0.0.1" : "0.0.0.0";
    if (!control_.start(controller_, bindIp, co.ports.control, controller_.settings().pcName, controlError_)) {
        controller_.addLog(trf("Remote control from the Switch unavailable: {0}", controlError_));
    }

    screens_ = std::make_unique<ui::Screens>(controller_, *this);
    screens_->setVersion(kAppVersion);
    screens_->setExtras({{"log", N_("Log"), ui::Glyph::Log, [this] { drawLogPage(); }, true}});
    screens_->setSettingsExtra([this] { drawSettingsExtra(); });
    screens_->setHomeHandler([this] { goHome(); });

    home_ = std::make_unique<ui::Home>(*this);
    home_->setVersion(kAppVersion);
    home_->focus(ui::modeFromKey(controller_.homeMode()));
    return true;
}

void App::shutdown() {
    if (home_) {
        home_->releaseTextures();
        home_.reset();
    }
    if (screens_) {
        screens_->releaseTextures();
        screens_.reset();
    }
    control_.stop();
    if (started_) {
        controller_.stop();
        started_ = false;
    }
}

void App::tick() {
    if (started_) controller_.tick();
}

void App::frame() {
    ImGui::GetStyle().FontScaleMain = controller_.settings().textScale;
    watchPairing();
    switch (view_) {
        case View::Home: {
            ui::AppMode mode = ui::AppMode::Local;
            if (home_->draw(mode)) openMode(mode);
            break;
        }
        case View::Cloud:
            if (home_->drawCloudSoon()) goHome();
            break;
        case View::Local: screens_->draw(); break;
    }
}

void App::openMode(ui::AppMode mode) {
    controller_.setHomeMode(ui::modeKey(mode));
    view_ = mode == ui::AppMode::Cloud ? View::Cloud : View::Local;
}

void App::goHome() {
    home_->focus(view_ == View::Cloud ? ui::AppMode::Cloud : ui::AppMode::Local);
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

// Une Switch demande à s'associer : on affiche le code qu'il faut taper sur la Switch.
void App::watchPairing() {
    auto pending = controller_.pendingPairing();
    if (pending && pending != shownPairing_ && !pending->finished) {
        view_ = View::Local;  // le code s'affiche dans les écrans du mode local
        shownPairing_ = pending;
        shownTries_ = pending->triesLeft.load();
        ui::DialogSpec d;
        d.tag = "pairing";
        d.title = tr("New Switch");
        d.text = pairingText(*pending);
        d.highlight = secure::formatCode(pending->code);
        d.noLabel = tr("Refuse");
        d.onNo = [this] { controller_.answerPairing(false); };
        screens_->ask(std::move(d));
        if (hwnd_ && GetForegroundWindow() != hwnd_) {
            FLASHWINFO flash{sizeof(FLASHWINFO), hwnd_, FLASHW_ALL | FLASHW_TIMERNOFG, 0, 0};
            FlashWindowEx(&flash);
        }
    }
    if (shownPairing_ && !shownPairing_->finished && shownPairing_->triesLeft.load() != shownTries_) {
        shownTries_ = shownPairing_->triesLeft.load();
        screens_->setDialogText("pairing", pairingText(*shownPairing_));
    }
    if (shownPairing_ && shownPairing_->finished) {
        screens_->dismiss("pairing");
        if (shownPairing_->success) {
            screens_->message(tr("Switch paired"),
                              trf("\"{0}\" is now paired with this PC over an encrypted connection. It will reconnect automatically. To unpair it: Settings, \"Paired Switch consoles\".",
                                  shownPairing_->switchName));
        } else if (shownPairing_->decision.load() != 0) {
            screens_->message(tr("Pairing cancelled"), shownPairing_->why);
        }
        shownPairing_.reset();
    }
}

bool App::requestClose() {
    if (!controller_.working()) return true;
    view_ = View::Local;  // transfert demandé par la Switch pendant l'accueil : la question s'affiche là
    if (!screens_->dialogOpen()) {
        screens_->confirm(tr("Quit MistyFile?"),
                          tr("A transfer is in progress. If you quit now, it is cancelled and the destination save data is left untouched."),
                          tr("Quit"), [this] { closeConfirmed_ = true; }, true);
    }
    return false;
}

bool App::isActive() const { return controller_.working() || (screens_ && screens_->dialogOpen()); }

// ================================================================= Pages propres au PC

void App::drawLogPage() {
    using namespace ui;
    bigTitle(tr("Log"), 1.45f);
    textDim(tr("Events since MistyFile was opened (most recent first)."));
    spacing(0.6f);
    const auto& log = controller_.log();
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

void App::drawSettingsExtra() {
    using namespace ui;
    sectionTitle(tr("Paired Switch consoles"));
    textDim(tr("A paired Switch reconnects automatically. All traffic is encrypted (ChaCha20-Poly1305) and MistyFile refuses anything that does not come from the local network."));
    spacing(0.3f);
    const auto paired = controller_.pairedSwitches();
    if (paired.empty()) {
        textDim(tr("None yet. On the Switch, enter this PC's IP address: a code will appear here, then enter it on the Switch."));
    }
    const std::string connectedId = controller_.engineStatus().peerId;
    for (const auto& sw : paired) {
        std::string sub = sw.id == connectedId ? std::string(tr("Connected now")) : trf("Paired on {0}", i18n::date(sw.added));
        if (sw.id != connectedId && !sw.lastSeen.empty()) sub += " · " + trf("last seen {0}", i18n::date(sw.lastSeen));
        if (listRowSub(("##pair" + sw.id).c_str(), sw.name, sub, tr("Unpair"), col::kRed)) {
            const std::string id = sw.id;
            screens_->confirm(trf("Unpair \"{0}\"?", sw.name),
                              tr("It is disconnected right away (after the current transfer). To connect again, a new code will have to be entered on the Switch."),
                              tr("Unpair"), [this, id] { controller_.forgetSwitch(id); }, true);
        }
    }
    sectionTitle(tr("Folders"));
    if (listRow("##backups", tr("PC backups"), tr("Open"))) {
        const auto dir = controller_.backupRoot();
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        openFolder(pc::pathToUtf8(dir));
    }
    if (listRow("##data", tr("MistyFile settings and log"), tr("Open"))) openFolder(pc::pathToUtf8(controller_.dataDir()));
    if (!controlError_.empty()) {
        spacing(0.4f);
        textColored(col::kOrange, trf("Remote control from the Switch unavailable: {0}", controlError_));
    }
    if (options_.localOnly) {
        spacing(0.4f);
        textColored(col::kOrange, tr("Test mode: MistyFile only listens on this PC (127.0.0.1)."));
    }
}

// ================================================================= ui::Platform

std::string App::pickPcFolder(const std::string& initial, const std::string& title) {
    return pickFolder(hwnd_, initial, title);
}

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
