#include "screens.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <initializer_list>
#include <set>

#include "agent.hpp"
#include "i18n.hpp"
#include "imgui_internal.h"
#include "sound.hpp"
#include "tree.hpp"

namespace sb::ui {
namespace {

#include "logo_rgba.inc"

using model::GameInfo;
using model::SyncMode;
using model::Verdict;

enum Zone { kZoneNone = 0, kZoneSidebar = 1, kZonePage = 2, kZoneDialog = 3 };

bool sw() { return isSwitch(); }
bool navActive() { return GImGui->NavCursorVisible; }

// Mode Google Drive (PC) : l'autre côté est Google Drive, pas la Switch. Fixé par draw().
bool g_cloud = false;
bool cloud() { return g_cloud; }

// "Envoyer" part toujours de l'appareil où l'on est. Mode Google Drive : Push va de cet
// appareil (PC ou Switch) vers Google Drive.
SyncMode sendMode() { return sw() && !cloud() ? SyncMode::Pull : SyncMode::Push; }
SyncMode fetchMode() { return sw() && !cloud() ? SyncMode::Push : SyncMode::Pull; }

std::string modeLabel(SyncMode m) {
    if (m == SyncMode::Smart) return tr("Sync");
    if (cloud()) return m == SyncMode::Push ? tr("Send to Google Drive") : tr("Receive from Google Drive");
    if (m == sendMode()) return sw() ? tr("Send to PC") : tr("Send to Switch");
    return sw() ? tr("Receive from PC") : tr("Receive from Switch");
}

std::string modeLabelAll(SyncMode m) {
    if (m == SyncMode::Smart) return tr("Sync all");
    if (cloud()) return m == SyncMode::Push ? tr("Send all to Google Drive") : tr("Receive all from Google Drive");
    if (m == sendMode()) return sw() ? tr("Send all to PC") : tr("Send all to Switch");
    return sw() ? tr("Receive all from PC") : tr("Receive all from Switch");
}

// Mode Google Drive sur la Switch : cette Switch d'un côté, Google Drive de l'autre.
std::string cloudHelpTextSwitch(const GameInfo& g, bool online) {
    switch (g.verdict) {
        case Verdict::NotConfigured:
            return tr("This game's save data is on Google Drive. Add it to this Switch (below), then receive it.");
        case Verdict::Unknown:
            if (!online) return tr("Sign in to Google to use Google Drive (\"Google account\" on the left).");
            return tr("Comparing save data…");
        case Verdict::UpToDate:
            return tr("Google Drive and this Switch have the same save data.");
        case Verdict::PcNewer:
            return tr("This Switch has newer save data: \"Sync\" sends it to Google Drive.");
        case Verdict::SwitchNewer:
            return tr("Google Drive has newer save data: \"Sync\" copies it to this Switch.");
        case Verdict::OnlyPc:
            return tr("The save data only exists on this Switch: \"Sync\" copies it to Google Drive.");
        case Verdict::OnlySwitch:
            return tr("The save data only exists on Google Drive: \"Sync\" copies it to this Switch.");
        case Verdict::NoSave:
            return tr("No save data on Google Drive or on this Switch. Start the game once, then come back here.");
        default:
            return "";
    }
}

// Mode Google Drive : textes d'aide d'un jeu (cet appareil d'un côté, Google Drive de l'autre).
std::string cloudHelpText(const GameInfo& g, bool online) {
    if (sw()) return cloudHelpTextSwitch(g, online);
    switch (g.verdict) {
        case Verdict::NotConfigured:
            if (g.driveOnly) {
                return tr("This game's save data is on Google Drive. Choose its PC folder (below), then receive it.");
            }
            return tr("Choose the PC folder of the save data (settings below).");
        case Verdict::Unknown:
            if (!online) return tr("Sign in to Google to use Google Drive (\"Google account\" on the left).");
            return tr("Comparing save data…");
        case Verdict::UpToDate:
            return tr("Google Drive and the PC have the same save data.");
        case Verdict::PcNewer:
            return tr("The PC has newer save data: \"Sync\" sends it to Google Drive.");
        case Verdict::SwitchNewer:
            return tr("Google Drive has newer save data: \"Sync\" copies it to the PC.");
        case Verdict::OnlyPc:
            return tr("The save data only exists on the PC: \"Sync\" copies it to Google Drive.");
        case Verdict::OnlySwitch:
            return tr("The save data only exists on Google Drive: \"Sync\" copies it to the PC.");
        case Verdict::NoSave:
            return tr("No save data on Google Drive or on the PC. Start the game once, then come back here.");
        default:
            return "";
    }
}

std::string saveText(bool known, bool exists, uint64_t files, uint64_t bytes) {
    if (!known) return "?";
    if (!exists) return tr("No save data");
    return trn("{0} file", "{0} files", files) + " · " + humanSize(bytes);
}

std::string helpText(const GameInfo& g, bool online) {
    if (g.pending > 0) return tr("Transfer in progress, please wait.");
    if (cloud()) {
        std::string text = cloudHelpText(g, online);
        if (!text.empty()) return text;
    }
    switch (g.verdict) {
        case Verdict::NotConfigured:
            return tr("Choose where the save data is on the Switch and the PC folder (settings below).");
        case Verdict::Unknown:
            if (!online) return sw() ? tr("The PC is not connected.") : tr("Open MistyFile on the Switch and connect it to this PC.");
            return tr("Comparing save data…");
        case Verdict::UpToDate:
            return tr("The Switch and the PC have the same save data.");
        case Verdict::PcNewer:
            return sw() ? tr("The PC has newer save data: \"Sync\" copies it to this Switch.")
                        : tr("The PC has newer save data: \"Sync\" sends it to the Switch.");
        case Verdict::SwitchNewer:
            return sw() ? tr("This Switch has newer save data: \"Sync\" sends it to the PC.")
                        : tr("The Switch has newer save data: \"Sync\" copies it to the PC.");
        case Verdict::OnlyPc:
            return sw() ? tr("The save data only exists on the PC: \"Sync\" copies it to this Switch.")
                        : tr("The save data only exists on the PC: \"Sync\" copies it to the Switch.");
        case Verdict::OnlySwitch:
            return tr("The save data only exists on the Switch: \"Sync\" copies it to the PC.");
        case Verdict::Conflict:
            return tr("Both saves have changed since the last sync. Choose the one to keep: send it or receive it.");
        case Verdict::NoSave:
            return tr("No save data on the Switch or on the PC. Start the game once, then come back here.");
        case Verdict::Busy:
            return tr("The game is running on the Switch: close it (HOME, then X) to sync.");
        case Verdict::Error:
            return g.errorText.empty() ? tr("Unable to read one of the two saves.") : g.errorText;
    }
    return "";
}

std::string iconSourceText(const std::string& source) {
    if (source.empty() || source == "auto") return tr("Automatic");
    if (source == "auto-none") return tr("Automatic (none found)");
    if (source.rfind("title:", 0) == 0) return tr("Installed game or app");
    if (source.rfind("nro:", 0) == 0) return tr(".nro file");
    if (source == "file") return tr("PC image");
    if (source == "none") return tr("Default");
    return source;
}

// Pour comparer des noms : minuscules, lettres et chiffres seulement.
std::string matchKey(const std::string& text) {
    std::string out;
    for (unsigned char c : text) {
        if (std::isalnum(c)) out += static_cast<char>(std::tolower(c));
    }
    return out;
}

// Ressemblance entre le nom d'une app installée et un homebrew : 2 identique, 1 l'un contient l'autre.
int nameMatch(const std::string& app, const std::string& game) {
    const std::string a = matchKey(app), g = matchKey(game);
    if (a.empty() || g.size() < 3) return 0;
    if (a == g) return 2;
    return (a.find(g) != std::string::npos || g.find(a) != std::string::npos) ? 1 : 0;
}

std::string lastComponent(std::string path) {
    while (!path.empty() && (path.back() == '/' || path.back() == '\\')) path.pop_back();
    const size_t cut = path.find_last_of("/\\");
    std::string name = cut == std::string::npos ? path : path.substr(cut + 1);
    if (name.size() > 4 && name.compare(name.size() - 4, 4, ".nro") == 0) name.resize(name.size() - 4);
    return name;
}

std::string sdParent(const std::string& path) {
    const std::string norm = agent::normalizeSdPath(path);
    const size_t slash = norm.find_last_of('/');
    if (norm.size() <= 6 || slash == std::string::npos || slash < 6) return "sdmc:/";
    return norm.substr(0, slash);
}

std::string sdJoin(const std::string& dir, const std::string& name) {
    return !dir.empty() && dir.back() == '/' ? dir + name : dir + "/" + name;
}

// Chemins Windows (le PC peut être vu depuis la Switch).
std::string pcJoin(const std::string& dir, const std::string& name) {
    return !dir.empty() && (dir.back() == '\\' || dir.back() == '/') ? dir + name : dir + "\\" + name;
}

std::string pcParent(std::string path) {
    if (path.size() <= 3) return "";  // "C:\" : retour aux emplacements
    while (path.size() > 3 && (path.back() == '\\' || path.back() == '/')) path.pop_back();
    const size_t cut = path.find_last_of("\\/");
    if (cut == std::string::npos) return "";
    std::string parent = path.substr(0, cut);
    if (parent.size() == 2 && parent[1] == ':') parent += "\\";
    return parent;
}

// Garde la fin du texte ("…\Saves\Jeu") pour tenir dans width.
std::string fitTail(const std::string& text, float width) {
    if (ImGui::CalcTextSize(text.c_str()).x <= width) return text;
    const char* dots = "\xE2\x80\xA6";
    const float limit = width - ImGui::CalcTextSize(dots).x;
    size_t start = text.size();
    while (start > 0) {
        size_t prev = start - 1;
        while (prev > 0 && (static_cast<unsigned char>(text[prev]) & 0xC0) == 0x80) --prev;
        if (ImGui::CalcTextSize(text.c_str() + prev).x > limit) break;
        start = prev;
    }
    return dots + text.substr(start);
}

bool isNro(const std::string& name) {
    if (name.size() < 4) return false;
    std::string ext = name.substr(name.size() - 4);
    for (auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext == ".nro";
}

// Boutons les uns à côté des autres, à la ligne quand la place manque.
struct ButtonFlow {
    bool first = true;
    bool add(const std::string& label, ButtonStyle style, bool enabled) {
        const float w = buttonWidth(label.c_str());
        if (!first) {
            ImGui::SameLine(0.0f, em(0.6f));
            if (ImGui::GetContentRegionAvail().x < w) ImGui::NewLine();
        }
        first = false;
        return button(label.c_str(), style, w, enabled);
    }
};

// Où se trouve la version la plus récente de la save : "Switch", "PC", "both" (les deux) ou "".
// À jour : d'où venait la save à la dernière synchro.
std::string latestSide(const GameInfo& g) {
    // Mode Google Drive : « pc » est cet appareil (le PC, ou la Switch), l'autre côté Google Drive.
    const char* self = cloud() && sw() ? "Switch" : "PC";
    const char* other = cloud() ? "Google Drive" : "Switch";
    switch (g.verdict) {
        case Verdict::PcNewer:
        case Verdict::OnlyPc:
            return self;
        case Verdict::SwitchNewer:
        case Verdict::OnlySwitch:
            return other;
        case Verdict::Conflict:
            return "both";
        default:
            break;
    }
    if (cloud()) {
        if (g.lastFrom == "drive") return other;
        if (g.lastFrom == "pc" || g.lastFrom == "switch") return self;
        return "";
    }
    if (g.lastFrom == "switch") return other;
    if (g.lastFrom == "pc") return self;
    return "";
}

std::string cloudLatestDetailSwitch(const GameInfo& g) {
    switch (g.verdict) {
        case Verdict::PcNewer:
            return tr("On this Switch (newer than on Google Drive)");
        case Verdict::SwitchNewer:
            return tr("On Google Drive (newer than on this Switch)");
        case Verdict::OnlyPc:
            return tr("On this Switch (not on Google Drive yet)");
        case Verdict::OnlySwitch:
            return tr("On Google Drive (not on this Switch yet)");
        case Verdict::Conflict:
            return tr("Both have changed");
        case Verdict::UpToDate:
            if (g.lastFrom == "drive") return tr("Same on both · from Google Drive");
            if (g.lastFrom == "switch") return tr("Same on both · from this Switch");
            return tr("Same on both");
        default:
            break;
    }
    if (g.driveOnly) return tr("On Google Drive (not on this Switch yet)");
    if (g.lastFrom == "drive") return tr("Last synced from Google Drive");
    if (g.lastFrom == "switch") return tr("Last synced from this Switch");
    return tr("Not known yet");
}

std::string cloudLatestDetail(const GameInfo& g) {
    if (sw()) return cloudLatestDetailSwitch(g);
    switch (g.verdict) {
        case Verdict::PcNewer:
            return tr("On the PC (newer than on Google Drive)");
        case Verdict::SwitchNewer:
            return tr("On Google Drive (newer than on the PC)");
        case Verdict::OnlyPc:
            return tr("On the PC (not on Google Drive yet)");
        case Verdict::OnlySwitch:
            return tr("On Google Drive (not on the PC yet)");
        case Verdict::Conflict:
            return tr("Both have changed");
        case Verdict::UpToDate:
            if (g.lastFrom == "drive") return tr("Same on both · from Google Drive");
            if (g.lastFrom == "pc") return tr("Same on both · from the PC");
            return tr("Same on both");
        default:
            break;
    }
    if (g.driveOnly) return tr("On Google Drive (not on the PC yet)");
    if (g.lastFrom == "drive") return tr("Last synced from Google Drive");
    if (g.lastFrom == "pc") return tr("Last synced from the PC");
    return tr("Not known yet");
}

std::string latestDetail(const GameInfo& g) {
    if (cloud()) return cloudLatestDetail(g);
    switch (g.verdict) {
        case Verdict::PcNewer:
            return tr("On the PC (newer than on the Switch)");
        case Verdict::SwitchNewer:
            return tr("On the Switch (newer than on the PC)");
        case Verdict::OnlyPc:
            return tr("On the PC (not on the Switch yet)");
        case Verdict::OnlySwitch:
            return tr("On the Switch (not on the PC yet)");
        case Verdict::Conflict:
            return tr("Both have changed");
        case Verdict::UpToDate:
            if (g.lastFrom == "switch") return tr("Same on both · from the Switch");
            if (g.lastFrom == "pc") return tr("Same on both · from the PC");
            return tr("Same on both");
        default:
            break;
    }
    if (g.lastFrom == "switch") return tr("Last synced from the Switch");
    if (g.lastFrom == "pc") return tr("Last synced from the PC");
    return tr("Not known yet");
}

}  // namespace

// ================================================================= Textes communs

std::string Screens::verdictText(const GameInfo& g, bool online, bool shortText) {
    if (g.pending > 0) return shortText ? tr("Transferring…") : tr("Transfer in progress…");
    switch (g.verdict) {
        case Verdict::NotConfigured:
            if (cloud() && g.driveOnly) return tr("Only on Google Drive");  // d'un autre appareil
            return tr("Not set up");
        case Verdict::Unknown:
            if (!online) return cloud() ? tr("Not signed in to Google") : sw() ? tr("PC not connected") : tr("Switch not connected");
            return tr("Checking…");
        case Verdict::UpToDate:
            return tr("Up to date");
        case Verdict::PcNewer:  // mode Google Drive : « pc » est cet appareil
            if (shortText) return sw() && !cloud() ? tr("To receive") : tr("To send");
            return cloud() && sw() ? tr("Newer on this Switch") : tr("Newer on the PC");
        case Verdict::SwitchNewer:
            if (shortText) return sw() && !cloud() ? tr("To send") : tr("To receive");
            return cloud() ? tr("Newer on Google Drive") : tr("Newer on the Switch");
        case Verdict::OnlyPc:
            return cloud() && sw() ? tr("Only on this Switch") : tr("Only on the PC");
        case Verdict::OnlySwitch:
            return cloud() ? tr("Only on Google Drive") : tr("Only on the Switch");
        case Verdict::Conflict:
            return shortText ? tr("Conflict") : tr("Conflict: both saves have changed");
        case Verdict::NoSave:
            return tr("No save data");
        case Verdict::Busy:
            return shortText ? tr("Game running") : tr("Game running on the Switch");
        case Verdict::Error:
            return tr("Error");
    }
    return "";
}

ImU32 Screens::verdictColor(const GameInfo& g, bool online) {
    if (g.pending > 0) return col::kTeal;
    switch (g.verdict) {
        case Verdict::UpToDate:
            return col::kGreen;
        case Verdict::PcNewer:
        case Verdict::SwitchNewer:
        case Verdict::OnlyPc:
        case Verdict::OnlySwitch:
            return col::kBlue;
        case Verdict::Conflict:
        case Verdict::Busy:
            return col::kOrange;
        case Verdict::Error:
            return col::kRed;
        case Verdict::Unknown:
            return online ? col::kTextDim : col::kGray;
        default:
            return col::kGray;
    }
}

// ================================================================= Mise en place

Screens::Screens(Model& model, Platform& platform) : model_(model), platform_(platform) {
    focusSidebar_ = true;  // manette : l'entrée choisie a le focus au départ
}

Screens::~Screens() { releaseTextures(); }

void Screens::releaseTextures() {
    for (ImTextureID* t : {&logoSmall_, &logoLarge_}) {
        if (*t != ImTextureID_Invalid) platform_.destroyTexture(*t);
        *t = ImTextureID_Invalid;
    }
    setAppLogoTextures(ImTextureID_Invalid, ImTextureID_Invalid);
    for (auto& [id, t] : icons_) {
        if (t.tex != ImTextureID_Invalid) platform_.destroyTexture(t.tex);
    }
    icons_.clear();
}

void Screens::select(const std::string& key, bool focusPage) {
    if (key != selected_) {
        selected_ = key;
        stack_.clear();
        // Choix fait par le code (connexion établie...) : le curseur de gauche, encore sur
        // l'ancienne entrée, passe sur la nouvelle (puis dans la page si elle a de quoi).
        selectFrame_ = ImGui::GetFrameCount();
        if (navActive()) focusSidebar_ = true;
    }
    if (focusPage && navActive()) focusPage_ = true;
}

void Screens::message(const std::string& title, const std::string& text) {
    auto d = std::make_unique<Dialog>();
    d->kind = Dialog::Kind::Message;
    d->title = title;
    d->text = text;
    queued_.push_back(std::move(d));
}

void Screens::confirm(const std::string& title, const std::string& text, const std::string& yesLabel,
                      std::function<void()> onYes, bool danger) {
    auto d = std::make_unique<Dialog>();
    d->kind = Dialog::Kind::Confirm;
    d->title = title;
    d->text = text;
    d->yesLabel = yesLabel;
    d->danger = danger;
    d->onYes = std::move(onYes);
    queued_.push_back(std::move(d));
}

void Screens::ask(DialogSpec spec) {
    auto d = std::make_unique<Dialog>();
    d->kind = Dialog::Kind::Ask;
    d->tag = std::move(spec.tag);
    d->title = std::move(spec.title);
    d->text = std::move(spec.text);
    d->highlight = std::move(spec.highlight);
    d->yesLabel = std::move(spec.yesLabel);
    d->noLabel = std::move(spec.noLabel);
    d->danger = spec.danger;
    d->onYes = std::move(spec.onYes);
    d->onNo = std::move(spec.onNo);
    d->altLabel = std::move(spec.altLabel);
    d->onAlt = std::move(spec.onAlt);
    queued_.push_back(std::move(d));
}

void Screens::dismiss(const std::string& tag) {
    if (tag.empty()) return;
    queued_.erase(std::remove_if(queued_.begin(), queued_.end(),
                                 [&](const std::unique_ptr<Dialog>& d) { return d->tag == tag; }),
                  queued_.end());
    if (dialog_ && dialog_->tag == tag) {
        if (dialog_->opened) dialog_->dismissed = true;  // fermée à la prochaine image
        else dialog_.reset();
    }
}

void Screens::setDialogText(const std::string& tag, const std::string& text) {
    if (dialog_ && dialog_->tag == tag) dialog_->text = text;
    for (auto& d : queued_) {
        if (d->tag == tag) d->text = text;
    }
}

bool Screens::dialogShown(const std::string& tag) const {
    if (dialog_ && dialog_->tag == tag && !dialog_->dismissed) return true;
    for (const auto& d : queued_) {
        if (d->tag == tag) return true;
    }
    return false;
}

void Screens::editText(const std::string& title, const std::string& initial,
                       std::function<void(const std::string&)> onDone) {
    if (platform_.hasKeyboard()) {
        std::string out;
        if (platform_.keyboard(title, initial, out)) onDone(out);
        return;
    }
    auto d = std::make_unique<Dialog>();
    d->kind = Dialog::Kind::Text;
    d->title = title;
    d->yesLabel = "OK";
    d->onText = std::move(onDone);
    const size_t n = std::min(initial.size(), sizeof(d->buffer) - 1);
    initial.copy(d->buffer, n);
    d->buffer[n] = '\0';
    queued_.push_back(std::move(d));
}

void Screens::showError(const std::string& text) { message(tr("Error"), text); }

// ================================================================= Images

ImTextureID Screens::iconTexture(const GameInfo& g) {
    auto it = icons_.find(g.id);
    if (g.iconVersion == 0) {
        if (it != icons_.end()) {
            if (it->second.tex != ImTextureID_Invalid) platform_.destroyTexture(it->second.tex);
            icons_.erase(it);
        }
        return ImTextureID_Invalid;
    }
    IconTex& t = icons_[g.id];
    if (t.version != g.iconVersion) {
        const IconImage* image = model_.icon(g.id);
        if (image && image->version == g.iconVersion && image->width > 0 &&
            image->rgba.size() >= static_cast<size_t>(image->width) * image->height * 4) {
            if (t.tex != ImTextureID_Invalid) platform_.destroyTexture(t.tex);
            t.tex = platform_.createTexture(image->width, image->height, image->rgba.data());
            t.version = g.iconVersion;
        }
    }
    return t.tex;
}

void Screens::gameIcon(const GameInfo& g, const ImVec2& pos, float size) {
    drawGameIcon(ImGui::GetWindowDrawList(), iconTexture(g), g.name, pos, size);
}

// ================================================================= Écran complet

void Screens::draw() {
    g_cloud = cloud_;
    beginFrame();
    // Logo de l'app (en-tête, image par défaut des jeux), créé une fois le rendu prêt.
    createLogoTextures(platform_, logoSmall_, logoLarge_);
    setAppLogoTextures(logoSmall_, logoLarge_);

    // Images des jeux retirés.
    {
        std::set<std::string> ids;
        for (const auto& g : model_.games()) ids.insert(g.id);
        for (auto it = icons_.begin(); it != icons_.end();) {
            if (ids.count(it->first)) {
                ++it;
                continue;
            }
            if (it->second.tex != ImTextureID_Invalid) platform_.destroyTexture(it->second.tex);
            it = icons_.erase(it);
        }
    }
    if (selected_.rfind("game:", 0) == 0 && !model_.find(selected_.substr(5))) select("all");

    // Dernière flèche appuyée (pour savoir comment le curseur a quitté la page).
    {
        auto pressed = [](std::initializer_list<ImGuiKey> keys) {
            for (ImGuiKey k : keys) {
                if (ImGui::IsKeyPressed(k, true)) return true;
            }
            return false;
        };
        int dir = 0;
        if (pressed({ImGuiKey_LeftArrow, ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadLStickLeft})) dir = 1;
        else if (pressed({ImGuiKey_UpArrow, ImGuiKey_DownArrow, ImGuiKey_GamepadDpadUp, ImGuiKey_GamepadDpadDown,
                          ImGuiKey_GamepadLStickUp, ImGuiKey_GamepadLStickDown})) dir = 2;
        else if (pressed({ImGuiKey_RightArrow, ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadLStickRight})) dir = 3;
        const int frame = ImGui::GetFrameCount();
        if (dir) {
            navDir_ = dir;
            navDirFrame_ = frame;
        }
        // Switch : on n'entre dans une rubrique qu'avec A ; droite ne fait rien depuis la liste.
        if (sw() && lastFocusZone() == kZoneSidebar && GImGui->NavMoveSubmitted && GImGui->NavMoveDir == ImGuiDir_Right) {
            ImGui::NavMoveRequestCancel();
        }
    }

    // Retour (B / Échap, ou gauche au bord de la page) : ferme la sous-page, sinon revient à la
    // liste de gauche. Fenêtre ouverte : c'est elle qui le reçoit (B = Annuler).
    const bool bPressed = !dialog_ && queued_.empty() && backPressed();
    bool back = bPressed;
    if (leftBack_) {
        back = true;
        leftBack_ = false;
    }
    if (!dialog_ && queued_.empty() && back) {
        if (!stack_.empty()) {
            pop();
            playSound(Sound::Back);
        } else if (lastFocusZone() == kZonePage) {
            focusSidebar_ = true;
            playSound(Sound::Back);
        } else if (sw() && bPressed && homeHandler_) {
            goHome_ = true;  // Switch : B depuis la liste de gauche revient à l'accueil
            playSound(Sound::Back);
        }
    }
    copySounds();

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(vp->Size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("##mistyfile", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();

    const ImVec2 min = vp->Pos;
    const ImVec2 max(vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y);
    const float headerH = em(sw() ? 3.7f : 3.3f);
    const float footerH = em(sw() ? 3.0f : 2.4f);
    const float sideW = std::clamp(vp->Size.x * 0.32f, em(15.0f), em(24.0f));

    drawHeader(min, ImVec2(max.x, min.y + headerH));
    drawSidebar(ImVec2(min.x, min.y + headerH), ImVec2(min.x + sideW, max.y - footerH));
    drawPage(ImVec2(min.x + sideW, min.y + headerH), ImVec2(max.x, max.y - footerH));
    drawFooter(ImVec2(min.x, max.y - footerH), max);
    pageEdgeNav();

    ImGui::End();
    drawDialog();

    if (goHome_) {
        goHome_ = false;
        // Au retour dans ce mode : la liste des jeux, curseur dessus.
        if (selected_ == "home") {
            selected_ = "all";
            stack_.clear();
        }
        focusSidebar_ = true;
        if (homeHandler_) homeHandler_();
    }
}

void createLogoTextures(Platform& platform, ImTextureID& small, ImTextureID& large) {
    if (small == ImTextureID_Invalid) small = platform.createTexture(kLogoSmallSize, kLogoSmallSize, kLogoSmall);
    if (large == ImTextureID_Invalid) large = platform.createTexture(kLogoLargeSize, kLogoLargeSize, kLogoLarge);
}

namespace {
bool insideWindow(const ImGuiWindow* w, const ImGuiWindow* parent) {
    for (; w; w = w->ParentWindow) {
        if (w == parent) return true;
    }
    return false;
}
}  // namespace

void Screens::pageEdgeNav() {
    // Flèche (croix, stick, clavier) qui ferait sortir le curseur de la page : ImGui a fini de
    // chercher la destination (tous les éléments sont dessinés). Si elle n'est pas dans la page,
    // on annule : haut / bas font défiler la page (pour voir ce qu'il reste au-dessus ou en
    // dessous), gauche fait « retour » comme B. Le curseur ne passe jamais à gauche, même un instant.
    ImGuiContext& g = *GImGui;
    if (!pageWindow_ || dialog_ || !g.NavMoveSubmitted || g.ActiveId != 0) return;
    if (g.NavMoveFlags & (ImGuiNavMoveFlags_IsTabbing | ImGuiNavMoveFlags_FocusApi)) return;
    if (!g.NavWindow || !insideWindow(g.NavWindow, pageWindow_)) return;
    const ImGuiDir dir = g.NavMoveDir;
    if (dir != ImGuiDir_Up && dir != ImGuiDir_Down && dir != ImGuiDir_Left) return;
    const ImGuiNavItemData* res = g.NavMoveResultLocal.ID != 0   ? &g.NavMoveResultLocal
                                  : g.NavMoveResultOther.ID != 0 ? &g.NavMoveResultOther
                                                                 : nullptr;
    if (res && res->Window && insideWindow(res->Window, pageWindow_)) return;  // reste dans la page
    ImGui::NavMoveRequestCancel();
    if (dir == ImGuiDir_Left) {
        leftBack_ = true;
        return;
    }
    const float step = std::max(em(2.0f), pageWindow_->InnerRect.GetHeight() * 0.35f);
    const float from = scrollGoal_ >= 0.0f ? scrollGoal_ : pageWindow_->Scroll.y;  // défilement en cours : on le prolonge
    const float y = from + (dir == ImGuiDir_Down ? step : -step);
    ImGui::SetScrollY(pageWindow_, std::clamp(y, 0.0f, pageWindow_->ScrollMax.y));
}

void Screens::smoothScroll(ImGuiWindow* w) {
    // Appelé avant le Begin de la page. ImGui saute d'un coup à la position voulue (curseur qui
    // sort de l'écran, flèche au bord de la page) : on prend cette position comme but et on y va
    // en quelques images. Après un glissé du doigt, la page continue sur son élan en ralentissant.
    const ImGuiIO& io = ImGui::GetIO();
    const float dt = std::clamp(io.DeltaTime, 0.001f, 0.1f);
    if (dragScrolling()) {  // le doigt fait défiler la page lui-même : on mesure sa vitesse
        if (io.MouseDown[0]) scrollSpeed_ = scrollSpeed_ * 0.5f - io.MouseDelta.y / dt * 0.5f;
        scrollGoal_ = -1.0f;
        return;
    }
    if (io.MouseDown[0]) scrollSpeed_ = 0.0f;  // doigt posé : l'élan s'arrête
    if (w->ScrollTarget.y < FLT_MAX) {
        const float deco = w->DecoOuterSizeY1 + w->DecoInnerSizeY1 + w->DecoOuterSizeY2;
        scrollGoal_ = w->ScrollTarget.y - w->ScrollTargetCenterRatio.y * (w->SizeFull.y - deco);
        scrollSpeed_ = 0.0f;
    }
    float y = w->Scroll.y;
    if (scrollGoal_ >= 0.0f) {
        const float goal = std::clamp(scrollGoal_, 0.0f, w->ScrollMax.y);
        const float delta = goal - y;
        float move = delta * (1.0f - std::exp(-dt * 16.0f));  // ~90 % du chemin en 0,15 s
        if (std::fabs(move) < 1.0f) move = std::clamp(delta, -1.0f, 1.0f);  // au moins un pixel par image
        y += move;
        if (std::fabs(goal - y) < 0.5f) scrollGoal_ = -1.0f;
    } else if (std::fabs(scrollSpeed_) > em(1.5f)) {
        y += scrollSpeed_ * dt;
        scrollSpeed_ *= std::exp(-dt * 4.0f);
        if (y <= 0.0f || y >= w->ScrollMax.y) scrollSpeed_ = 0.0f;
    } else {
        scrollSpeed_ = 0.0f;
        return;
    }
    w->ScrollTarget.y = std::clamp(y, 0.0f, w->ScrollMax.y);
    w->ScrollTargetCenterRatio.y = 0.0f;
    w->ScrollTargetEdgeSnapDist.y = 0.0f;
}

void Screens::copySounds() {
    // Copie finie : un message vert (réussie) ou rouge (ratée) apparaît sous le jeu. Au premier
    // regard (lancement, retour dans ce mode, sons réactivés), on note les messages sans rien jouer.
    if (!soundsActive()) return;
    const int frame = ImGui::GetFrameCount();
    if (frame < heardFrame_ || frame - heardFrame_ > 2) heardMessages_.clear();
    heardFrame_ = frame;
    const std::vector<GameInfo>& games = model_.games();
    bool done = false, failed = false;
    for (const GameInfo& g : games) {
        auto [it, added] = heardMessages_.try_emplace(g.id, g.lastMessage);
        if (added || it->second == g.lastMessage) continue;
        it->second = g.lastMessage;
        if (!g.lastMessage.empty()) (g.lastOk ? done : failed) = true;
    }
    if (heardMessages_.size() > games.size() * 2 + 16) heardMessages_.clear();  // jeux retirés
    if (failed) playSound(Sound::Error);
    else if (done) playSound(Sound::Done);
}

bool Screens::pageAtTop() const { return pageWindow_ && pageWindow_->Scroll.y <= 0.5f; }
float Screens::pageScroll() const { return pageWindow_ ? pageWindow_->Scroll.y : 0.0f; }
bool Screens::pageAtBottom() const {
    return pageWindow_ && pageWindow_->Scroll.y >= pageWindow_->ScrollMax.y - 0.5f;
}

void Screens::drawHeader(const ImVec2& min, const ImVec2& max) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float margin = em(1.3f);
    const float midY = (min.y + max.y) * 0.5f;

    // Logo + titre
    const float logo = em(1.7f);
    const ImVec2 lc(min.x + margin + logo * 0.5f, midY);
    drawAppLogo(dl, ImVec2(lc.x - logo * 0.5f, lc.y - logo * 0.5f), logo);
    const float titleSize = std::round(ImGui::GetFontSize() * 1.3f);
    dl->AddText(boldFont(), titleSize, ImVec2(lc.x + logo * 0.5f + em(0.6f), std::floor(midY - titleSize * 0.55f)),
                col::kText, "MistyFile");

    // État de la connexion
    const model::Status& st = model_.status();
    std::string text;
    ImU32 dotColor = col::kGray;
    if (cloud()) {
        // Mode Google Drive : le compte connecté (switchName porte son adresse e-mail).
        if (model_.online()) {
            dotColor = col::kGreen;
            text = st.switchName.empty() ? std::string(tr("Google Drive connected"))
                                         : trf("Google Drive: {0}", st.switchName);
        } else {
            text = tr("Not signed in to Google");
        }
    } else if (model_.online()) {
        dotColor = col::kGreen;
        if (sw()) {
            text = trf("Connected to {0}", st.pcName);
        } else {
            text = st.switchName.empty() ? std::string(tr("Switch connected"))
                                         : trf("Switch connected: {0}", st.switchName);
            if (!st.switchIp.empty()) text += " (" + st.switchIp + ")";
        }
    } else if (sw()) {
        text = tr("Not connected to the PC");
    } else {
        text = tr("Waiting for the Switch");  // l'adresse du PC est dans les paramètres
    }
    const float maxW = (max.x - min.x) * 0.55f;
    text = ellipsize(text, maxW);
    const ImVec2 ts = ImGui::CalcTextSize(text.c_str());
    const float tx = max.x - margin - ts.x;
    dl->AddText(ImVec2(tx, std::floor(midY - ts.y * 0.5f)), model_.online() ? col::kText : col::kTextDim, text.c_str());
    dot(dl, ImVec2(tx - em(0.7f), midY), em(0.3f), dotColor);

    dl->AddLine(ImVec2(min.x + margin, max.y - 1.0f), ImVec2(max.x - margin, max.y - 1.0f), col::kHeaderLine);
}

void Screens::drawFooter(const ImVec2& min, const ImVec2& max) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float margin = em(1.3f);
    dl->AddLine(ImVec2(min.x + margin, min.y), ImVec2(max.x - margin, min.y), col::kHeaderLine);
    const float lineH = ImGui::GetFontSize();
    const float y = std::floor((min.y + max.y - lineH) * 0.5f);

    float x = min.x + margin;
    const std::string version = "MistyFile " + version_;
    dl->AddText(ImVec2(x, y), col::kTextFaint, version.c_str());
    x += ImGui::CalcTextSize(version.c_str()).x + em(1.6f);

    // Boutons de la manette (Switch), à droite
    float right = max.x - margin;
    if (sw()) {
        const std::pair<const char*, const char*> hints[] = {{"A", "OK"}, {"B", tr("Back")}, {"+", tr("Exit")}};
        for (const auto& [letter, label] : hints) {
            const float w = buttonHintWidth(letter, label);
            right -= w;
            drawButtonHint(dl, ImVec2(right, y), letter, label);
            right -= em(1.4f);
        }
    }

    // Transfert en cours
    const model::Status& st = model_.status();
    if (st.busy || st.queued > 0) {
        std::string activity = st.activity.empty() ? std::string(tr("Transfer in progress…")) : st.activity;
        if (st.queued > 0) activity += trf(" (+{0} queued)", st.queued);
        const float barW = em(8.0f);
        const float textW = right - x - barW - em(1.6f);
        if (textW > em(4.0f)) {
            if (st.total > 0) {
                const float frac = std::clamp(static_cast<float>(st.done) / static_cast<float>(st.total), 0.0f, 1.0f);
                const float bh = em(0.4f);
                const ImVec2 b0(x, y + lineH * 0.5f - bh * 0.5f);
                dl->AddRectFilled(b0, ImVec2(b0.x + barW, b0.y + bh), IM_COL32(80, 80, 80, 255), bh * 0.5f);
                dl->AddRectFilled(b0, ImVec2(b0.x + std::max(bh, barW * frac), b0.y + bh), col::kTeal, bh * 0.5f);
                x += barW + em(0.8f);
            }
            dl->AddText(ImVec2(x, y), col::kTextDim, ellipsize(activity, textW).c_str());
        }
    }
}

// ================================================================= Liste de gauche

void Screens::followCursor(const std::string& key) {
    selected_ = key;
    stack_.clear();
}

void Screens::sidebarFocus(const std::string& key, const ItemResult& r) {
    if (r.pressed && key == "home" && homeHandler_) {
        goHome_ = true;  // après l'image : l'app change d'écran
        return;
    }
    if (r.pressed) {
        select(key, true);
        focusPageAny_ = true;
        return;
    }
    if (!r.focused) return;
    const int frame = ImGui::GetFrameCount();
    if (lastFocusZone() == kZonePage && frame - sidebarAskFrame_ > 2) {
        // Le curseur vient de quitter la page par une flèche (pas par B, qui le demande lui-même).
        if (navDir_ == 2 && frame - navDirFrame_ <= 4 && lastPageFocus_ != 0) {
            restoreFocus_ = lastPageFocus_;  // haut / bas au bord de la page : on y reste
        } else if (key != selected_ && selectedRowId_ != 0) {
            focusId(selectedRowId_);  // gauche : sur la rubrique choisie, pas sur sa voisine
            sidebarAskFrame_ = frame;
        }
        holdSidebar_ = frame + 3;
        return;
    }
    if (key == selected_) return;
    if (frame - selectFrame_ <= 2 || frame <= holdSidebar_) return;  // le focus n'a pas encore suivi
    followCursor(key);
}

ItemResult Screens::gameRow(const GameInfo& g, bool selected, bool wide) {
    const float baseH = em(sw() ? (wide ? 3.9f : 3.6f) : (wide ? 3.5f : 3.2f));
    const float pad = em(0.45f);
    const float icon = baseH - pad * 2.0f;
    const float lineH = ImGui::GetFontSize();
    const float small = 0.86f;
    const float smallSize = std::round(lineH * small);
    const float subStep = std::round(smallSize * 1.12f);
    const bool online = model_.online();
    const std::string status = verdictText(g, online, !wide);
    const ImU32 color = verdictColor(g, online);

    // Liste complète : colonne "Dernière version" à droite.
    const std::string latestKey = wide ? latestSide(g) : "";
    const std::string latest = latestKey == "both" ? std::string(tr("Both")) : latestKey;
    const char* latestLabel = tr("Latest version");
    float latestLabelW = 0.0f, latestW = 0.0f, colW = 0.0f;
    if (!latest.empty()) {
        latestLabelW = ImGui::GetFont()->CalcTextSizeA(smallSize, FLT_MAX, 0.0f, latestLabel).x;
        latestW = ImGui::CalcTextSize(latest.c_str()).x;
        colW = std::max(latestLabelW, latestW);
    }

    // Textes passés à la ligne avant de placer la ligne, dont la hauteur en dépend.
    const float rowX = ImGui::GetCursorScreenPos().x;
    const float rowW = std::max(1.0f, ImGui::GetContentRegionAvail().x);
    const float x = rowX + em(0.6f) + icon + em(0.75f);
    const float right = latest.empty() ? rowX + rowW - em(0.6f) : rowX + rowW - em(0.9f) - colW - em(1.0f);
    const float width = std::max(em(2.0f), right - x);
    const float subW = width - em(0.8f);
    const std::vector<std::string> nameLines = wrapText(g.name, width, nullptr, 0.0f, 3);
    std::vector<std::string> subLines;
    const std::string synced =
        wide && !g.lastSync.empty() && g.pending == 0 ? trf("synced {0}", i18n::date(g.lastSync)) : std::string();
    const std::string together = synced.empty() ? status : status + "  ·  " + synced;
    if (ImGui::GetFont()->CalcTextSizeA(smallSize, FLT_MAX, 0.0f, together.c_str()).x <= subW) {
        subLines.push_back(together);
    } else {
        // L'état, puis la date de synchro sur sa propre ligne.
        subLines = wrapText(status, subW, nullptr, smallSize);
        if (!synced.empty()) {
            for (std::string& l : wrapText(synced, subW, nullptr, smallSize)) subLines.push_back(std::move(l));
        }
    }
    const float nameH = lineH * static_cast<float>(nameLines.size());
    const float gapH = lineH * 0.17f;
    const float blockH = nameH + gapH + subStep * static_cast<float>(subLines.size() - 1) + smallSize;
    const float h = std::max(baseH, blockH + em(1.5f));

    ImGui::PushID(g.id.c_str());
    const ItemResult r = item("##game", 0.0f, h);
    ImGui::PopID();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (r.focused) {
        dl->AddRectFilled(r.min, r.max, col::kHighlightBg, 4.0f);
        drawHighlight(r.min, r.max);
    } else if (selected) {
        dl->AddRectFilled(r.min, r.max, IM_COL32(255, 255, 255, 10), 4.0f);
    } else if (r.hovered) {
        dl->AddRectFilled(r.min, r.max, col::kHover, 4.0f);
    }
    if (selected && !r.focused) {
        dl->AddRectFilled(ImVec2(r.min.x + em(0.15f), r.min.y + em(0.55f)), ImVec2(r.min.x + em(0.35f), r.max.y - em(0.55f)),
                          col::kTeal, 2.0f);
    }
    const float midY = (r.min.y + r.max.y) * 0.5f;
    gameIcon(g, ImVec2(r.min.x + em(0.6f), std::floor(midY - icon * 0.5f)), icon);

    if (!latest.empty()) {
        dl->AddText(ImGui::GetFont(), smallSize, ImVec2(r.max.x - em(0.9f) - latestLabelW, std::floor(midY - lineH * 1.0f)),
                    col::kTextDim, latestLabel);
        dl->AddText(ImVec2(r.max.x - em(0.9f) - latestW, std::floor(midY + lineH * 0.05f)),
                    latestKey == "both" ? col::kOrange : col::kText, latest.c_str());
    }

    // Nom puis état, centrés ensemble sur la ligne.
    float y = midY - blockH * 0.5f - lineH * 0.035f;
    for (const std::string& l : nameLines) {
        dl->AddText(ImVec2(x, std::floor(y)), selected ? col::kTeal : col::kText, l.c_str());
        y += lineH;
    }
    y = std::floor(y + gapH);
    dot(dl, ImVec2(x + em(0.3f), y + lineH * small * 0.55f), em(0.24f), color);
    for (const std::string& l : subLines) {
        dl->AddText(ImGui::GetFont(), smallSize, ImVec2(x + em(0.8f), y), wide ? col::kTextDim : color, l.c_str());
        y += subStep;
    }
    return r;
}

ItemResult Screens::specialRow(const char* id, const std::string& label, Glyph glyph, bool selected) {
    // Même colonne que les images des jeux, pour aligner les textes.
    const float gameH = em(sw() ? 3.6f : 3.2f);
    const float icon = gameH - em(0.9f);
    const float textX = em(0.6f) + icon + em(0.75f);  // depuis le bord gauche de la ligne
    const float lineH = ImGui::GetFontSize();
    const std::vector<std::string> lines =
        wrapText(label, std::max(1.0f, ImGui::GetContentRegionAvail().x) - textX - em(0.6f));
    const float h = em(sw() ? 2.7f : 2.4f) + lineH * static_cast<float>(lines.size() - 1);
    const ItemResult r = item(id, 0.0f, h);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (r.focused) {
        dl->AddRectFilled(r.min, r.max, col::kHighlightBg, 4.0f);
        drawHighlight(r.min, r.max);
    } else if (selected) {
        dl->AddRectFilled(r.min, r.max, IM_COL32(255, 255, 255, 10), 4.0f);
        dl->AddRectFilled(ImVec2(r.min.x + em(0.15f), r.min.y + em(0.45f)), ImVec2(r.min.x + em(0.35f), r.max.y - em(0.45f)),
                          col::kTeal, 2.0f);
    } else if (r.hovered) {
        dl->AddRectFilled(r.min, r.max, col::kHover, 4.0f);
    }
    const float ix = r.min.x + em(0.6f);
    const float midY = (r.min.y + r.max.y) * 0.5f;
    const ImU32 color = selected ? col::kTeal : col::kText;
    drawGlyph(dl, glyph, ImVec2(ix + icon * 0.5f, midY), em(1.25f), color);
    float y = midY - lineH * static_cast<float>(lines.size()) * 0.5f;
    for (const std::string& l : lines) {
        dl->AddText(ImVec2(r.min.x + textX, std::floor(y)), color, l.c_str());
        y += lineH;
    }
    return r;
}

void Screens::drawSidebar(const ImVec2& min, const ImVec2& max) {
    ImGui::SetCursorScreenPos(min);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(em(0.8f), em(0.8f)));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, em(0.2f)));
    ImGui::BeginChild("##sidebar", ImVec2(max.x - min.x, max.y - min.y),
                      ImGuiChildFlags_NavFlattened | ImGuiChildFlags_AlwaysUseWindowPadding);
    setZone(kZoneSidebar);
    touchScroll();

    auto special = [&](const std::string& key, const char* id, const std::string& label, Glyph glyph) {
        const bool selected = selected_ == key;
        if (selected && focusSidebar_) {
            focusNext();
            focusSidebar_ = false;
            sidebarAskFrame_ = ImGui::GetFrameCount();
        }
        const ItemResult r = specialRow(id, label, glyph, selected);
        if (selected) selectedRowId_ = ImGui::GetItemID();
        sidebarFocus(key, r);
    };
    auto extra = [&](const ExtraPage& x) { special("x:" + x.key, ("##x" + x.key).c_str(), tr(x.title), x.glyph); };

    if (sw()) {
        // Switch (comme les menus de la console) : les rubriques à gauche ; « Les jeux »
        // ouvre la liste à droite, puis la page du jeu choisi.
        special("all", "##all", tr("Games"), Glyph::AllGames);
        special("add", "##add", tr("Add a game"), Glyph::Add);
        for (const auto& x : extras_) extra(x);
        special("settings", "##settings", tr("Settings"), Glyph::Settings);
        if (homeHandler_) special("home", "##home", tr("Home"), Glyph::Home);
    } else {
        // PC : « Ajouter un jeu », la liste des jeux (qui défile), puis en bas, toujours
        // visibles, les paramètres et le journal.
        int bottomCount = homeHandler_ ? 2 : 1;
        for (const auto& x : extras_) bottomCount += x.bottom ? 1 : 0;
        const float rowH = em(2.4f) + em(0.2f);
        const float bottomH = static_cast<float>(bottomCount) * rowH + em(0.7f);
        const float topH = std::max(rowH * 2.0f, ImGui::GetContentRegionAvail().y - bottomH);
        ImGui::BeginChild("##sidetop", ImVec2(0.0f, topH), ImGuiChildFlags_NavFlattened);
        special("add", "##add", cloud() ? tr("How to add a game?") : tr("Add a game"), Glyph::Add);
        for (const auto& x : extras_) {
            if (!x.bottom) extra(x);
        }
        special("all", "##all", tr("All games"), Glyph::AllGames);
        for (const auto& g : model_.games()) {
            const std::string key = "game:" + g.id;
            const bool selected = selected_ == key;
            if (selected && focusSidebar_) {
                focusNext();
                focusSidebar_ = false;
                sidebarAskFrame_ = ImGui::GetFrameCount();
            }
            const ItemResult r = gameRow(g, selected, false);
            if (selected) selectedRowId_ = ImGui::GetItemID();
            sidebarFocus(key, r);
        }
        ImGui::EndChild();
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x;
        ImGui::GetWindowDrawList()->AddLine(ImVec2(p.x + em(0.3f), p.y + em(0.3f)),
                                            ImVec2(p.x + w - em(0.3f), p.y + em(0.3f)), col::kLine);
        ImGui::Dummy(ImVec2(1.0f, em(0.5f)));
        special("settings", "##settings", tr("Settings"), Glyph::Settings);
        for (const auto& x : extras_) {
            if (x.bottom) extra(x);
        }
        if (homeHandler_) special("home", "##home", tr("Home"), Glyph::Home);
    }
    focusSidebar_ = false;
    cancelFocusNext();

    setZone(kZoneNone);
    ImGui::EndChild();
    ImGui::PopStyleVar(2);

    // Trait vertical entre la liste et la page
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddLine(ImVec2(max.x - 0.5f, min.y + em(1.0f)), ImVec2(max.x - 0.5f, max.y - em(1.0f)), col::kLine);
}

