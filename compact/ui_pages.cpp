// Contenu des pages des petites consoles : lignes de chaque page, et ce qu'elles font.
// Mêmes textes et mêmes règles que les pages de l'app Switch (ui/screens.cpp).

#include <algorithm>
#include <cctype>
#include <cstdlib>

#include "i18n.hpp"
#include "texts.hpp"
#include "theme.hpp"
#include "ui.hpp"

namespace sb::compact {

using namespace theme;
using model::GameInfo;
using model::SyncMode;
using model::Verdict;
using ui::GoogleAccount;

namespace {

// "2026-12-06_22-15-03" -> date dans le format de la langue.
std::string prettyDate(const std::string& stamp) {
    if (stamp.size() < 16 || stamp[4] != '-' || stamp[10] != '_') return stamp;
    return i18n::date(stamp.substr(8, 2) + "/" + stamp.substr(5, 2) + "/" + stamp.substr(0, 4) + " " +
                      stamp.substr(11, 2) + ":" + stamp.substr(14, 2));
}

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Même save (la carte SD ne distingue pas majuscules et minuscules).
bool samePlace(const GameInfo& g, const agent::Location& loc) {
    if (g.platform != loc.platform()) return false;
    if (loc.kind != agent::Location::Kind::Ctr) return lower(g.sdPath) == lower(loc.path);
    return g.card == loc.card && lower(g.titleId) == lower(loc.titleId);
}

std::string yesNo(bool on) { return on ? tr("Yes") : tr("No"); }

}  // namespace

// ================================================================= Sortes de lignes

Ui::Row Ui::heading(const std::string& label) {
    Row r;
    r.id = "#" + label;
    r.label = label;
    r.heading = true;
    return r;
}

Ui::Row Ui::note(const std::string& id, const std::string& text) {
    Row r;
    r.id = id;
    r.sub = text;
    return r;
}

Ui::Row Ui::info(const std::string& id, const std::string& label, const std::string& value) {
    Row r;
    r.id = id;
    r.label = label;
    r.value = value;
    return r;
}

Ui::Row Ui::action(const std::string& id, const std::string& label, const std::string& value,
                   std::function<void()> pick, bool enabled) {
    Row r;
    r.id = id;
    r.label = label;
    r.value = value;
    r.valueColor = kValue;
    r.enabled = enabled;
    r.pick = std::move(pick);
    return r;
}

std::vector<Ui::Row> Ui::build() {
    std::vector<Row> out;
    switch (page().kind) {
        case Kind::Home: buildHome(out); break;
        case Kind::Games: buildGames(out); break;
        case Kind::Add: buildAdd(out); break;
        case Kind::Link:
            if (app_.cloud()) buildGoogle(out);
            else buildPc(out);
            break;
        case Kind::More: buildMore(out); break;
        case Kind::Game: buildGame(out); break;
        case Kind::Draft: buildDraft(out); break;
        case Kind::SdBrowser: buildSdBrowser(out); break;
        case Kind::PcBrowser: buildPcBrowser(out); break;
        case Kind::Options: buildOptions(out); break;
        case Kind::Settings: buildSettings(out); break;
        case Kind::Log: buildLog(out); break;
        case Kind::Backups: buildBackups(out); break;
        case Kind::BackupCopies: buildBackupCopies(out); break;
    }
    return out;
}

// ================================================================= Accueil

void Ui::buildHome(std::vector<Row>& out) {
    Row cloud = action("cloud", "Google Drive", "", [this] { enterMode(ConsoleApp::View::Cloud); });
    cloud.sub = tr("Remote backup");
    cloud.help = tr("Your saves on your own Google Drive, without a PC.");
    Row local = action("local", tr("Local network"), "", [this] { enterMode(ConsoleApp::View::Local); });
    local.sub = tr("PC and Switch on the same network");
    local.help = tr("Your saves in folders of your PC, where MistyFile must be open.");
    out.push_back(std::move(cloud));
    out.push_back(std::move(local));
    if (page().selected.empty()) page().selected = app_.lastMode() == ConsoleApp::View::Cloud ? "cloud" : "local";
}

// ================================================================= Jeux

std::string Ui::gamesSummary() const {
    const auto& games = app_.model().games();
    int upToDate = 0, toSend = 0, toFetch = 0, conflicts = 0;
    for (const auto& g : games) {
        if (g.verdict == Verdict::UpToDate) ++upToDate;
        if (g.verdict == Verdict::Conflict) ++conflicts;
        const bool pcAhead = g.verdict == Verdict::PcNewer || g.verdict == Verdict::OnlyPc;
        const bool swAhead = g.verdict == Verdict::SwitchNewer || g.verdict == Verdict::OnlySwitch;
        // Mode Google Drive : « pc » est cette console, « sw » Google Drive.
        if (app_.cloud() ? pcAhead : swAhead) ++toSend;
        if (app_.cloud() ? swAhead : pcAhead) ++toFetch;
    }
    std::string text = trn("{0} game", "{0} games", games.size());
    if (games.empty()) return text;
    text += " · " + trf("{0} up to date", upToDate);
    if (toSend) text += " · " + trf("{0} to send", toSend);
    if (toFetch) text += " · " + trf("{0} to receive", toFetch);
    if (conflicts) text += " · " + trn("{0} conflict", "{0} conflicts", conflicts);
    return text;
}

Color Ui::verdictColor(const GameInfo& g) const {
    if (g.pending > 0) return kTeal;
    switch (g.verdict) {
        case Verdict::UpToDate: return kGreen;
        case Verdict::PcNewer:
        case Verdict::SwitchNewer:
        case Verdict::OnlyPc:
        case Verdict::OnlySwitch: return kBlue;
        case Verdict::Conflict:
        case Verdict::Busy: return kOrange;
        case Verdict::Error: return kRed;
        default: return kGray;
    }
}

std::string Ui::offlineNote() const {
    if (app_.cloud()) return tr("Sign in to Google to use Google Drive (\"Google\" tab).");
    const std::string since = app_.local().offlineSince();
    if (since.empty()) return tr("Connect to the PC to sync.");
    return trf("Offline: last known state from {0}. Connect to the PC to sync.", i18n::date(since));
}

void Ui::buildGames(std::vector<Row>& out) {
    ui::Model& m = app_.model();
    const bool online = m.online();
    const auto& games = m.games();
    page().intro = online ? "" : offlineNote();
    if (games.empty()) {
        out.push_back(note("none", tr("No games yet. Choose \"Add a game\".")));
        Row add = action("add", tr("Add a game"), "", [this] { root(Kind::Add); });
        add.primary = true;
        out.push_back(std::move(add));
        return;
    }
    Row all = action("all:smart", ui::modeLabelAll(SyncMode::Smart), "", [this] { askSyncAll(SyncMode::Smart); }, online);
    all.primary = true;
    all.help = tr("For each game, the newer save data replaces the older one. Games in conflict are left as they are.");
    out.push_back(std::move(all));
    for (const auto& g : games) {
        const std::string id = g.id;
        Row r = action("game:" + id, g.name, "", [this, id] { openGame(id); });
        r.sub = ui::mediaText(g) + " · " + ui::verdictText(g, online, true);
        r.dot = verdictColor(g);
        r.icon = g.iconVersion ? "g:" + id + ":" + std::to_string(g.iconVersion) : "-";
        r.chevron = true;
        if (page().selected.empty()) page().selected = r.id;  // en arrivant : le premier jeu
        out.push_back(std::move(r));
    }
    out.push_back(heading(tr("All games")));
    out.push_back(action("all:check", app_.cloud() ? tr("Refresh all") : tr("Check all"), "",
                         [this] { app_.model().checkAll(); }, online));
    for (SyncMode mode : {ui::sendMode(), ui::fetchMode()}) {
        out.push_back(action(mode == ui::sendMode() ? "all:send" : "all:fetch", ui::modeLabelAll(mode), "",
                             [this, mode] { askSyncAll(mode); }, online));
    }
}

void Ui::openGame(const std::string& id) {
    const GameInfo* g = app_.model().find(id);
    if (!g) return;
    Page p;
    p.kind = Kind::Game;
    p.id = id;
    p.title = g->name;
    push(std::move(p));
}

void Ui::askSync(const std::string& id, SyncMode mode) {
    ui::Model& m = app_.model();
    const GameInfo* g = m.find(id);
    if (!g) return;
    const bool push = mode == SyncMode::Push;
    const bool targetExists = push ? g->swExists : g->pcExists;
    if (mode == SyncMode::Smart || !m.settings().confirmOverwrite || !targetExists) return m.sync(id, mode);
    const std::string text = ui::replaceText(push) + "\n" + ui::backupNote(!push, g, m.settings(), app_.backupsToKeep());
    confirm(trf("{0}?", ui::modeLabel(mode)), trf("\"{0}\": {1}", g->name, text), ui::modeLabel(mode),
            [this, id, mode] { app_.model().sync(id, mode); }, false);
}

void Ui::askSyncAll(SyncMode mode) {
    ui::Model& m = app_.model();
    if (mode == SyncMode::Smart || !m.settings().confirmOverwrite) return m.syncAll(mode);
    const bool push = mode == SyncMode::Push;
    const std::string text =
        ui::replaceAllText(push) + "\n" + ui::backupNote(!push, nullptr, m.settings(), app_.backupsToKeep());
    confirm(trf("{0}?", ui::modeLabelAll(mode)), text, ui::modeLabelAll(mode),
            [this, mode] { app_.model().syncAll(mode); }, false);
}

// ================================================================= Page d'un jeu

void Ui::change(const std::string& id, const std::string& key, const std::vector<std::string>& values) {
    std::string err;
    if (!app_.model().updateGame(id, key, values, err)) error(err);
    rebuild_ = true;
}

void Ui::editName(const std::string& id, const std::string& current) {
    std::string name;
    if (!app_.host().keyboard(tr("Game name"), current, name)) return;
    if (!id.empty()) return change(id, "name", {name});
    if (!name.empty()) draft_.name = name;
}

void Ui::buildGame(std::vector<Row>& out) {
    const GameInfo* found = app_.model().find(page().id);
    if (!found) return;
    const GameInfo& g = *found;
    page().title = g.name;
    const std::string id = g.id;
    const bool online = app_.model().online(), cloud = app_.cloud(), nds = g.platform == Platform::Nds;
    const bool can = online && g.verdict != Verdict::NotConfigured && g.pending == 0;
    const bool ready = can && !(g.card && g.verdict == Verdict::Busy);  // sa cartouche est là
    const bool editable = online || cloud;  // mode local : la liste est celle du PC

    if (g.driveOnly) {
        Row add = action("add", tr("Add to this Switch"), "", [this, id] { change(id, "add", {}); },
                         g.pending == 0 && g.verdict != Verdict::Error);
        add.primary = true;
        out.push_back(std::move(add));
    }
    Row smart = action("smart", ui::modeLabel(SyncMode::Smart), "", [this, id] { askSync(id, SyncMode::Smart); }, ready);
    smart.primary = g.verdict == Verdict::PcNewer || g.verdict == Verdict::SwitchNewer ||
                    g.verdict == Verdict::OnlyPc || g.verdict == Verdict::OnlySwitch;
    out.push_back(std::move(smart));
    for (SyncMode mode : {ui::sendMode(), ui::fetchMode()}) {
        out.push_back(action(mode == ui::sendMode() ? "send" : "fetch", ui::modeLabel(mode), "",
                             [this, id, mode] { askSync(id, mode); }, ready));
    }
    out.push_back(action("check", cloud ? tr("Refresh") : tr("Check"), "", [this, id] { app_.model().check(id); }, can));

    out.push_back(heading(tr("Save data")));
    const std::string sw = ui::saveText(g.swKnown, g.swExists, g.swFiles, g.swBytes);
    const std::string pc = ui::saveText(g.pcKnown, g.pcExists, g.pcFiles, g.pcBytes);
    if (cloud) {  // « pc » est cette console, « sw » Google Drive
        out.push_back(info("here", tr("On this Switch"), g.driveOnly ? std::string(tr("Not added to this Switch yet")) : pc));
        out.push_back(info("there", tr("On Google Drive"), sw));
    } else {
        out.push_back(info("here", tr("On this Switch"), sw));
        out.push_back(info("there", tr("On the PC"),
                           !g.pcDir.empty() ? pc : std::string(nds ? tr("No save file chosen on the PC") : tr("No PC folder chosen"))));
    }
    out.push_back(info("latest", tr("Latest version"), ui::latestDetail(g)));
    out.push_back(info("last", tr("Last sync"), g.lastSync.empty() ? std::string(tr("Never")) : i18n::date(g.lastSync)));

    out.push_back(heading(tr("Game settings")));
    if (g.driveOnly) out.push_back(info("name", tr("Name"), g.name));
    else out.push_back(action("name", tr("Name"), g.name, [this, id, name = g.name] { editName(id, name); }, editable));
    const bool movable = editable && g.pending == 0;
    if (!nds) {
        out.push_back(info("title", tr("Game"), g.titleName.empty() ? g.titleId : g.titleName));
        out.push_back(info("media", tr("Type"), ui::mediaText(g)));
    } else if (cloud) {  // l'emplacement est l'identité du jeu sur le Drive : il ne change pas
        out.push_back(info("file", tr("Save file on the Switch"), g.sdPath));
    } else {
        out.push_back(action("file", tr("Save file on the Switch"), g.sdPath, [this, id] { openSdBrowser(id); }, movable));
    }
    if (!cloud) {
        out.push_back(action("pc", nds ? tr("Save file on the PC") : tr("PC folder"),
                             g.pcDir.empty() ? std::string(tr("Choose…")) : g.pcDir, [this, id] { openPcBrowser(id); }, movable));
    }
    static const std::vector<int> kGameKeep = {-1, 0, 1, 3, 5, 10, 20, 50};
    const auto keepText = [](int n) { return n < 0 ? std::string(tr("Default")) : ui::backupsLabel(n); };
    if (!g.driveOnly) {
        const std::string label = cloud ? tr("Backups on this Switch (SD card)") : tr("Backups to keep");
        const std::string text = cloud ? tr("The number chosen in Settings for this Switch")
                                       : tr("The number chosen in Settings, on the PC and on the Switch");
        out.push_back(action("keep", label, keepText(g.backupsKeep), [this, id, label, text, now = g.backupsKeep] {
            chooseKeep(label, kGameKeep, now, text, [this, id](int n) { change(id, "backups", {std::to_string(n)}); });
        }, editable));
    }
    if (cloud) {  // réglage enregistré sur le Drive : le même sur tous les appareils
        const bool known = g.swKnown && g.swExists;
        Row r = action("drivekeep", tr("Backups on Google Drive"), known ? keepText(g.driveKeep) : std::string("-"),
                       [this, id, now = g.driveKeep] {
                           chooseKeep(tr("Backups on Google Drive"), kGameKeep, now,
                                      tr("The number chosen in Settings for Google Drive, the same on all your devices"),
                                      [this, id](int n) { change(id, "drive-backups", {std::to_string(n)}); });
                       },
                       known && online && g.pending == 0);
        r.sub = tr("The same on all your devices");
        out.push_back(std::move(r));
    }
    Row remove = action("remove", g.driveOnly ? tr("Delete from Google Drive") : tr("Remove this game from the list"), "",
                        [this, id] {
                            if (const GameInfo* game = app_.model().find(id)) askRemove(*game);
                        },
                        movable && (!g.driveOnly || online));
    remove.labelColor = kRed;
    out.push_back(std::move(remove));
}

void Ui::askRemove(const GameInfo& g) {
    const std::string id = g.id, name = g.name;
    const auto remove = [this, id] { app_.model().removeGame(id); };
    if (app_.cloud() && !g.driveOnly && app_.model().online() && g.swExists) {
        // Jeu aussi sur le Drive : le retirer d'ici seulement, ou l'effacer aussi du Drive.
        Dialog d;
        d.title = trf("Remove \"{0}\"?", name);
        d.text = tr("Remove it from this Switch's list only: its save data stays on Google Drive and on this Switch. Or also delete it from Google Drive, for all your devices: its save data, old versions and image go to the Google Drive trash (recoverable for 30 days).");
        d.buttons.push_back({tr("Remove from the list"), false, false, remove});
        d.buttons.push_back({tr("Also delete from Google Drive"), true, false, [this, id] { change(id, "remove-drive", {}); }});
        d.buttons.push_back({tr("Cancel"), false, false, nullptr});
        d.focus = 2;
        ask(std::move(d));
        return;
    }
    std::string text;
    if (g.driveOnly) {
        text = tr("Its save data and old versions on Google Drive go to the Google Drive trash (recoverable for 30 days).");
    } else if (app_.cloud()) {
        text = tr("The game is removed from this Switch's Google Drive list. Its save data is not deleted, on Google Drive or on this Switch.");
    } else {
        text = tr("The game is removed from the list. Its save data is not deleted, on the Switch or on the PC.");
    }
    confirm(g.driveOnly ? trf("Delete \"{0}\" from Google Drive?", name) : trf("Remove \"{0}\"?", name), text,
            g.driveOnly ? tr("Delete") : tr("Remove"), remove, true);
}

// ================================================================= Ajouter un jeu

// Jeux de la console : la cartouche, les jeux 3DS installés qui ont une save, puis les fichiers .sav
// des dossiers habituels. Les listes arrivent par rappels, une par une ; en attendant, l'ancienne
// liste reste affichée.
void Ui::loadCandidates() {
    if (scan_ == Scan::Running) return;
    scan_ = Scan::Running;
    scanCartridge_ = app_.cartridge();
    candidatesError_.clear();
    later([this, mode = app_.view()] {
        if (app_.view() != mode) {
            scan_ = Scan::None;
            return;
        }
        const auto found = std::make_shared<std::vector<Candidate>>();
        const std::vector<std::string> folders = app_.host().ndsFolders();
        const auto left = std::make_shared<size_t>(1 + folders.size());
        const auto done = [this, found, left, mode] {
            if (--*left > 0 || app_.view() != mode) return;
            candidates_ = std::move(*found);
            std::stable_sort(candidates_.begin(), candidates_.end(), [](const Candidate& a, const Candidate& b) {
                if (a.loc.card != b.loc.card) return a.loc.card;
                if (a.loc.kind != b.loc.kind) return a.loc.kind == agent::Location::Kind::Ctr;
                return lower(a.name) < lower(b.name);
            });
            scan_ = Scan::Done;
            rebuild_ = true;
        };
        app_.model().listTitles("", [this, found, done](bool ok, const std::string& err, const ui::Rows& rows) {
            if (!ok) candidatesError_ = err;
            for (const auto& row : rows) {
                if (row.size() < 2 || !agent::isHex(row[0], 16)) continue;
                Candidate c;
                c.loc.kind = agent::Location::Kind::Ctr;
                c.loc.titleId = row[0];
                c.loc.card = row.size() > 2 && row[2] == "card";
                c.name = row[1];
                found->push_back(std::move(c));
            }
            done();
        });
        for (const auto& folder : folders) {
            app_.model().listSd(folder, [found, done, folder](bool ok, const std::string&, const ui::Rows& rows) {
                for (const auto& row : rows) {
                    if (!ok || row.size() < 2 || row[1] != "f" || !agent::isNdsSaveName(row[0])) continue;
                    Candidate c;
                    c.loc.kind = agent::Location::Kind::Nds;
                    c.loc.path = ui::sdJoin(folder, row[0]);
                    c.name = ui::ndsName(row[0]);
                    c.sub = folder;
                    found->push_back(std::move(c));
                }
                done();
            });
        }
    });
}

void Ui::buildAdd(std::vector<Row>& out) {
    if (!app_.cloud() && !app_.model().online()) {
        page().intro = tr("Connect to the PC to add a game.");
    } else {
        page().intro = app_.cloud() ? tr("Its save data will be synced between this Switch and Google Drive.")
                                    : tr("Its save data will be synced between the Switch and a PC folder.");
    }
    if (scan_ != Scan::Done && candidates_.empty()) {
        out.push_back(note("loading", tr("Loading…")));
        return;
    }
    const auto put = [&](const Candidate& c) {
        Row r = action("add:" + c.loc.key(), c.name, "", [this, c] { pickCandidate(c); });
        r.sub = c.sub;
        for (const auto& g : app_.model().games()) {
            if (!samePlace(g, c.loc)) continue;
            r.sub = g.driveOnly ? tr("Only on Google Drive") : tr("Already in the list");
            if (!g.driveOnly) r.labelColor = kDim;
        }
        r.icon = "c:" + c.loc.key();
        iconOf_[r.icon] = c.loc;
        r.chevron = true;
        out.push_back(std::move(r));
    };
    const auto digital = std::find_if(candidates_.begin(), candidates_.end(), [](const Candidate& c) { return !c.loc.card; });
    const auto nds = std::find_if(digital, candidates_.end(),
                                  [](const Candidate& c) { return c.loc.kind == agent::Location::Kind::Nds; });
    out.push_back(heading(tr("Cartridge in the console")));
    std::for_each(candidates_.begin(), digital, put);
    if (digital == candidates_.begin()) {
        out.push_back(note("nocard", app_.cartridge().empty()     ? tr("Empty: insert a 3DS cartridge to add its game.")
                                     : app_.cartridge() == "nds" ? tr("DS cartridge: MistyFile cannot read its save data yet.")
                                                                 : tr("No save data on this cartridge yet: start the game once.")));
    }
    out.push_back(heading(tr("Digital 3DS games")));
    std::for_each(digital, nds, put);
    if (digital == nds) {
        out.push_back(note("noctr", candidatesError_.empty() ? std::string(tr("No installed game with save data.")) : candidatesError_));
    }
    out.push_back(heading(tr("DS games on the SD card")));
    std::for_each(nds, candidates_.end(), put);
    Row browse = action("browse", tr("Choose a .sav file…"), "", [this] { openSdBrowser(""); });
    browse.sub = tr("Its .sav file on the SD card (TWiLight Menu++, nds-bootstrap)");
    browse.chevron = true;
    out.push_back(std::move(browse));
}

void Ui::pickCandidate(const Candidate& c) {
    ui::Model& m = app_.model();
    for (const auto& g : m.games()) {
        if (samePlace(g, c.loc)) return openGame(g.id);  // déjà dans la liste : sa page
    }
    if (!app_.cloud() && !m.online()) return message(tr("Add a game"), tr("Connect to the PC first."));
    draft_ = model::NewGame();
    model::setLocation(draft_, c.loc);
    draft_.name = c.name;
    if (c.loc.kind == agent::Location::Kind::Ctr) draft_.titleName = c.name;
    if (app_.cloud()) return addDraft();
    Page p;
    p.kind = Kind::Draft;
    p.title = tr("Add a game");
    p.selected = "pc";
    push(std::move(p));
}

void Ui::addDraft() {
    std::string err;
    const std::string id = app_.model().addGame(draft_, err);
    if (id.empty()) return error(err);
    root(Kind::Games);
    awaited_ = id;
}

void Ui::buildDraft(std::vector<Row>& out) {
    const bool nds = draft_.platform == Platform::Nds;
    page().intro = nds ? tr("Choose the .sav file used on the PC, for example by an emulator. It can be a new file.")
                       : tr("Choose the PC folder where the save data will be stored.");
    out.push_back(info("game", tr("Game"), nds ? ui::ndsName(draft_.sdPath) : draft_.titleName));
    if (!nds) out.push_back(info("media", tr("Type"), ui::mediaText(draft_.platform, draft_.card)));
    out.push_back(action("pc", nds ? tr("Save file on the PC") : tr("PC folder"),
                         draft_.pcDir.empty() ? std::string(tr("Choose…")) : draft_.pcDir, [this] { openPcBrowser(""); }));
    out.push_back(action("name", tr("Name"), draft_.name, [this] { editName("", draft_.name); }));
    Row add = action("ok", tr("Add game"), "", [this] { addDraft(); }, !draft_.pcDir.empty() && app_.model().online());
    add.primary = true;
    out.push_back(std::move(add));
}

// ================================================================= Dossiers

Ui::Page* Ui::startLoading(uint64_t token, const std::string& path) {
    Page* p = findPage(token);
    if (!p) return nullptr;
    p->token = nextToken_++;
    p->path = path;
    p->entries.clear();
    p->error.clear();
    p->loading = true;
    p->selected.clear();
    p->scroll = 0;
    rebuild_ = true;
    return p;
}

void Ui::loaded(uint64_t token, bool ok, const std::string& err, const ui::Rows& rows) {
    Page* p = findPage(token);  // nullptr : page quittée, ou autre dossier ouvert depuis
    if (!p) return;
    p->loading = false;
    p->selected.clear();
    if (ok) p->entries = rows;
    else p->error = err;
    rebuild_ = true;
}

void Ui::openSdBrowser(const std::string& gameId) {
    std::string start = "sdmc:/";
    const GameInfo* g = gameId.empty() ? nullptr : app_.model().find(gameId);
    if (g && !g->sdPath.empty()) {
        start = ui::sdParent(g->sdPath);
    } else {
        const auto folders = app_.host().ndsFolders();
        if (!folders.empty()) start = folders.front();
    }
    Page p;
    p.kind = Kind::SdBrowser;
    p.id = gameId;
    p.title = tr("Save file");
    p.intro = tr("Open the folder of your DS saves, then choose the .sav file of the game.");
    const uint64_t token = p.token = nextToken_++;
    push(std::move(p));
    loadSd(token, start);
}

void Ui::loadSd(uint64_t token, const std::string& path) {
    const Page* p = startLoading(token, path);
    if (!p) return;
    app_.model().listSd(path, [this, next = p->token](bool ok, const std::string& err, ui::Rows rows) {
        std::stable_sort(rows.begin(), rows.end(), [](const proto::Row& a, const proto::Row& b) {
            const bool da = a.size() > 1 && a[1] == "d", db = b.size() > 1 && b[1] == "d";
            if (da != db) return da;
            return !a.empty() && !b.empty() && lower(a[0]) < lower(b[0]);
        });
        loaded(next, ok, err, rows);
    });
}

void Ui::buildSdBrowser(std::vector<Row>& out) {
    const Page& p = page();
    const uint64_t token = p.token;
    const std::string path = p.path, gameId = p.id;
    if (path != "sdmc:/") {
        out.push_back(action("up", tr("Parent folder"), "..", [this, token, path] { loadSd(token, ui::sdParent(path)); }));
    }
    out.push_back(heading(path));
    if (p.loading || !p.error.empty() || p.entries.empty()) {
        out.push_back(note("state", p.loading ? std::string(tr("Loading…")) : !p.error.empty() ? p.error : std::string(tr("(empty folder)"))));
        return;
    }
    for (const auto& row : p.entries) {
        if (row.size() < 3) continue;
        const std::string full = ui::sdJoin(path, row[0]);
        if (row[1] == "d") {
            Row r = action("d:" + row[0], row[0], "", [this, token, full] { loadSd(token, full); });
            r.chevron = true;
            out.push_back(std::move(r));
        } else if (agent::isNdsSaveName(row[0])) {
            Row r = action("f:" + row[0], row[0], humanSize(std::strtoull(row[2].c_str(), nullptr, 10)), [this, gameId, full] {
                pop();
                if (!gameId.empty()) return change(gameId, "sd", {full});
                Candidate c;
                c.loc.kind = agent::Location::Kind::Nds;
                c.loc.path = full;
                c.name = ui::ndsName(full);
                pickCandidate(c);
            });
            r.labelColor = kTeal;
            out.push_back(std::move(r));
        }
    }
}

void Ui::openPcBrowser(const std::string& gameId) {
    if (!app_.model().online()) return message(tr("PC folder"), tr("Connect to the PC first."));
    const GameInfo* g = gameId.empty() ? nullptr : app_.model().find(gameId);
    const Platform platform = g ? g->platform : draft_.platform;
    std::string current = g ? g->pcDir : draft_.pcDir;
    // Nouveau jeu : on part du dossier où est rangé un jeu de la même sorte.
    for (const auto& other : app_.model().games()) {
        if (current.empty() && other.platform == platform) current = other.pcDir;
    }
    Page p;
    p.kind = Kind::PcBrowser;
    p.id = gameId;
    p.title = platform == Platform::Nds ? tr("Save file on the PC") : tr("PC folder");
    p.intro = platform == Platform::Nds
                  ? tr("Choose the .sav file used on the PC, for example by an emulator. It can be a new file.")
                  : tr("Choose the PC folder where the save data will be stored.");
    const uint64_t token = p.token = nextToken_++;
    push(std::move(p));
    loadPc(token, current.empty() ? "" : ui::pcParent(current));
}

void Ui::loadPc(uint64_t token, const std::string& path) {
    const Page* p = startLoading(token, path);
    if (!p) return;
    const GameInfo* g = p->id.empty() ? nullptr : app_.model().find(p->id);
    const bool nds = (g ? g->platform : draft_.platform) == Platform::Nds;
    later([this, path, nds, next = p->token] {
        app_.local().listPcFiles(path, nds ? "saves" : "", [this, next](bool ok, const std::string& err, const ui::Rows& rows) {
            loaded(next, ok, err, rows);
        });
    });
}

void Ui::usePcPath(const std::string& gameId, const std::string& path) {
    pop();  // le navigateur
    if (!gameId.empty()) return change(gameId, "pc", {path});
    draft_.pcDir = path;
    page().selected = "ok";
}

void Ui::buildPcBrowser(std::vector<Row>& out) {
    const Page& p = page();
    const uint64_t token = p.token;
    const std::string path = p.path, gameId = p.id;
    const GameInfo* g = gameId.empty() ? nullptr : app_.model().find(gameId);
    const bool nds = (g ? g->platform : draft_.platform) == Platform::Nds;
    const std::string name = nds ? ui::ndsName(g ? g->sdPath : draft_.sdPath) + ".sav" : g ? g->name : draft_.name;
    const bool inside = !path.empty();
    if (inside && nds) {
        Row r = action("use", trf("Use \"{0}\" in this folder", name), "",
                       [this, gameId, full = ui::pcJoin(path, name)] { usePcPath(gameId, full); }, !p.loading);
        r.primary = true;
        out.push_back(std::move(r));
    } else if (inside) {
        out.push_back(action("use", tr("Choose this folder"), "", [this, gameId, path] { usePcPath(gameId, path); }, !p.loading));
        out.push_back(action("new", tr("New folder here…"), "", [this, gameId, path, name] {
            std::string typed;
            if (app_.host().keyboard(tr("New folder name"), name, typed) && !typed.empty()) usePcPath(gameId, ui::pcJoin(path, typed));
        }, !p.loading));
    }
    Row type = action("type", tr("Type the path…"), "", [this, gameId, path, nds] {
        std::string typed;
        const std::string title = nds ? tr("Save file on the PC") : tr("Folder path on the PC");
        if (app_.host().keyboard(title, path, typed) && !typed.empty()) usePcPath(gameId, typed);
    });
    if (inside) {
        out.push_back(std::move(type));
        out.push_back(action("up", tr("Parent folder"), "..", [this, token, path] { loadPc(token, ui::pcParent(path)); }));
    }
    out.push_back(heading(inside ? path : std::string(tr("Locations"))));
    if (p.loading || !p.error.empty() || p.entries.empty()) {
        out.push_back(note("state", p.loading ? std::string(tr("Loading…")) : !p.error.empty() ? p.error : std::string(tr("(no subfolders)"))));
    }
    for (const auto& row : p.entries) {
        if (row.size() < 3) continue;
        const std::string full = row[1];
        if (row[2] == "save") {
            Row r = action("f:" + row[0], row[0], "", [this, gameId, full] { usePcPath(gameId, full); });
            r.labelColor = kTeal;
            out.push_back(std::move(r));
            continue;
        }
        Row r = action("d:" + full, row[0], "", [this, token, full] { loadPc(token, full); });
        r.chevron = true;
        out.push_back(std::move(r));
    }
    if (!inside) out.push_back(std::move(type));
}

// ================================================================= PC

void Ui::buildPc(std::vector<Row>& out) {
    if (app_.connected()) {
        page().intro = tr("This Switch stays paired and reconnects automatically. To unpair it: on the PC, Settings, \"Paired Switch consoles\".");
        out.push_back(info("pc", "PC", app_.pcName()));
        out.push_back(info("ip", tr("IP address"), app_.pcIp()));
        out.push_back(info("enc", tr("Connection"), tr("encrypted, local network")));
        Row other = action("other", tr("Connect to another PC…"), "", [this] { app_.enterIp(); }, !app_.transferring());
        other.sub = tr("Enter its IP address");
        out.push_back(std::move(other));
        return;
    }
    const remote::KnownPc* pc = app_.knownPc();
    if (app_.connecting()) {
        page().intro = pc ? trf("Connecting to {0}…", remote::link::quoted(pc->name)) : std::string(tr("Connecting to the PC…"));
    } else if (!app_.connectError().empty()) {
        page().intro = app_.connectError();
        const int left = app_.retryIn();
        if (left >= 0) {
            page().intro += "\n" + (left > 0 ? trf("Retrying in {0} s.", left) : std::string(tr("Retrying now."))) + " " +
                            tr("A firewall or VPN can block the local network.");
        }
    } else {
        page().intro = pc ? "" : tr("Open MistyFile on the PC (same network as the Switch), then enter its IP address, shown in the PC app's settings. The PC will display a code to enter here.");
    }
    const bool idle = !app_.connecting();
    if (pc) {
        Row now = action("now", tr("Reconnect now"), "", [this] { app_.reconnect(); }, idle);
        now.sub = pc->name + " · " + pc->ip;
        out.push_back(std::move(now));
    }
    Row ip = action("ip", pc ? tr("Pair another PC…") : tr("Enter the PC's IP address…"), "", [this] { app_.enterIp(); }, idle);
    ip.sub = pc ? tr("Enter its IP address") : tr("It is shown in the PC app's settings");
    out.push_back(std::move(ip));
    Row search = action("search", tr("Search for the PC on the network"), "", [this] { app_.search(); }, idle);
    search.sub = tr("If you don't know its address");
    out.push_back(std::move(search));
    const std::string since = app_.local().offlineSince();
    if (!since.empty()) {
        Row offline = action("offline", tr("View games offline"), "", [this] { root(Kind::Games); });
        offline.sub = trf("Last known state: {0}", i18n::date(since));
        out.push_back(std::move(offline));
    }
    out.push_back(note("safe", tr("Encrypted connection (ChaCha20-Poly1305), local network only.")));
}

// ================================================================= Google

void Ui::buildGoogle(std::vector<Row>& out) {
    using State = GoogleAccount::State;
    remote::DriveModel& drive = app_.drive();
    const GoogleAccount& a = drive.account();
    page().intro.clear();
    if (!drive.hasClient()) {
        page().intro = tr("This copy of MistyFile was built without a Google Cloud identifier, so it cannot use Google Drive. To build it with one, follow docs/GOOGLE_CLOUD.md.");
        out.push_back(note("none", tr("Not signed in")));
        return;
    }
    if (a.state == State::SignedOut) {
        Row r = action("signin", tr("Sign in to Google"), "", [this] { app_.drive().signIn(); });
        r.primary = true;
        out.push_back(std::move(r));
        out.push_back(note("what", tr("MistyFile keeps your save data in a \"MistyFile\" folder of your Google Drive. It only sees the files it created itself, nothing else.")));
        return;
    }
    if (a.state == State::SignedIn) {
        out.push_back(info("as", tr("Signed in as"), a.email.empty() ? std::string(tr("Google account")) : a.email));
        out.push_back(action("signout", tr("Sign out"), "", [this] {
            confirm(tr("Sign out of Google?"),
                    tr("MistyFile will no longer have access to your Google Drive. Your save data stays on Google Drive and on this Switch."),
                    tr("Sign out"), [this] { app_.drive().signOut(); }, true);
        }));
        return;
    }
    out.push_back(action("cancel", tr("Cancel"), "", [this] { app_.drive().cancelSignIn(); }));
    if (a.state != State::Waiting) return;
    const auto left = std::chrono::duration_cast<std::chrono::seconds>(a.expires - std::chrono::steady_clock::now());
    const long long minutes = std::max<long long>(1, (left.count() + 59) / 60);
    out.push_back(note("valid", trn("The code is valid for {0} more minute.", "The code is valid for {0} more minutes.", minutes)));
}

// ================================================================= Plus : copies, réglages, journal

void Ui::buildMore(std::vector<Row>& out) {
    const auto open = [this](Kind kind) {
        Page p;
        p.kind = kind;
        p.title = kind == Kind::Settings ? tr("Settings") : tr("Log");
        push(std::move(p));
    };
    Row backups = action("backups", tr("Backups"), "", [this] { openBackups(); });
    backups.help = tr("Before replacing a save, MistyFile keeps the old one on the SD card (see Settings). Choose a game to restore one, even without the PC.");
    Row settings = action("settings", tr("Settings"), "", [open] { open(Kind::Settings); });
    Row log = action("log", tr("Log"), "", [open] { open(Kind::Log); });
    for (Row* r : {&backups, &settings, &log}) {
        r->chevron = true;
        out.push_back(std::move(*r));
    }
    Row home = action("home", tr("Back to home"), "", [this] { leaveMode(); });
    home.help = app_.cloud() ? tr("Choose how to sync: Google Drive or the local network.")
                             : tr("Going back to the home screen closes the connection to the PC. Your games and settings stay as they are.");
    out.push_back(std::move(home));
    out.push_back(info("version", tr("Version"), app_.version()));
}

void Ui::apply(const model::Settings& next) {
    std::string err;
    if (!app_.model().setSettings(next, err)) error(err);
    rebuild_ = true;
}

void Ui::chooseOption(const std::string& title, std::vector<std::pair<std::string, std::string>> options, int current,
                      std::function<void(int)> onPick) {
    Page p;
    p.kind = Kind::Options;
    p.title = title;
    p.options = std::move(options);
    p.current = current;
    p.onPick = std::move(onPick);
    p.selected = "o:" + std::to_string(std::max(0, current));
    push(std::move(p));
}

void Ui::chooseKeep(const std::string& title, const std::vector<int>& values, int current,
                    const std::string& defaultText, std::function<void(int)> onPick) {
    std::vector<std::pair<std::string, std::string>> options;
    int at = -1;
    for (size_t i = 0; i < values.size(); ++i) {
        options.push_back(values[i] < 0 ? std::make_pair(std::string(tr("Default")), defaultText) : ui::backupsOption(values[i]));
        if (values[i] == current) at = static_cast<int>(i);
    }
    chooseOption(title, std::move(options), at,
                 [values, onPick = std::move(onPick)](int i) { onPick(values[static_cast<size_t>(i)]); });
}

void Ui::buildOptions(std::vector<Row>& out) {
    const Page& p = page();
    for (size_t i = 0; i < p.options.size(); ++i) {
        Row r = action("o:" + std::to_string(i), p.options[i].first, "", [this, i] {
            const auto pick = page().onPick;
            pop();
            if (pick) pick(static_cast<int>(i));
        });
        r.sub = p.options[i].second;
        r.check = true;
        r.checked = static_cast<int>(i) == p.current;
        out.push_back(std::move(r));
    }
}

void Ui::buildSettings(std::vector<Row>& out) {
    ui::Model& m = app_.model();
    const model::Settings s = m.settings();
    const bool cloud = app_.cloud();
    const bool online = cloud || m.online();  // mode local : réglages du PC
    out.push_back(heading(tr("General")));
    // « Langue (Language) » : retrouvable même dans une langue qu'on ne lit pas.
    std::string label = tr("Language");
    if (std::string(i18n::language()) != "en") label += " (Language)";
    const int now = std::max(0, i18n::languageIndex(i18n::language()));
    out.push_back(action("lang", label, i18n::languageAt(static_cast<size_t>(now)).name, [this, label, now] {
        std::vector<std::pair<std::string, std::string>> options;
        for (size_t i = 0; i < i18n::languageCount(); ++i) options.push_back({i18n::languageAt(i).name, ""});
        chooseOption(label, std::move(options), now, [this](int i) {
            app_.setLanguage(i18n::languageAt(static_cast<size_t>(i)).code);
            // Pages refaites : leurs titres sont dans la nouvelle langue.
            root(Kind::More);
            tabs_.clear();
            Page p;
            p.kind = Kind::Settings;
            p.title = tr("Settings");
            p.selected = "lang";
            push(std::move(p));
        });
    }));
    out.push_back(heading(tr("Synchronization")));
    out.push_back(action("confirm", tr("Ask before replacing a save"), yesNo(s.confirmOverwrite), [this, s] {
        model::Settings next = s;
        next.confirmOverwrite = !next.confirmOverwrite;
        apply(next);
    }, online));
    out.push_back(action("auto", cloud ? tr("Check games when Google Drive mode opens") : tr("Check games when the Switch connects"),
                         yesNo(s.autoCheck), [this, s] {
        model::Settings next = s;
        next.autoCheck = !next.autoCheck;
        apply(next);
    }, online));
    out.push_back(heading(tr("Backups")));
    static const std::vector<int> kHere = {0, 1, 3, 5, 10, 20}, kPc = {0, 3, 5, 10, 20, 50}, kDrive = {0, 1, 3, 5, 10, 20, 50};
    const std::string here = tr("Backups on this Switch (SD card)");
    out.push_back(action("keep", here, ui::backupsLabel(app_.backupsToKeep()), [this, here] {
        chooseKeep(here, kHere, app_.backupsToKeep(), "", [this](int n) { app_.setBackupsToKeep(n); });
    }));
    if (cloud) {
        const int n = s.driveBackups;  // -1 : Drive pas encore lu
        Row r = action("drivekeep", tr("Backups on Google Drive"), n < 0 ? std::string("-") : ui::backupsLabel(n), [this, n] {
            chooseKeep(tr("Backups on Google Drive"), kDrive, n, "", [this](int v) {
                model::Settings next = app_.model().settings();
                next.driveBackups = v;
                apply(next);
            });
        }, n >= 0 && m.online());
        r.sub = tr("The same on all your devices");
        out.push_back(std::move(r));
        return;
    }
    out.push_back(action("pckeep", tr("Backups to keep (PC)"), ui::backupsLabel(s.backupsToKeep), [this, n = s.backupsToKeep] {
        chooseKeep(tr("Backups to keep (PC)"), kPc, n, "", [this](int v) {
            model::Settings next = app_.model().settings();
            next.backupsToKeep = v;
            apply(next);
        });
    }, online));
}

void Ui::buildLog(std::vector<Row>& out) {
    const auto& lines = app_.journal();
    if (lines.empty()) out.push_back(note("none", tr("Nothing yet.")));
    size_t n = 0;
    for (auto it = lines.rbegin(); it != lines.rend(); ++it) out.push_back(note("l" + std::to_string(n++), *it));
}

void Ui::openBackups() {
    Page p;
    p.kind = Kind::Backups;
    p.title = tr("Backups");
    p.intro = tr("Before replacing a save, MistyFile keeps the old one on the SD card (see Settings). Choose a game to restore one, even without the PC.");
    backups_ = app_.host().listBackups();
    push(std::move(p));
}

void Ui::buildBackups(std::vector<Row>& out) {
    if (backups_.empty()) out.push_back(note("none", tr("No backups yet.")));
    for (size_t i = 0; i < backups_.size(); ++i) {
        const auto& set = backups_[i];
        Row r = action("b:" + set.id, set.label, trn("{0} backup", "{0} backups", set.copies.size()), [this, i] {
            Page p;
            p.kind = Kind::BackupCopies;
            p.title = backups_[i].label;
            p.intro = tr("Choose the backup to restore. The current save data is kept as a backup first, so it is not lost.");
            p.set = static_cast<int>(i);
            push(std::move(p));
        });
        if (!set.copies.empty()) r.sub = trf("Latest: {0}", prettyDate(set.copies.front()));
        if (set.loc.kind == agent::Location::Kind::Ctr) r.sub = std::string(set.loc.card ? tr("Cartridge") : tr("Digital")) + " · " + r.sub;
        r.icon = "c:" + set.loc.key();
        iconOf_[r.icon] = set.loc;
        out.push_back(std::move(r));
    }
}

void Ui::buildBackupCopies(std::vector<Row>& out) {
    const int at = page().set;
    if (at < 0 || at >= static_cast<int>(backups_.size())) return;
    const auto& set = backups_[static_cast<size_t>(at)];
    for (size_t i = 0; i < set.copies.size(); ++i) {
        const std::string copy = set.copies[i];
        out.push_back(action("c:" + copy, prettyDate(copy), i == 0 ? tr("most recent") : "", [this, at, copy] {
            confirm(tr("Restore this backup?"),
                    trf("\"{0}\": the current save data will be replaced by the backup from {1}. It is kept as a backup first.",
                        backups_[static_cast<size_t>(at)].label, prettyDate(copy)),
                    tr("Restore this backup"), [this, at, copy] { restore(at, copy); }, true);
        }));
    }
}

void Ui::restore(int at, const std::string& copy) {
    if (at < 0 || at >= static_cast<int>(backups_.size())) return;
    const Host::BackupSet set = backups_[static_cast<size_t>(at)];
    std::string text, err;
    if (app_.restoreBackup(set, copy, text, err)) {
        app_.log(trf("Backup from {0} restored: {1}", prettyDate(copy), set.label));
        message(tr("Backup restored"), text.empty() ? std::string(tr("The backup was restored.")) : text);
    } else {
        app_.log(trf("Restore failed: {0}", err));
        message(tr("Restore failed"), err);
    }
    pop();  // la liste des copies a changé : la save remplacée y est maintenant
    backups_ = app_.host().listBackups();
}

}  // namespace sb::compact
