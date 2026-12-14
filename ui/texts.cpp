#include "texts.hpp"

#include <algorithm>

#include "agent.hpp"
#include "i18n.hpp"
#include "tree.hpp"

namespace sb::ui {

using model::GameInfo;
using model::SyncMode;
using model::Verdict;

TextView& textView() {
    static TextView view;
    return view;
}

namespace {
bool sw() { return textView().console; }
bool cloud() { return textView().cloud; }
// Dernière copie venue d'une console (« 3ds » : mode Google Drive de l'app 3DS).
bool fromConsole(const GameInfo& g) { return g.lastFrom == "switch" || g.lastFrom == "3ds"; }
}  // namespace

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

// Pas encore de compte Google : où se connecter.
static std::string signInText() {
    return textView().compact ? tr("Sign in to Google to use Google Drive (\"Google\" tab).")
                              : tr("Sign in to Google to use Google Drive (\"Google account\" on the left).");
}

// Mode Google Drive sur la Switch : cette Switch d'un côté, Google Drive de l'autre.
static std::string cloudHelpTextSwitch(const GameInfo& g, bool online) {
    switch (g.verdict) {
        case Verdict::NotConfigured:
            return tr("This game's save data is on Google Drive. Add it to this Switch (below), then receive it.");
        case Verdict::Unknown:
            if (!online) return signInText();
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
static std::string cloudHelpText(const GameInfo& g, bool online) {
    if (sw()) return cloudHelpTextSwitch(g, online);
    switch (g.verdict) {
        case Verdict::NotConfigured:
            if (g.driveOnly) {
                return tr("This game's save data is on Google Drive. Choose its PC folder (below), then receive it.");
            }
            return tr("Choose the PC folder of the save data (settings below).");
        case Verdict::Unknown:
            if (!online) return signInText();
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
            if (g.card) return tr("This game's save data is on its cartridge: insert it in the Switch to sync.");
            return tr("The game is running on the Switch: close it (HOME, then X) to sync.");
        case Verdict::Error:
            return g.errorText.empty() ? tr("Unable to read one of the two saves.") : g.errorText;
    }
    return "";
}

std::string lastComponent(std::string path) {
    while (!path.empty() && (path.back() == '/' || path.back() == '\\')) path.pop_back();
    const size_t cut = path.find_last_of("/\\");
    std::string name = cut == std::string::npos ? path : path.substr(cut + 1);
    if (name.size() > 4 && name.compare(name.size() - 4, 4, ".nro") == 0) name.resize(name.size() - 4);
    return name;
}

// Nom d'un fichier .sav sans son extension : celui de la ROM, donc du jeu.
std::string ndsName(const std::string& path) {
    const std::string name = lastComponent(path);
    const size_t dot = name.rfind('.');
    return dot == std::string::npos ? name : name.substr(0, dot);
}

std::string mediaText(sb::Platform platform, bool card) {
    switch (platform) {
        case sb::Platform::Ctr: return card ? tr("Cartridge") : tr("Digital");
        case sb::Platform::Nds: return tr("DS game");
        case sb::Platform::Switch: break;
    }
    return "";
}

std::string mediaText(const model::GameInfo& g) { return mediaText(g.platform, g.card); }

// Sorte de jeu, affichée sous son nom.
std::string typeText(const model::GameInfo& g) {
    switch (g.platform) {
        case sb::Platform::Ctr: return std::string(tr("3DS game")) + " · " + mediaText(g);
        case sb::Platform::Nds: return tr("DS game");
        case sb::Platform::Switch: break;
    }
    return g.official ? tr("Official game") : "Homebrew";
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

static std::string cloudLatestDetailSwitch(const GameInfo& g) {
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
            if (fromConsole(g)) return tr("Same on both · from this Switch");
            return tr("Same on both");
        default:
            break;
    }
    if (g.driveOnly) return tr("On Google Drive (not on this Switch yet)");
    if (g.lastFrom == "drive") return tr("Last synced from Google Drive");
    if (fromConsole(g)) return tr("Last synced from this Switch");
    return tr("Not known yet");
}

static std::string cloudLatestDetail(const GameInfo& g) {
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
            if (fromConsole(g)) return tr("Same on both · from the Switch");
            if (g.lastFrom == "pc") return tr("Same on both · from the PC");
            return tr("Same on both");
        default:
            break;
    }
    if (fromConsole(g)) return tr("Last synced from the Switch");
    if (g.lastFrom == "pc") return tr("Last synced from the PC");
    return tr("Not known yet");
}

std::string verdictText(const GameInfo& g, bool online, bool shortText) {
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
            if (g.card) return tr("Insert the cartridge");
            return shortText ? tr("Game running") : tr("Game running on the Switch");
        case Verdict::Error:
            return tr("Error");
    }
    return "";
}

std::string backupsLabel(int n) {
    if (n <= 0) return tr("Off");
    return trn("{0} backup", "{0} backups", n);
}

std::pair<std::string, std::string> backupsOption(int n) {
    if (n <= 0) return {tr("Off"), tr("The replaced save data is not kept")};
    return {backupsLabel(n), ""};
}

std::string backupNote(bool onPc, const GameInfo* g, const model::Settings& settings, int localBackups) {
    // Copies gardées là où la save est remplacée : nombre propre au jeu, sinon réglage général
    // (celui de la Switch n'est connu que sur elle).
    if (cloud() && !onPc) {  // Google Drive : l'ancienne save y reste comme ancienne version (réglage du Drive)
        const int driveKeep = g && g->driveKeep >= 0 ? g->driveKeep : settings.driveBackups;
        return driveKeep == 0 ? tr("Backups are turned off: the old save data on Google Drive will not be kept.")
                              : tr("The old save data is kept as an old version on Google Drive.");
    }
    const int keep = g && g->backupsKeep >= 0 ? g->backupsKeep
                     : onPc || cloud()        ? settings.backupsToKeep
                                              : (sw() ? localBackups : -1);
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

// Ce qui sera remplacé par une copie (push : vers la console, ou vers Google Drive).
std::string replaceText(bool push) {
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
    return text;
}

std::string replaceAllText(bool push) {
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
    return text;
}

}  // namespace sb::ui