// ================================================================= Page de droite

void Screens::drawPage(const ImVec2& min, const ImVec2& max) {
    ImGui::SetCursorScreenPos(min);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(em(sw() ? 2.0f : 1.6f), em(1.1f)));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(em(0.5f), em(0.35f)));
    // Même rubrique et même profondeur qu'à l'image précédente : même fenêtre de page.
    std::string scrollPage = selected_ + '\n' + std::to_string(stack_.size());
    if (sw() && pageWindow_ && scrollPage == scrollPage_) {
        smoothScroll(pageWindow_);
    } else {
        scrollGoal_ = -1.0f;
        scrollSpeed_ = 0.0f;
    }
    scrollPage_ = std::move(scrollPage);
    ImGui::PushID(selected_.c_str());
    ImGui::PushID(static_cast<int>(stack_.size()));
    ImGui::BeginChild("##page", ImVec2(max.x - min.x, max.y - min.y),
                      ImGuiChildFlags_NavFlattened | ImGuiChildFlags_AlwaysUseWindowPadding);
    setZone(kZonePage);
    pageWindow_ = ImGui::GetCurrentWindow();
    touchScroll();
    if (focusPage_) {
        focusNext(focusPageAny_);
        if (stack_.empty() && selected_ == "all") focusGames_ = true;
        focusPage_ = focusPageAny_ = false;
    }
    if (restoreFocus_) {
        focusId(restoreFocus_);
        restoreFocus_ = 0;
    }

    if (!stack_.empty()) {
        Page& p = stack_.back();
        switch (p.kind) {
            case PageKind::SdBrowser: pageSdBrowser(p); break;
            case PageKind::TitlePicker: pageTitlePicker(p); break;
            case PageKind::AppPicker: pageAppPicker(p); break;
            case PageKind::PcBrowser: pagePcBrowser(p); break;
            case PageKind::IconChoice: pageIconChoice(p); break;
            case PageKind::Options: pageOptions(p); break;
            case PageKind::Game:
                // Switch : page d'un jeu ouverte depuis la liste (B revient à la liste).
                if (const GameInfo* g = model_.find(p.gameId)) pageGame(*g);
                else pop();
                break;
            case PageKind::Root: break;
        }
    } else if (selected_ == "all") {
        pageAll();
    } else if (selected_ == "add") {
        pageAdd();
    } else if (selected_ == "settings") {
        pageSettings();
    } else if (selected_.rfind("game:", 0) == 0) {
        if (const GameInfo* g = model_.find(selected_.substr(5))) pageGame(*g);
    } else if (selected_.rfind("x:", 0) == 0) {
        for (const auto& x : extras_) {
            if ("x:" + x.key == selected_ && x.draw) x.draw();
        }
    } else if (selected_ == "home") {
        pageHome();
    }
    spacing(1.0f);
    endFocusNext();  // page ouverte par l'utilisateur où tout est grisé : sur le premier élément grisé

    // Arrivée dans la page depuis la liste (flèche droite) : sur le premier élément.
    if (focusZone() == kZonePage && lastFocusZone() == kZoneSidebar) focusPage_ = true;
    if (focusZone() == kZonePage) lastPageFocus_ = currentFocusId();

    setZone(kZoneNone);
    ImGui::EndChild();
    ImGui::PopID();
    ImGui::PopID();
    ImGui::PopStyleVar(2);

    // Défilement doux en cours : entre deux images, ImGui doit voir la page à sa position finale.
    // Sinon, à la flèche suivante, il croit l'élément choisi hors de l'écran et repart du bord.
    if (sw() && scrollGoal_ >= 0.0f && !dragScrolling() && pageWindow_->ScrollTarget.y == FLT_MAX) {
        pageWindow_->ScrollTarget.y = scrollGoal_;
        pageWindow_->ScrollTargetCenterRatio.y = 0.0f;
        pageWindow_->ScrollTargetEdgeSnapDist.y = 0.0f;
    }
}

void Screens::pageTitle(const std::string& title, const std::string& subtitle) {
    bigTitle(title, 1.45f);
    if (!subtitle.empty()) textDim(subtitle);
    spacing(0.5f);
}

Screens::Page& Screens::push(PageKind kind, Purpose purpose, const std::string& title, const std::string& gameId) {
    Page p;
    p.kind = kind;
    p.purpose = purpose;
    p.title = title;
    p.gameId = gameId;
    p.returnFocus = currentFocusId();
    stack_.push_back(std::move(p));
    if (navActive()) focusPage_ = focusPageAny_ = true;
    return stack_.back();
}

void Screens::pop() {
    if (stack_.empty()) return;
    const ImGuiID back = stack_.back().returnFocus;
    stack_.pop_back();
    if (back != 0) restoreFocus_ = back;
}

Screens::Page* Screens::findPage(uint64_t token) {
    for (auto& p : stack_) {
        if (p.token == token) return &p;
    }
    return nullptr;
}

// ---------------------------------------------------------------- Tous les jeux

void Screens::pageAll() {
    const auto& games = model_.games();
    int upToDate = 0, toSend = 0, toFetch = 0, conflicts = 0;
    for (const auto& g : games) {
        if (g.verdict == Verdict::UpToDate) ++upToDate;
        const bool pcAhead = g.verdict == Verdict::PcNewer || g.verdict == Verdict::OnlyPc;
        const bool swAhead = g.verdict == Verdict::SwitchNewer || g.verdict == Verdict::OnlySwitch;
        if ((pcAhead && !sw()) || (swAhead && sw())) ++toSend;
        if ((swAhead && !sw()) || (pcAhead && sw())) ++toFetch;
        if (g.verdict == Verdict::Conflict) ++conflicts;
    }
    std::string summary = trn("{0} game", "{0} games", games.size());
    if (!games.empty()) {
        summary += " · " + trf("{0} up to date", upToDate);
        if (toSend) summary += " · " + trf("{0} to send", toSend);
        if (toFetch) summary += " · " + trf("{0} to receive", toFetch);
        if (conflicts) summary += " · " + trn("{0} conflict", "{0} conflicts", conflicts);
    }
    pageTitle(sw() ? tr("Games") : tr("All games"), summary);
    // Switch : en arrivant depuis la liste de gauche, le curseur va sur le premier jeu.
    const bool focusFirstGame = sw() && focusGames_ && !games.empty();
    focusGames_ = false;
    if (focusFirstGame) cancelFocusNext();

    const bool online = model_.online();
    const bool any = !games.empty();
    ButtonFlow flow;
    if (flow.add(modeLabelAll(SyncMode::Smart), ButtonStyle::Primary, online && any)) askSyncAll(SyncMode::Smart);
    if (flow.add(modeLabelAll(sendMode()), ButtonStyle::Normal, online && any)) askSyncAll(sendMode());
    if (flow.add(modeLabelAll(fetchMode()), ButtonStyle::Normal, online && any)) askSyncAll(fetchMode());
    if (flow.add(cloud() ? tr("Refresh all") : tr("Check all"), ButtonStyle::Normal, online && any)) model_.checkAll();
    if (!online) {
        spacing(0.3f);
        textDim(offlineNote());
        if (offlineHelp_) offlineHelp_();
    }

    sectionTitle(tr("Games"));
    if (games.empty()) {
        textDim(cloud() && !sw() ? tr("No games yet. Choose \"How to add a game?\" on the left.")
                                 : tr("No games yet. Choose \"Add a game\" on the left."));
        return;
    }
    bool first = true;
    for (const auto& g : games) {
        if (first && focusFirstGame) focusNext();
        first = false;
        const ItemResult r = gameRow(g, false, true);
        if (!r.pressed) continue;
        if (sw()) push(PageKind::Game, Purpose::Value, g.name, g.id);
        else select("game:" + g.id, true);
    }
}

// ---------------------------------------------------------------- Page d'un jeu

void Screens::pageGame(const GameInfo& g) {
    const bool online = model_.online();
    const float iconSize = em(sw() ? 6.2f : 5.6f);
    const ImVec2 top = ImGui::GetCursorScreenPos();
    gameIcon(g, top, iconSize);

    const float textX = top.x + iconSize + em(1.1f);
    ImGui::SetCursorScreenPos(ImVec2(textX, top.y + em(0.15f)));
    ImGui::BeginGroup();
    ImGui::PushFont(boldFont(), ImGui::GetStyle().FontSizeBase * 1.45f);
    textColored(col::kText, g.name);
    ImGui::PopFont();
    std::string type = g.official ? tr("Official game") : "Homebrew";
    if (g.official && !g.userName.empty()) type += " · " + trf("user {0}", g.userName);
    textDim(type);
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float lineH = ImGui::GetFontSize();
        const ImU32 color = verdictColor(g, online);
        dot(dl, ImVec2(p.x + em(0.32f), p.y + lineH * 0.55f), em(0.3f), color);
        ImGui::SetCursorScreenPos(ImVec2(p.x + em(0.95f), p.y));
        textColored(color, verdictText(g, online, false));
    }
    ImGui::EndGroup();
    ImGui::SetCursorScreenPos(ImVec2(top.x, std::max(top.y + iconSize, ImGui::GetItemRectMax().y) + em(0.8f)));

    if (!online && !model_.offlineSince().empty()) textColored(col::kOrange, offlineNote());
    else textDim(helpText(g, online));
    if (!g.lastMessage.empty()) textColored(g.lastOk ? col::kGreen : col::kRed, g.lastMessage);
    spacing(0.5f);

    const bool configured = g.verdict != Verdict::NotConfigured;
    const bool can = online && configured && g.pending == 0;
    const bool smartUseful = g.verdict == Verdict::PcNewer || g.verdict == Verdict::SwitchNewer ||
                             g.verdict == Verdict::OnlyPc || g.verdict == Verdict::OnlySwitch;
    ButtonFlow flow;
    if (flow.add(modeLabel(SyncMode::Smart), smartUseful ? ButtonStyle::Primary : ButtonStyle::Normal, can)) {
        askSync(g.id, SyncMode::Smart);
    }
    if (flow.add(modeLabel(sendMode()), ButtonStyle::Normal, can)) askSync(g.id, sendMode());
    if (flow.add(modeLabel(fetchMode()), ButtonStyle::Normal, can)) askSync(g.id, fetchMode());
    if (flow.add(cloud() ? tr("Refresh") : tr("Check"), ButtonStyle::Normal, can)) model_.check(g.id);

    sectionTitle(tr("Save data"));
    // Mode Google Drive : « pc » est cet appareil (ce PC, ou cette Switch), « sw » Google Drive.
    const bool cloudSw = cloud() && sw();
    infoRow(cloud() ? tr("On Google Drive") : sw() ? tr("On this Switch") : tr("On the Switch"),
            saveText(g.swKnown, g.swExists, g.swFiles, g.swBytes));
    if (cloudSw) {
        infoRow(tr("On this Switch"), g.driveOnly ? std::string(tr("Not added to this Switch yet"))
                                                  : saveText(g.pcKnown, g.pcExists, g.pcFiles, g.pcBytes));
    } else {
        // Jeu venu de Google Drive, pas encore sur ce PC : pas de dossier, rien à lire.
        infoRow(tr("On the PC"), g.pcDir.empty() ? std::string(tr("No PC folder chosen"))
                                                 : saveText(g.pcKnown, g.pcExists, g.pcFiles, g.pcBytes));
    }
    infoRow(tr("Latest version"), latestDetail(g), g.verdict == Verdict::Conflict ? col::kOrange : col::kText);
    infoRow(tr("Last sync"), g.lastSync.empty() ? std::string(tr("Never")) : i18n::date(g.lastSync));

    sectionTitle(tr("Game settings"));
    const float valueW = ImGui::GetContentRegionAvail().x * 0.55f;
    const std::string id = g.id;
    // La Switch modifie les jeux du mode local par le PC ; ceux du mode Google Drive sont chez elle.
    const bool editable = !sw() || online || cloud();
    // Mode Google Drive : jeu envoyé par un autre appareil, pas encore dans la liste de celui-ci
    // (PC : il s'ajoute en choisissant son dossier ; Switch : « Ajouter à cette Switch »).
    // L'emplacement sur la Switch est l'identité du jeu sur le Drive : il ne change pas.
    const bool driveOnly = g.driveOnly;
    if (driveOnly) {
        infoRow(tr("Name"), g.name);
    } else if (listRow("##name", tr("Name"), g.name, col::kValue, editable)) {
        editText(tr("Game name"), g.name, [this, id](const std::string& name) {
            std::string err;
            if (!model_.updateGame(id, "name", {name}, err)) showError(err);
        });
    }
    infoRow(tr("Type"), g.official ? tr("Official game") : "Homebrew");
    if (g.official) {
        std::string value = g.titleName.empty() ? g.titleId : g.titleName;
        if (!g.userName.empty()) value += " · " + g.userName;
        if (cloud()) {
            infoRow(tr("Game and user"), value);
        } else if (listRow("##title", tr("Game and user"), value.empty() ? std::string(tr("Choose…")) : value,
                           col::kValue, editable)) {
            chooseTitle(id);
        }
    } else if (cloud()) {
        infoRow(tr("Switch save folder"), fitTail(g.sdPath, valueW));
    } else {
        if (listRow("##sd", tr("Switch save folder"), g.sdPath.empty() ? std::string(tr("Choose…")) : fitTail(g.sdPath, valueW),
                    col::kValue, editable)) {
            chooseSdFolder(id);
        }
    }
    if (cloudSw) {
        if (driveOnly && listRow("##addsw", tr("Add to this Switch"), "", col::kValue,
                                 g.pending == 0 && g.verdict != Verdict::Error)) {
            std::string err;
            if (!model_.updateGame(id, "add", {}, err)) showError(err);
        }
    } else if (listRow("##pc", tr("PC folder"), g.pcDir.empty() ? std::string(tr("Choose…")) : fitTail(g.pcDir, valueW),
                       col::kValue, editable && g.pending == 0)) {
        choosePcFolder(id);
    }
    // Image : choisie sur la Switch (en mode Google Drive, faite ici puis mise sur le Drive).
    if ((!cloud() || (cloudSw && !driveOnly)) && listRow("##icon", tr("Icon"), iconSourceText(g.iconSource), col::kValue, editable)) {
        push(PageKind::IconChoice, Purpose::Value, tr("Game icon"), id);
    }
    // Copies de sécurité de ce jeu : la plus ancienne part quand le nombre est atteint. Mode
    // Google Drive : celles de cet appareil, puis les anciennes versions gardées sur le Drive.
    static const int kGameKeep[] = {-1, 0, 1, 3, 5, 10, 20, 50};
    const auto keepOptions = [](int value, const std::string& defaultText, int& current) {
        std::vector<std::pair<std::string, std::string>> options;
        for (int v : kGameKeep) {
            options.push_back(v < 0 ? std::make_pair(std::string(tr("Default")), defaultText) : backupsOption(v));
            if (v == std::max(-1, value)) current = static_cast<int>(options.size()) - 1;
        }
        return options;
    };
    const std::string keepLabel = cloudSw ? tr("Backups on this Switch (SD card)")
                                  : cloud() ? tr("Backups on this PC")
                                            : tr("Backups to keep");
    if (!driveOnly &&
        listRow("##keep", keepLabel, g.backupsKeep < 0 ? std::string(tr("Default")) : backupsLabel(g.backupsKeep),
                col::kValue, editable)) {
        const std::string defaultText = cloudSw  ? tr("The number chosen in Settings for this Switch")
                                        : cloud() ? tr("The number chosen in Settings for this PC")
                                                  : tr("The number chosen in Settings, on the PC and on the Switch");
        int current = -1;
        auto options = keepOptions(g.backupsKeep, defaultText, current);
        chooseOption(cloud() ? keepLabel + " · " + g.name : trf("Backups to keep: {0}", g.name), std::move(options),
                     current, [this, id](int i) {
                         std::string err;
                         if (!model_.updateGame(id, "backups", {std::to_string(kGameKeep[i])}, err)) showError(err);
                     });
    }
    // Réglage enregistré sur le Drive : le même pour ce jeu sur tous les appareils.
    if (cloud()) {
        const bool known = g.swKnown && g.swExists;
        const std::string value = !known ? std::string("—")
                                  : g.driveKeep < 0 ? std::string(tr("Default"))
                                                    : backupsLabel(g.driveKeep);
        if (listRowSub("##drivekeep", tr("Backups on Google Drive"), tr("The same on all your devices"), value,
                       col::kValue, known && online && g.pending == 0)) {
            int current = -1;
            auto options = keepOptions(
                g.driveKeep, tr("The number chosen in Settings for Google Drive, the same on all your devices"), current);
            chooseOption(std::string(tr("Backups on Google Drive")) + " · " + g.name, std::move(options), current,
                         [this, id](int i) {
                             std::string err;
                             if (!model_.updateGame(id, "drive-backups", {std::to_string(kGameKeep[i])}, err)) {
                                 showError(err);
                             }
                         });
        }
    }
    if (platform_.hasFileDialogs() && !g.pcDir.empty()) {
        if (listRow("##openpc", tr("Open PC folder"), "", col::kValue)) {
            if (!platform_.openFolder(g.pcDir)) showError(tr("This folder doesn't exist yet."));
        }
    }
    const std::string name = g.name;
    const char* removeLabel = driveOnly ? tr("Delete from Google Drive") : tr("Remove this game from the list");
    if (listRow("##remove", removeLabel, "", col::kValue, editable && g.pending == 0 && (!driveOnly || online),
                col::kRed)) {
        const auto gone = [this] {
            select("all");
            focusSidebar_ = true;
        };
        if (cloud() && !driveOnly && online && g.swExists) {
            // Mode Google Drive, jeu aussi sur le Drive : le retirer d'ici seulement, ou l'effacer aussi
            // du Drive (pour tous les appareils).
            DialogSpec spec;
            spec.title = trf("Remove \"{0}\"?", name);
            spec.text = cloudSw ? tr("Remove it from this Switch's list only: its save data stays on Google Drive and on this Switch. Or also delete it from Google Drive, for all your devices: its save data, old versions and image go to the Google Drive trash (recoverable for 30 days).")
                                : tr("Remove it from this PC's list only: its save data stays on Google Drive and on the PC. Or also delete it from Google Drive, for all your devices: its save data, old versions and image go to the Google Drive trash (recoverable for 30 days).");
            spec.altLabel = tr("Remove from the list");
            spec.yesLabel = tr("Also delete from Google Drive");
            spec.danger = true;
            spec.onAlt = [this, id, gone] {
                model_.removeGame(id);
                gone();
            };
            spec.onYes = [this, id, gone] {
                std::string err;
                if (!model_.updateGame(id, "remove-drive", {}, err)) {
                    showError(err);
                    return;
                }
                gone();
            };
            ask(std::move(spec));
            return;
        }
        std::string text;
        if (driveOnly) {
            text = tr("Its save data and old versions on Google Drive go to the Google Drive trash (recoverable for 30 days).");
        } else if (cloudSw) {
            text = tr("The game is removed from this Switch's Google Drive list. Its save data is not deleted, on Google Drive or on this Switch.");
        } else if (cloud()) {
            text = tr("The game is removed from this PC's list. Its save data is not deleted, on Google Drive or on the PC.");
        } else {
            text = tr("The game is removed from the list. Its save data is not deleted, on the Switch or on the PC.");
        }
        confirm(driveOnly ? trf("Delete \"{0}\" from Google Drive?", name) : trf("Remove \"{0}\"?", name), text,
                driveOnly ? tr("Delete") : tr("Remove"), [this, id] {
                    model_.removeGame(id);
                    select("all");
                    focusSidebar_ = true;
                },
                true);
    }
}

// ---------------------------------------------------------------- Ajouter un jeu

void Screens::resetDraft() {
    draft_ = model::NewGame();
    draftNameEdited_ = false;
    draftForwarderId_.clear();
    draftForwarderName_.clear();
}

void Screens::pageAdd() {
    if (cloud() && !sw()) {
        // PC, mode Google Drive : les jeux s'ajoutent sur la Switch, qui lit leur emplacement, leur
        // save et leur image ; ce PC les reçoit du Drive et leur donne un dossier.
        pageTitle(tr("How to add a game?"), tr("In Google Drive mode, games are added on the Switch."));
        textColored(col::kText, tr("1. On the Switch, open MistyFile in Google Drive mode, choose \"Add a game\", then sync it: its save data and image go to Google Drive."));
        spacing(0.4f);
        textColored(col::kText, tr("2. Here, choose \"Refresh all\" in All games: the game appears in the list, marked \"Only on Google Drive\"."));
        spacing(0.4f);
        textColored(col::kText, tr("3. Open it and choose its PC folder: it is added to this PC, ready to sync."));
        return;
    }
    // Mode Google Drive sur la Switch : la liste de ce mode, à part de celle du mode local ; tout
    // se choisit sur cette console, sans dossier du PC.
    const bool cloudSw = cloud() && sw();
    pageTitle(tr("Add a game"), cloudSw ? tr("Its save data will be synced between this Switch and Google Drive.")
                                        : tr("Its save data will be synced between the Switch and a PC folder."));
    const float valueW = ImGui::GetContentRegionAvail().x * 0.55f;

    sectionTitle(tr("Game type (cannot be changed later)"));
    if (optionRow("##hb", "Homebrew", tr("Save data in a folder on the SD card"), !draft_.official)) draft_.official = false;
    if (optionRow("##off", tr("Official game"), tr("Save data managed by the console (cartridge or eShop)"), draft_.official)) {
        draft_.official = true;
    }

    sectionTitle(tr("Locations"));
    if (draft_.official) {
        std::string value = draft_.titleName;
        if (!draft_.userName.empty()) value += " · " + draft_.userName;
        if (listRow("##title", tr("Game and user"), value.empty() ? std::string(tr("Choose…")) : value)) chooseTitle("");
    } else {
        if (listRow("##sd", tr("Switch save folder"), draft_.sdPath.empty() ? std::string(tr("Choose…")) : fitTail(draft_.sdPath, valueW))) {
            chooseSdFolder("");
        }
        // Forwarder déjà installé sur l'écran d'accueil : son image devient celle du jeu (en mode
        // Google Drive, lue sur cette Switch : pas besoin d'être connecté).
        if (listRow("##fwd", tr("Forwarder (optional)"), draftForwarderName_.empty() ? std::string(tr("None")) : draftForwarderName_,
                    col::kValue, cloudSw || model_.online())) {
            chooseForwarder();
        }
    }
    if (!cloudSw &&
        listRow("##pc", tr("PC folder"), draft_.pcDir.empty() ? std::string(tr("Choose…")) : fitTail(draft_.pcDir, valueW))) {
        choosePcFolder("");
    }
    if (listRow("##name", tr("Name"), draft_.name.empty() ? std::string(tr("(automatic)")) : draft_.name)) {
        editText(tr("Game name"), draft_.name, [this](const std::string& name) {
            draft_.name = name;
            draftNameEdited_ = !name.empty();
        });
    }

    const bool hasLocation = draft_.official ? !draft_.titleId.empty() : !draft_.sdPath.empty();
    const bool ready = hasLocation && (cloudSw || !draft_.pcDir.empty());
    spacing(0.8f);
    // Mode Google Drive : la liste est sur cet appareil, pas besoin d'être connecté pour ajouter.
    if (button(tr("Add game"), ButtonStyle::Primary, 0.0f, ready && (!sw() || cloud() || model_.online()))) {
        std::string err;
        const std::string id = model_.addGame(draft_, err);
        if (id.empty()) {
            showError(err);
        } else {
            if (!draft_.official && !draftForwarderId_.empty()) model_.setIcon(id, "title", draftForwarderId_);
            resetDraft();
            select("game:" + id, true);
        }
    }
    if (!ready) {
        spacing(0.3f);
        if (!hasLocation) {
            textDim(draft_.official ? tr("Choose the game and user on the Switch.") : tr("Choose the save folder on the Switch."));
        } else {
            textDim(tr("Choose the PC folder where the save data will be stored."));
        }
    }
    if (!cloud() && !model_.online()) {
        spacing(0.3f);
        textDim(sw() ? tr("Connect to the PC to add a game.")
                     : tr("The Switch must be connected to browse its SD card and games."));
    }
}

// ---------------------------------------------------------------- Accueil

void Screens::pageHome() {
    pageTitle(tr("Home"), tr("Choose how to sync: Google Drive or the local network."));
    if (sw()) textDim(tr("Going back to the home screen closes the connection to the PC. Your games and settings stay as they are."));
    else textDim(tr("While the home screen is shown, the Switch can still connect to this PC. Your games and settings stay as they are."));
    spacing(1.0f);
    if (button(tr("Back to home"), ButtonStyle::Primary)) goHome_ = true;
}

// ---------------------------------------------------------------- Paramètres

void Screens::pageSettings() {
    pageTitle(tr("Settings"));
    const model::Settings& s = model_.settings();
    auto apply = [this](const model::Settings& next) {
        std::string err;
        if (!model_.setSettings(next, err)) showError(err);
    };
    // Switch, mode local : les réglages sont ceux du PC (connecté). Mode Google Drive : ceux de
    // cet appareil, toujours modifiables.
    const bool cloudSw = cloud() && sw();
    const bool online = !sw() || cloud() || model_.online();

    sectionTitle(tr("General"));
    {
        // « Langue (Language) » : retrouvable même dans une langue qu'on ne lit pas.
        std::string label = tr("Language");
        if (std::string(i18n::language()) != "en") label += " (Language)";
        const int current = std::max(0, i18n::languageIndex(i18n::language()));
        if (listRow("##lang", label, i18n::languageAt(static_cast<size_t>(current)).name)) {
            std::vector<std::pair<std::string, std::string>> options;
            for (size_t i = 0; i < i18n::languageCount(); ++i) options.push_back({i18n::languageAt(i).name, ""});
            chooseOption(label, std::move(options), current,
                         [this](int i) { changeLanguage(i18n::languageAt(static_cast<size_t>(i)).code); });
        }
    }

    sectionTitle(tr("Synchronization"));
    if (listRow("##confirm", tr("Ask before replacing a save"), s.confirmOverwrite ? tr("Yes") : tr("No"), col::kValue,
                online)) {
        model::Settings next = s;
        next.confirmOverwrite = !next.confirmOverwrite;
        apply(next);
    }
    if (listRow("##auto", cloud() ? tr("Check games when Google Drive mode opens") : tr("Check games when the Switch connects"), s.autoCheck ? tr("Yes") : tr("No"), col::kValue,
                online)) {
        model::Settings next = s;
        next.autoCheck = !next.autoCheck;
        apply(next);
    }
    // Switch en mode Google Drive : pas de PC ; les nombres de copies sont réglés plus bas (« Cette Switch »).
    const std::string keepLabel = cloud() ? tr("Backups on this PC") : tr("Backups to keep (PC)");
    if (!cloudSw && listRow("##keep", keepLabel, backupsLabel(s.backupsToKeep), col::kValue, online)) {
        static const int kValues[] = {0, 3, 5, 10, 20, 50};
        std::vector<std::pair<std::string, std::string>> options;
        int current = -1;
        for (int v : kValues) {
            options.push_back(backupsOption(v));
            if (v == s.backupsToKeep) current = static_cast<int>(options.size()) - 1;
        }
        chooseOption(keepLabel, std::move(options), current, [this, apply](int i) {
            model::Settings next = model_.settings();
            next.backupsToKeep = kValues[i];
            apply(next);
        });
    }
    if (!cloudSw) driveBackupsRow();

    if (!cloudSw) sectionTitle("PC");
    if (!cloudSw && listRow("##pcname", tr("PC name"), s.pcName, col::kValue, online)) {
        editText(tr("PC name (shown on the Switch)"), s.pcName, [this, apply](const std::string& name) {
            model::Settings next = model_.settings();
            next.pcName = name;
            apply(next);
        });
    }
    if (!sw()) {
        static const int kScales[] = {90, 100, 115, 130, 150};
        const int pct = static_cast<int>(std::lround(s.textScale * 100.0f));
        if (listRow("##scale", tr("Text size"), trf("{0}%", pct))) {
            std::vector<std::pair<std::string, std::string>> options;
            int current = -1;
            for (int v : kScales) {
                options.push_back({trf("{0}%", v), ""});
                if (v == pct) current = static_cast<int>(options.size()) - 1;
            }
            chooseOption(tr("Text size"), std::move(options), current, [this, apply](int i) {
                model::Settings next = model_.settings();
                next.textScale = static_cast<float>(kScales[i]) / 100.0f;
                apply(next);
            });
        }
    }
    const model::Status& st = model_.status();
    if (!st.pcIps.empty()) infoRow(tr("PC IP address"), st.pcIps, col::kValue);

    if (settingsExtra_) settingsExtra_();

    sectionTitle(tr("About"));
    infoRow(tr("Version"), version_, col::kValue);
}

void Screens::changeLanguage(const std::string& code) {
    if (languageHandler_) {
        languageHandler_(code);
        return;
    }
    model::Settings next = model_.settings();
    next.language = code;
    std::string err;
    if (model_.setSettings(next, err)) i18n::setLanguage(code);
    else showError(err);
}

// Hors ligne : sur la Switch, la liste affichée est le dernier état reçu du PC.
std::string Screens::offlineNote() const {
    if (cloud()) return tr("Sign in to Google to use Google Drive (\"Google account\" on the left).");
    if (!sw()) return tr("Open MistyFile on the Switch to connect it to this PC.");
    const std::string since = model_.offlineSince();
    if (since.empty()) return tr("Connect to the PC to sync.");
    return trf("Offline: last known state from {0}. Connect to the PC to sync.", i18n::date(since));
}

std::string backupsLabel(int n) {
    if (n <= 0) return tr("Off");
    return trn("{0} backup", "{0} backups", n);
}

std::pair<std::string, std::string> backupsOption(int n) {
    if (n <= 0) return {tr("Off"), tr("The replaced save data is not kept")};
    return {backupsLabel(n), ""};
}

FirewallAction drawFirewallNotice(FirewallNotice notice, bool waiting) {
    if (notice == FirewallNotice::None) return FirewallAction::None;
    spacing(0.6f);
    if (notice == FirewallNotice::PublicNetwork) {
        textColored(col::kOrange, tr("Your network is set as public: Windows Firewall blocks the Switch."));
        textDim(tr("If it is your home network, set its profile to \"Private\" in the Windows settings. Nothing to open on your router: MistyFile only uses your local network."));
        spacing(0.3f);
        return button(tr("Open network settings")) ? FirewallAction::OpenNetworkSettings : FirewallAction::None;
    }
    textColored(col::kOrange, tr("Windows Firewall blocks MistyFile: the Switch cannot reach this PC."));
    textDim(tr("Nothing to open on your router: MistyFile only uses your local network. Windows asks for administrator permission, then only devices on your local network are allowed, never the Internet."));
    spacing(0.3f);
    const bool pressed =
        button(waiting ? tr("Waiting for Windows…") : tr("Allow on private networks"), ButtonStyle::Primary, 0.0f, !waiting);
    return pressed ? FirewallAction::Allow : FirewallAction::None;
}

void Screens::chooseOption(const std::string& title, std::vector<std::pair<std::string, std::string>> options,
                           int current, std::function<void(int)> onPick) {
    Page& p = push(PageKind::Options, Purpose::Value, title, "");
    p.options = std::move(options);
    p.current = current;
    p.onPick = std::move(onPick);
}

void Screens::driveBackupsRow() {
    if (!cloud()) return;
    const int n = model_.settings().driveBackups;  // -1 : Drive pas encore lu
    const std::string title = tr("Backups on Google Drive");
    if (!listRowSub("##drivekeep", title, tr("The same on all your devices"), n < 0 ? std::string("—") : backupsLabel(n),
                    col::kValue, n >= 0 && model_.online())) {
        return;
    }
    static const int kValues[] = {0, 1, 3, 5, 10, 20, 50};
    std::vector<std::pair<std::string, std::string>> options;
    int current = -1;
    for (int v : kValues) {
        options.push_back(backupsOption(v));
        if (v == n) current = static_cast<int>(options.size()) - 1;
    }
    chooseOption(title, std::move(options), current, [this](int i) {
        model::Settings next = model_.settings();
        next.driveBackups = kValues[i];
        std::string err;
        if (!model_.setSettings(next, err)) showError(err);
    });
}

void Screens::pageOptions(Page& p) {
    pageTitle(p.title);
    for (int i = 0; i < static_cast<int>(p.options.size()); ++i) {
        ImGui::PushID(i);
        const auto& [label, sub] = p.options[static_cast<size_t>(i)];
        if (optionRow("##opt", label, sub, i == p.current)) {
            auto pick = p.onPick;
            pop();
            if (pick) pick(i);
            ImGui::PopID();
            return;
        }
        ImGui::PopID();
    }
}

// ---------------------------------------------------------------- Choix des emplacements

void Screens::applyLocation(const std::string& gameId, Purpose purpose, const std::vector<std::string>& values) {
    if (gameId.empty()) {
        if (purpose == Purpose::GameSd && values.size() == 1) {
            draft_.sdPath = values[0];
            if (!draftNameEdited_) draft_.name = lastComponent(values[0]);
        } else if (purpose == Purpose::GameTitle && values.size() == 4) {
            draft_.titleId = values[0];
            draft_.userId = values[1];
            draft_.titleName = values[2];
            draft_.userName = values[3];
            if (!draftNameEdited_) draft_.name = values[2];
        } else if (purpose == Purpose::GamePc && values.size() == 1) {
            draft_.pcDir = values[0];
        }
        return;
    }
    const char* key = purpose == Purpose::GameSd ? "sd" : purpose == Purpose::GameTitle ? "title" : "pc";
    std::string err;
    if (!model_.updateGame(gameId, key, values, err)) showError(err);
}

void Screens::chooseSdFolder(const std::string& gameId) {
    if (!sw() && !model_.online()) {
        showError(tr("Connect the Switch first: its SD card is browsed remotely."));
        return;
    }
    std::string start = "sdmc:/";
    const GameInfo* g = gameId.empty() ? nullptr : model_.find(gameId);
    const std::string current = g ? g->sdPath : draft_.sdPath;
    if (!current.empty()) start = sdParent(current);
    Page& p = push(PageKind::SdBrowser, Purpose::GameSd, tr("Save folder"), gameId);
    p.token = nextToken_++;
    loadSd(p.token, start);
}

void Screens::chooseTitle(const std::string& gameId) {
    if (!sw() && !model_.online()) {
        showError(tr("Connect the Switch first to see its games."));
        return;
    }
    Page& p = push(PageKind::TitlePicker, Purpose::GameTitle, tr("Game and user"), gameId);
    const uint64_t token = p.token = nextToken_++;
    p.loading = true;
    model_.listProfiles([this, token](bool ok, const std::string& err, const Rows& rows) {
        Page* page = findPage(token);
        if (!page) return;
        page->loading = false;
        if (!ok) {
            page->error = err;
            return;
        }
        page->rows = rows;
        if (rows.size() == 1 && rows[0].size() >= 2) {
            page->profileId = rows[0][0];
            page->profileName = rows[0][1];
            loadTitles(token, page->profileId);
        }
    });
}

void Screens::choosePcFolder(const std::string& gameId) {
    const GameInfo* g = gameId.empty() ? nullptr : model_.find(gameId);
    const std::string current = g ? g->pcDir : draft_.pcDir;
    if (platform_.hasFileDialogs()) {
        const std::string dir = platform_.pickPcFolder(current, tr("PC folder for this save data"));
        if (!dir.empty()) applyLocation(gameId, Purpose::GamePc, {dir});
        return;
    }
    if (!model_.online()) {
        showError(tr("Connect to the PC first."));
        return;
    }
    Page& p = push(PageKind::PcBrowser, Purpose::GamePc, tr("PC folder"), gameId);
    p.token = nextToken_++;
    loadPc(p.token, current.empty() ? "" : pcParent(current));
}

void Screens::loadSd(uint64_t token, const std::string& path) {
    Page* p = findPage(token);
    if (!p) return;
    const uint64_t next = nextToken_++;
    p->token = next;
    p->path = path;
    p->rows.clear();
    p->error.clear();
    p->loading = true;
    model_.listSd(path, [this, next](bool ok, const std::string& err, const Rows& rows) {
        Page* page = findPage(next);
        if (!page) return;
        page->loading = false;
        if (!ok) {
            page->error = err;
            return;
        }
        page->rows = rows;
        std::stable_sort(page->rows.begin(), page->rows.end(), [](const proto::Row& a, const proto::Row& b) {
            const bool da = a.size() > 1 && a[1] == "d", db = b.size() > 1 && b[1] == "d";
            if (da != db) return da;
            return !a.empty() && !b.empty() && a[0] < b[0];
        });
    });
}

void Screens::loadPc(uint64_t token, const std::string& path) {
    Page* p = findPage(token);
    if (!p) return;
    const uint64_t next = nextToken_++;
    p->token = next;
    p->path = path;
    p->rows.clear();
    p->error.clear();
    p->loading = true;
    model_.listPc(path, p->purpose == Purpose::IconFile, [this, next](bool ok, const std::string& err, const Rows& rows) {
        Page* page = findPage(next);
        if (!page) return;
        page->loading = false;
        if (!ok) page->error = err;
        else page->rows = rows;
    });
}

void Screens::loadTitles(uint64_t token, const std::string& userId) {
    Page* p = findPage(token);
    if (!p) return;
    p->titles.clear();
    p->titlesLoading = true;
    p->error.clear();
    model_.listTitles(userId, [this, token, userId](bool ok, const std::string& err, const Rows& rows) {
        Page* page = findPage(token);
        if (!page || page->profileId != userId) return;
        page->titlesLoading = false;
        if (!ok) page->error = err;
        else page->titles = rows;
    });
}

void Screens::pageSdBrowser(Page& p) {
    const bool forNro = p.purpose == Purpose::IconNro;
    pageTitle(p.title, forNro ? tr("Open the app's folder, then choose its .nro file.")
                              : tr("Open the folder that contains the save files, then choose it."));
    textColored(col::kValue, fitTail(p.path, ImGui::GetContentRegionAvail().x));
    spacing(0.3f);

    const uint64_t token = p.token;
    if (!forNro) {
        std::string err;
        const bool valid = agent::checkSdPath(p.path, true, err);
        if (listRow("##choose", tr("Choose this folder"), "", col::kValue, valid && !p.loading)) {
            const std::string gameId = p.gameId;
            const std::vector<std::string> values = {p.path};
            pop();
            applyLocation(gameId, Purpose::GameSd, values);
            return;
        }
    }
    if (p.path != "sdmc:/" && listRow("##up", tr("Parent folder"), "..")) {
        loadSd(token, sdParent(p.path));
        if (navActive()) focusPage_ = true;
        return;
    }

    sectionTitle(tr("Contents"));
    if (p.loading) {
        textDim(tr("Loading…"));
        return;
    }
    if (!p.error.empty()) {
        textColored(col::kRed, p.error);
        return;
    }
    if (p.rows.empty()) {
        textDim(tr("(empty folder)"));
        return;
    }
    std::string open, chosenNro;
    int i = 0;
    for (const auto& row : p.rows) {
        if (row.size() < 3) continue;
        ImGui::PushID(i++);
        if (row[1] == "d") {
            if (listRow("##dir", row[0] + "/", "")) open = sdJoin(p.path, row[0]);
        } else {
            const std::string size = humanSize(std::strtoull(row[2].c_str(), nullptr, 10));
            if (forNro && isNro(row[0])) {
                if (listRow("##nro", row[0], size)) chosenNro = sdJoin(p.path, row[0]);
            } else {
                infoRow(row[0], size, col::kTextDim);
            }
        }
        ImGui::PopID();
    }
    if (!chosenNro.empty()) {
        const std::string gameId = p.gameId;
        // Ferme le navigateur et la page "Image du jeu".
        pop();
        if (!stack_.empty() && stack_.back().kind == PageKind::IconChoice) pop();
        model_.setIcon(gameId, "nro", chosenNro);
        return;
    }
    if (!open.empty()) {
        loadSd(token, open);
        if (navActive()) focusPage_ = true;
    }
}

void Screens::pageTitlePicker(Page& p) {
    pageTitle(p.title, tr("Choose the user, then the game."));
    if (p.loading) {
        textDim(tr("Loading…"));
        return;
    }
    if (!p.error.empty() && p.rows.empty()) {
        textColored(col::kRed, p.error);
        return;
    }
    const uint64_t token = p.token;
    sectionTitle(tr("User"));
    int i = 0;
    for (const auto& row : p.rows) {
        if (row.size() < 2) continue;
        ImGui::PushID(i++);
        if (optionRow("##profile", row[1], "", row[0] == p.profileId) && row[0] != p.profileId) {
            p.profileId = row[0];
            p.profileName = row[1];
            loadTitles(token, row[0]);
        }
        ImGui::PopID();
    }
    if (p.profileId.empty()) return;

    sectionTitle(tr("Game"));
    if (p.titlesLoading) {
        textDim(tr("Loading…"));
        return;
    }
    if (!p.error.empty()) {
        textColored(col::kRed, p.error);
        return;
    }
    if (p.titles.empty()) {
        textDim(tr("No game with save data for this user."));
        return;
    }
    i = 0;
    for (const auto& row : p.titles) {
        if (row.size() < 2) continue;
        ImGui::PushID(i++);
        if (listRowSub("##title", row[1].empty() ? row[0] : row[1], row[0])) {
            const std::string gameId = p.gameId;
            const std::vector<std::string> values = {row[0], p.profileId, row[1], p.profileName};
            ImGui::PopID();
            pop();
            applyLocation(gameId, Purpose::GameTitle, values);
            return;
        }
        ImGui::PopID();
    }
}

void Screens::chooseForwarder() {
    Page& picker = push(PageKind::AppPicker, Purpose::Forwarder, tr("Game forwarder"), "");
    const uint64_t token = picker.token = nextToken_++;
    picker.loading = true;
    // Le nom du homebrew (dossier de la save, ou nom tapé) sert à proposer le bon forwarder en premier.
    std::string hint = draft_.name;
    const std::string sd = draft_.sdPath;
    const size_t at = sd.find("/switch/");
    if (at != std::string::npos) {
        const std::string rest = sd.substr(at + 8);
        hint = rest.substr(0, rest.find('/'));
    }
    model_.listApps([this, token, hint](bool ok, const std::string& err, const Rows& rows) {
        Page* page = findPage(token);
        if (!page) return;
        page->loading = false;
        if (!ok) {
            page->error = err;
            return;
        }
        page->rows = rows;
        // Les noms qui ressemblent au homebrew d'abord ; « 1 » en 3e colonne les marque.
        for (auto& row : page->rows) {
            if (row.size() < 2) continue;
            const int score = std::max(nameMatch(row[1], hint), nameMatch(row[1], draft_.name));
            row.resize(3);
            row[2] = std::to_string(score);
        }
        std::stable_sort(page->rows.begin(), page->rows.end(), [](const proto::Row& a, const proto::Row& b) {
            return (a.size() > 2 ? a[2] : "") > (b.size() > 2 ? b[2] : "");
        });
    });
}

void Screens::pageAppPicker(Page& p) {
    const bool forwarder = p.purpose == Purpose::Forwarder;
    pageTitle(p.title, forwarder ? tr("The forwarder installed for this homebrew: its icon will be used for the game.")
                                 : tr("The chosen app's icon will be used for this game."));
    if (forwarder && listRowSub("##none", tr("None"), tr("Keep the automatic icon"), "")) {
        draftForwarderId_.clear();
        draftForwarderName_.clear();
        pop();
        return;
    }
    if (p.loading) {
        textDim(tr("Loading…"));
        return;
    }
    if (!p.error.empty()) {
        textColored(col::kRed, p.error);
        return;
    }
    if (p.rows.empty()) {
        textDim(tr("No installed apps found."));
        return;
    }
    int i = 0;
    for (const auto& row : p.rows) {
        if (row.size() < 2) continue;
        ImGui::PushID(i++);
        const bool suggested = forwarder && row.size() > 2 && row[2] != "0";
        if (listRowSub("##app", row[1].empty() ? row[0] : row[1], suggested ? trf("Suggested · {0}", row[0]) : row[0])) {
            const std::string gameId = p.gameId;
            const std::string tid = row[0];
            if (forwarder) {
                draftForwarderId_ = tid;
                draftForwarderName_ = row[1].empty() ? tid : row[1];
                if (!draftNameEdited_ && !row[1].empty()) draft_.name = row[1];
                ImGui::PopID();
                pop();
                return;
            }
            ImGui::PopID();
            pop();
            if (!stack_.empty() && stack_.back().kind == PageKind::IconChoice) pop();
            model_.setIcon(gameId, "title", tid);
            return;
        }
        ImGui::PopID();
    }
}

void Screens::pagePcBrowser(Page& p) {
    pageTitle(p.title, p.path.empty() ? tr("Choose a location on the PC.") : "");
    if (!p.path.empty()) {
        textColored(col::kValue, fitTail(p.path, ImGui::GetContentRegionAvail().x));
        spacing(0.3f);
    }
    const uint64_t token = p.token;
    const std::string gameId = p.gameId;
    const bool pickImage = p.purpose == Purpose::IconFile;
    // Image du PC pour un jeu (depuis la Switch) : on choisit un fichier, pas un dossier.
    auto useImage = [this, gameId](const std::string& path) {
        while (!stack_.empty() && stack_.back().kind != PageKind::IconChoice) pop();
        pop();  // la page "Image du jeu" aussi
        model_.setIcon(gameId, "file", path);
    };
    if (pickImage) {
        if (listRow("##typeimg", tr("Type the image path…"))) {
            editText(tr("Image path on the PC"), p.path, [useImage](const std::string& path) {
                if (!path.empty()) useImage(path);
            });
        }
    } else if (!p.path.empty()) {
        if (listRow("##choose", tr("Choose this folder"), "", col::kValue, !p.loading)) {
            const std::vector<std::string> values = {p.path};
            pop();
            applyLocation(gameId, Purpose::GamePc, values);
            return;
        }
        if (listRow("##new", tr("New folder here…"))) {
            const GameInfo* g = gameId.empty() ? nullptr : model_.find(gameId);
            std::string suggestion = g ? g->name : draft_.name;
            if (suggestion.empty()) suggestion = tr("Save");
            const std::string base = p.path;
            editText(tr("New folder name"), suggestion, [this, base, gameId](const std::string& name) {
                if (name.empty()) return;
                if (!stack_.empty() && stack_.back().kind == PageKind::PcBrowser) pop();
                applyLocation(gameId, Purpose::GamePc, {pcJoin(base, name)});
            });
        }
    }
    if (!pickImage && listRow("##type", tr("Type the path…"))) {
        editText(tr("Folder path on the PC"), p.path, [this, gameId](const std::string& path) {
            if (path.empty()) return;
            if (!stack_.empty() && stack_.back().kind == PageKind::PcBrowser) pop();
            applyLocation(gameId, Purpose::GamePc, {path});
        });
    }
    if (!p.path.empty() && listRow("##up", tr("Parent folder"), "..")) {
        loadPc(token, pcParent(p.path));
        if (navActive()) focusPage_ = true;
        return;
    }

    sectionTitle(p.path.empty() ? tr("Locations") : (pickImage ? tr("Folders and images") : tr("Folders")));
    if (p.loading) {
        textDim(tr("Loading…"));
        return;
    }
    if (!p.error.empty()) {
        textColored(col::kRed, p.error);
        return;
    }
    if (p.rows.empty()) {
        textDim(pickImage ? tr("(no subfolders or images)") : tr("(no subfolders)"));
        return;
    }
    std::string open;
    std::string image;
    int i = 0;
    for (const auto& row : p.rows) {
        if (row.size() < 3) continue;
        ImGui::PushID(i++);
        if (row[2] == "image") {
            if (listRow("##img", row[0], tr("Image"), col::kTextDim)) image = row[1];
        } else {
            const std::string value = row[2] == "drive" ? tr("Drive") : "";
            if (listRow("##dir", row[0], value)) open = row[1];
        }
        ImGui::PopID();
    }
    if (!image.empty()) {
        useImage(image);
        return;
    }
    if (!open.empty()) {
        loadPc(token, open);
        if (navActive()) focusPage_ = true;
    }
}

void Screens::pageIconChoice(Page& p) {
    const GameInfo* g = model_.find(p.gameId);
    if (!g) {
        pop();
        return;
    }
    // Mode Google Drive (Switch seulement) : l'image se lit sur cette console, puis va sur le Drive
    // pour les autres appareils ; pas d'image du PC ni de logo à la place.
    const bool cloudSw = cloud() && sw();
    pageTitle(p.title, cloudSw ? tr("Icon shown in the game list, here and on your other devices.") : tr("Icon shown in the game list."));
    const std::string id = g->id;
    const std::string src = g->iconSource;
    const bool online = model_.online() || cloudSw;

    const ImVec2 at = ImGui::GetCursorScreenPos();
    gameIcon(*g, at, em(5.0f));
    ImGui::Dummy(ImVec2(em(5.0f), em(5.0f)));
    spacing(0.4f);

    if (optionRow("##auto", tr("Automatic"), tr("Icon of the game or homebrew app installed on the Switch"),
                  src.empty() || src == "auto" || src == "auto-none", online)) {
        pop();
        model_.setIcon(id, "auto", "");
        return;
    }
    if (listRowSub("##app", tr("Icon of an installed game or app"), tr("Choose from the Switch's list"), "",
                   col::kValue, online)) {
        Page& picker = push(PageKind::AppPicker, Purpose::IconApp, tr("Switch games and apps"), id);
        const uint64_t token = picker.token = nextToken_++;
        picker.loading = true;
        model_.listApps([this, token](bool ok, const std::string& err, const Rows& rows) {
            Page* page = findPage(token);
            if (!page) return;
            page->loading = false;
            if (!ok) page->error = err;
            else page->rows = rows;
        });
        return;
    }
    if (listRowSub("##nro", tr("Icon from a .nro file"), tr("Choose a homebrew app on the SD card"), "", col::kValue,
                   online)) {
        Page& browser = push(PageKind::SdBrowser, Purpose::IconNro, tr(".nro file"), id);
        browser.token = nextToken_++;
        loadSd(browser.token, "sdmc:/switch");
        return;
    }
    if (cloudSw) {
        // Rien d'autre : l'image vient de la Switch.
    } else if (platform_.hasFileDialogs()) {
        if (listRowSub("##file", tr("Image from the PC…"), tr("PNG, JPG, BMP or GIF file"), src == "file" ? tr("Current") : "")) {
            const std::string path = platform_.pickImageFile();
            if (!path.empty()) {
                pop();
                model_.setIcon(id, "file", path);
                return;
            }
        }
    } else if (listRowSub("##file", tr("Image from the PC…"), tr("Browse the PC's folders (PNG, JPG, BMP, GIF)"),
                          src == "file" ? tr("Current") : "", col::kValue, model_.online())) {
        Page& browser = push(PageKind::PcBrowser, Purpose::IconFile, tr("PC image"), id);
        browser.token = nextToken_++;
        loadPc(browser.token, "");
        return;
    }
    if (!cloudSw && optionRow("##none", tr("Default icon"), tr("The MistyFile logo"), src == "none")) {
        pop();
        model_.setIcon(id, "none", "");
        return;
    }
    if (!online) {
        spacing(0.3f);
        textDim(sw() ? tr("Connect to the PC to change the icon.")
                     : tr("The Switch must be connected to get its game icons."));
    }
}

// ================================================================= Actions

std::string Screens::backupNote(bool onPc, const GameInfo* g) const {
    // Copies gardées là où la save est remplacée : nombre propre au jeu, sinon réglage général
    // (celui de la Switch n'est connu que sur elle).
    if (cloud() && !onPc) {  // Google Drive : l'ancienne save y reste comme ancienne version (réglage du Drive)
        const int driveKeep = g && g->driveKeep >= 0 ? g->driveKeep : model_.settings().driveBackups;
        return driveKeep == 0 ? tr("Backups are turned off: the old save data on Google Drive will not be kept.")
                              : tr("The old save data is kept as an old version on Google Drive.");
    }
    const int keep = g && g->backupsKeep >= 0 ? g->backupsKeep
                     : onPc || cloud()        ? model_.settings().backupsToKeep
                                              : (sw() ? localBackups_ : -1);
    if (keep < 0) return tr("The old save data is kept as a backup on the Switch, unless backups are turned off there.");
    // Switch en mode Google Drive : la save remplacée « ici » est celle de cette Switch.
    const bool pcSide = onPc && !(cloud() && sw());
    if (keep == 0) {
        return pcSide ? tr("Backups are turned off on the PC: the old save data will not be kept.")
                      : tr("Backups are turned off on this Switch: the old save data will not be kept.");
    }
    return pcSide ? tr("The old save data is kept as a backup on the PC.")
                  : tr("The old save data is kept as a backup on this Switch.");
}

void Screens::askSync(const std::string& id, SyncMode mode) {
    const GameInfo* g = model_.find(id);
    if (!g) return;
    const bool push = mode == SyncMode::Push;
    const bool targetExists = push ? g->swExists : g->pcExists;
    if (mode == SyncMode::Smart || !model_.settings().confirmOverwrite || !targetExists) {
        model_.sync(id, mode);
        return;
    }
    std::string text;
    if (cloud() && sw()) {
        text = push ? tr("Google Drive's save data will be replaced by this Switch's.")
                    : tr("This Switch's save data will be replaced by Google Drive's.");
    } else if (cloud()) {
        text = push ? tr("Google Drive's save data will be replaced by the PC's.")
                    : tr("The PC's save data will be replaced by Google Drive's.");
    } else if (push) {
        text = sw() ? tr("This Switch's save data will be replaced by the PC's.")
                    : tr("The Switch's save data will be replaced by the PC's.");
    } else {
        text = tr("The PC's save data will be replaced by the Switch's.");
    }
    text += "\n" + backupNote(!push, g);
    confirm(trf("{0}?", modeLabel(mode)), trf("\"{0}\": {1}", g->name, text), modeLabel(mode),
            [this, id, mode] { model_.sync(id, mode); });
}

void Screens::askSyncAll(SyncMode mode) {
    if (mode == SyncMode::Smart || !model_.settings().confirmOverwrite) {
        model_.syncAll(mode);
        return;
    }
    const bool push = mode == SyncMode::Push;
    std::string text;
    if (cloud() && sw()) {
        text = push ? tr("Google Drive's save data will be replaced by this Switch's, for all games.")
                    : tr("This Switch's save data will be replaced by Google Drive's, for all games.");
    } else if (cloud()) {
        text = push ? tr("Google Drive's save data will be replaced by the PC's, for all games.")
                    : tr("The PC's save data will be replaced by Google Drive's, for all games.");
    } else {
        text = push ? tr("The Switch's save data will be replaced by the PC's, for all games.")
                    : tr("The PC's save data will be replaced by the Switch's, for all games.");
    }
    text += "\n" + backupNote(!push);
    confirm(trf("{0}?", modeLabelAll(mode)), text, modeLabelAll(mode), [this, mode] { model_.syncAll(mode); });
}

// ================================================================= Fenêtres de dialogue

void Screens::drawDialog() {
    if (!dialog_ && !queued_.empty()) {
        dialog_ = std::move(queued_.front());
        queued_.erase(queued_.begin());
    }
    if (!dialog_) return;
    Dialog& d = *dialog_;
    const char* popupId = "##dialog";
    if (!d.opened) {
        ImGui::OpenPopup(popupId);
        d.opened = true;
    }
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + vp->Size.x * 0.5f, vp->Pos.y + vp->Size.y * 0.5f), ImGuiCond_Always,
                            ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(em(sw() ? 30.0f : 28.0f), vp->Size.x * 0.9f), 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(em(1.6f), em(1.3f)));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(em(0.6f), em(0.45f)));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, IM_COL32(56, 56, 56, 255));
    enum class Result { None, Yes, No, Alt, Dismissed } result = Result::None;
    std::string text;
    if (ImGui::BeginPopupModal(popupId, nullptr,
                               ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoSavedSettings)) {
        setZone(kZoneDialog);
        bigTitle(d.title, 1.2f);
        spacing(0.3f);
        if (!d.text.empty()) textColored(col::kText, d.text);
        if (!d.highlight.empty()) {
            spacing(0.5f);
            ImGui::PushFont(boldFont(), std::round(ImGui::GetStyle().FontSizeBase * 2.4f));
            const float hw = ImGui::CalcTextSize(d.highlight.c_str()).x;
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, (ImGui::GetContentRegionAvail().x - hw) * 0.5f));
            ImGui::PushStyleColor(ImGuiCol_Text, col::kTeal);
            ImGui::TextUnformatted(d.highlight.c_str());
            ImGui::PopStyleColor();
            ImGui::PopFont();
            spacing(0.3f);
        }
        if (d.kind == Dialog::Kind::Text) {
            if (d.focusFrames > 0) ImGui::SetKeyboardFocusHere();
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::InputText("##text", d.buffer, sizeof(d.buffer), ImGuiInputTextFlags_EnterReturnsTrue)) {
                result = Result::Yes;
            }
        }
        spacing(0.8f);

        const bool ask = d.kind == Dialog::Kind::Ask;
        const std::string noLabel = ask ? d.noLabel : (d.kind == Dialog::Kind::Message ? "" : tr("Cancel"));
        const std::string yes = d.kind == Dialog::Kind::Message ? "OK" : d.yesLabel;
        const bool hasNo = !noLabel.empty();
        const bool hasYes = !yes.empty();
        const bool hasAlt = ask && !d.altLabel.empty();
        const float gap = em(0.6f);
        const float wYes = hasYes ? buttonWidth(yes.c_str()) : 0.0f;
        const float wNo = hasNo ? buttonWidth(noLabel.c_str()) : 0.0f;
        const float wAlt = hasAlt ? buttonWidth(d.altLabel.c_str()) : 0.0f;
        const int count = (hasYes ? 1 : 0) + (hasNo ? 1 : 0) + (hasAlt ? 1 : 0);
        const float total = wYes + wNo + wAlt + gap * static_cast<float>(std::max(0, count - 1));
        // Trois choix trop larges pour une ligne : les uns sous les autres, toute la largeur.
        const float full = ImGui::GetContentRegionAvail().x;
        const bool stacked = hasAlt && total > full;
        // Curseur au départ : "non" si le choix est risqué, sinon "oui".
        const bool focusNo = hasNo && (d.danger || !hasYes);
        auto noButton = [&](float w) {
            if (d.focusFrames > 0 && focusNo) focusNext();
            if (button((noLabel + "##no").c_str(), ButtonStyle::Normal, w)) result = Result::No;
        };
        auto altButton = [&](float w) {
            if (button((d.altLabel + "##alt").c_str(), ButtonStyle::Normal, w)) result = Result::Alt;
        };
        auto yesButton = [&](float w) {
            if (d.focusFrames > 0 && !focusNo && d.kind != Dialog::Kind::Text) focusNext();
            if (button((yes + "##yes").c_str(), d.danger ? ButtonStyle::Danger : ButtonStyle::Primary, w)) {
                result = Result::Yes;
            }
        };
        if (stacked) {
            altButton(full);
            if (hasYes) yesButton(full);
            if (hasNo) noButton(full);
        } else {
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(0.0f, full - total));
            if (hasNo) {
                noButton(wNo);
                if (hasYes || hasAlt) ImGui::SameLine(0.0f, gap);
            }
            if (hasAlt) {
                altButton(wAlt);
                if (hasYes) ImGui::SameLine(0.0f, gap);
            }
            if (hasYes) yesButton(wYes);
        }
        if (!hasYes && !hasNo) ImGui::Dummy(ImVec2(1.0f, 1.0f));
        cancelFocusNext();
        if (d.focusFrames > 0) --d.focusFrames;
        if (backPressed() && (hasNo || d.kind == Dialog::Kind::Message)) {
            result = Result::No;
            playSound(Sound::Back);
        }
        if (d.dismissed) result = Result::Dismissed;
        if (result != Result::None) {
            text = d.buffer;
            ImGui::CloseCurrentPopup();
        }
        setZone(kZoneNone);
        ImGui::EndPopup();
    } else {
        result = Result::No;  // fermée autrement
    }
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);

    if (result == Result::None) return;
    std::unique_ptr<Dialog> done = std::move(dialog_);
    if (result == Result::Dismissed) return;
    if (result == Result::Alt) {
        if (done->onAlt) done->onAlt();
        return;
    }
    if (result != Result::Yes) {
        if (done->onNo) done->onNo();
        return;
    }
    if ((done->kind == Dialog::Kind::Confirm || done->kind == Dialog::Kind::Ask) && done->onYes) done->onYes();
    if (done->kind == Dialog::Kind::Text && done->onText) done->onText(text);
}

}  // namespace sb::ui
