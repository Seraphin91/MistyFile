#include "cloud_model.hpp"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <set>
#include <sstream>

#include "crypto.hpp"
#include "fs_tree.hpp"
#include "http_win.hpp"
#include "i18n.hpp"
#include "icons.hpp"
#include "pairings.hpp"
#include "pc_util.hpp"
#include "png.hpp"
#include "zip.hpp"

namespace sb::pc {

using model::SyncMode;
using model::Verdict;
using AccountState = GoogleAccount::State;

struct CloudModel::Outcome {
    bool ok = false;
    std::string message;
    bool pcKnown = false;
    LocalInfo pc;
    std::string pcError;
    std::string hash;  // nouvelle référence ("" : inchangée)
    std::string from;  // "pc", "drive", ou "" (les deux étaient déjà identiques)
};

namespace {

constexpr uint64_t kMaxZip = 8ull * 1024 * 1024 * 1024;
constexpr size_t kMaxListFile = 4u * 1024 * 1024;  // drive_games.json (500 jeux : bien moins)

void removeQuietly(const fs::path& path) {
    std::error_code ec;
    fs::remove_all(path, ec);
}

// Fichier de passage, supprimé en sortant de la fonction.
struct TempFile {
    fs::path path;
    ~TempFile() {
        std::error_code ec;
        fs::remove(path, ec);
    }
};

void wipe(std::string& secret) {
    if (!secret.empty()) crypto::wipe(&secret[0], secret.size());
    secret.clear();
}

// Fichier remplacé d'un coup (fichier temporaire puis renommage) : jamais à moitié écrit.
bool writeFile(const fs::path& file, const std::string& text, std::string& err) {
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    fs::path tmp = file;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f << text;
        f.close();
        if (!f) {
            err = trf("Unable to write: {0}", pathToUtf8(tmp));
            return false;
        }
    }
    fs::rename(tmp, file, ec);
    if (ec) {
        fs::remove(tmp, ec);
        err = trf("Unable to write: {0}", pathToUtf8(file));
        return false;
    }
    return true;
}

// Petit fichier texte ("" s'il manque ou s'il est trop gros).
std::string readSmallFile(const fs::path& file, size_t maxBytes) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return "";
    std::string text;
    char buf[8192];
    while (in.read(buf, sizeof(buf)) || in.gcount() > 0) {
        text.append(buf, static_cast<size_t>(in.gcount()));
        if (text.size() > maxBytes) return "";
    }
    return text;
}

// ---------------------------------------------------------------- Images

std::string hex8(uint32_t v) {
    char buf[9];
    std::snprintf(buf, sizeof(buf), "%08x", v);
    return buf;
}

bool isHexText(const std::string& text) {
    return !text.empty() && std::all_of(text.begin(), text.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}

// Image reçue du Drive : "<clé>-<version>.png". false : autre fichier.
bool parseIconFile(const fs::path& file, std::string& key, uint32_t& version) {
    const std::string name = pathToUtf8(file.filename());
    constexpr size_t kTail = 1 + 8 + 4;  // "-<version>.png"
    if (name.size() < 64 + kTail) return false;
    const size_t dash = name.size() - kTail;
    if (name[dash] != '-' || name.compare(dash + 9, 4, ".png") != 0) return false;
    key = name.substr(0, dash);
    const std::string v = name.substr(dash + 1, 8);
    if (!cloud::validKey(key) || !isHexText(v)) return false;
    version = static_cast<uint32_t>(std::stoul(v, nullptr, 16));
    return version != 0;
}

// Fichier PNG -> image affichable (256 x 256 au plus).
bool iconFromPng(const std::string& file, uint32_t version, ui::IconImage& out) {
    ui::IconImage image;
    if (!png::decode(file, 1024, image.width, image.height, image.rgba)) return false;
    png::shrink(image.width, image.height, image.rgba, kIconSize);
    image.version = version;
    out = std::move(image);
    return true;
}

// ---------------------------------------------------------------- Compte Google (google.ini)

struct StoredAccount {
    std::string email;
    std::string refresh;
};

bool loadAccount(const fs::path& file, StoredAccount& out) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return false;
    StoredAccount a;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t eq = line.find('=');
        if (line.empty() || line[0] == ';' || eq == std::string::npos) continue;
        const std::string key = line.substr(0, eq);
        const std::string value = line.substr(eq + 1);
        if (key == "email") {
            a.email = value.substr(0, 200);
        } else if (key == "refresh") {
            // "dpapi:<hex>" : chiffré pour la session Windows (seule forme acceptée sous Windows).
            const size_t colon = value.find(':');
            if (colon == std::string::npos) continue;
            const std::string hex = value.substr(colon + 1);
            if (hex.empty() || hex.size() % 2 != 0 || hex.size() > 65536) continue;
            std::string sealed(hex.size() / 2, '\0');
            if (!crypto::fromHex(hex, reinterpret_cast<uint8_t*>(&sealed[0]), sealed.size())) continue;
            std::string plain;
#ifdef _WIN32
            const bool ok = value.compare(0, colon, "dpapi") == 0 && unprotectSecret(sealed, plain);
#else
            const bool ok = unprotectSecret(sealed, plain);
#endif
            if (ok) a.refresh = plain;
            wipe(plain);
        }
    }
    if (a.refresh.empty()) return false;
    out = std::move(a);
    return true;
}

bool saveAccount(const fs::path& file, const StoredAccount& a, std::string& err) {
    std::string sealed;
    if (!protectSecret(a.refresh, sealed)) {
        err = tr("Unable to encrypt the key (DPAPI)");
        return false;
    }
#ifdef _WIN32
    const char* scheme = "dpapi";
#else
    const char* scheme = "plain";
#endif
    std::string email = a.email;
    std::replace(email.begin(), email.end(), '\n', ' ');
    std::replace(email.begin(), email.end(), '\r', ' ');
    std::ostringstream out;
    out << "; Compte Google de MistyFile (mode Google Drive). La clé est chiffrée pour cette session\n"
           "; Windows : elle ne sert à rien sur un autre ordinateur. Supprimer ce fichier déconnecte le compte.\n"
        << "email=" << email << "\nrefresh=" << scheme << ":"
        << crypto::toHex(reinterpret_cast<const uint8_t*>(sealed.data()), sealed.size()) << "\n";
    return writeFile(file, out.str(), err);
}

}  // namespace

// ================================================================= Démarrage / arrêt

CloudModel::~CloudModel() { stop(); }

bool CloudModel::start(const CloudOptions& options, std::string& err) {
    (void)err;
    const fs::path dataDir = options.dataDir.empty() ? controller_.dataDir() : options.dataDir;
    accountFile_ = dataDir / "google.ini";
    listFile_ = dataDir / cloud::kListFile;
    std::error_code ec;
    // Liste de ce mode. Illisible : mise de côté (jamais écrasée), on repart d'une liste vide.
    const bool listExists = fs::exists(listFile_, ec);
    const std::string listText = readSmallFile(listFile_, kMaxListFile);
    if (!cloud::listFromJson(listText, list_) || (listExists && listText.empty())) {
        list_ = cloud::GameList();
        fs::path damaged = listFile_;
        damaged += ".damaged";
        fs::remove(damaged, ec);
        fs::rename(listFile_, damaged, ec);
        controller_.addLog("Google Drive · " + trf("Game list unreadable, set aside: {0}", pathToUtf8(damaged)));
    }
    tempDir_ = options.tempDir;
    if (tempDir_.empty()) {
        tempDir_ = fs::temp_directory_path(ec) / "MistyFile";
        if (ec) tempDir_ = dataDir / "temp";
    }
    fs::create_directories(tempDir_, ec);
    // Fichiers de passage d'une session interrompue (seulement les nôtres).
    for (const auto& item : fs::directory_iterator(tempDir_, ec)) {
        const std::string name = pathToUtf8(item.path().filename());
        if (name.rfind("mistyfile-", 0) == 0 && item.path().extension() == ".zip") {
            std::error_code ignored;
            fs::remove(item.path(), ignored);
        }
    }

    // Images reçues du Drive : une par jeu (une plus ancienne restée après une coupure part).
    iconDir_ = dataDir / "drive_icons";
    for (const auto& item : fs::directory_iterator(iconDir_, ec)) {
        std::string key;
        uint32_t version = 0;
        if (!parseIconFile(item.path(), key, version)) continue;
        DriveIcon& d = driveIcons_[key];
        if (!d.file.empty()) {
            std::error_code ignored;
            fs::remove(d.file, ignored);
        }
        d.version = version;
        d.file = item.path();
    }

    client_ = options.client.valid() ? options.client : google::builtinClient();
    wake_ = options.wake;
    http_ = options.http ? options.http : std::make_shared<WinHttpClient>("MistyFile");
    drive_ = std::make_unique<google::Drive>(*http_, client_, "");
    store_ = std::make_unique<cloud::Store>(*drive_, std::vector<Console>(std::begin(kConsoles), std::end(kConsoles)));

    StoredAccount stored;
    if (client_.valid() && loadAccount(accountFile_, stored)) {
        drive_->setRefreshToken(stored.refresh);
        wipe(stored.refresh);
        account_.state = AccountState::SignedIn;
        account_.email = stored.email;
    }
    stopping_ = false;
    thread_ = std::thread([this] { run(); });
    started_ = true;
    rebuild();
    return true;
}

void CloudModel::stop() {
    if (!started_) return;
    started_ = false;
    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        stopping_ = true;
        queue_.clear();
        drive_->cancel();
    }
    signInGen_++;
    queueCv_.notify_all();
    if (thread_.joinable()) thread_.join();
    std::lock_guard<std::mutex> lock(uiMutex_);
    uiTasks_.clear();
}

// ================================================================= Thread de l'interface

void CloudModel::post(std::function<void()> fn) {
    {
        std::lock_guard<std::mutex> lock(uiMutex_);
        uiTasks_.push_back(std::move(fn));
    }
    if (wake_) wake_();
}

void CloudModel::tick() {
    const i18n::ConsoleScope scope(consoleName(console_));
    std::vector<std::function<void()>> tasks;
    {
        std::lock_guard<std::mutex> lock(uiMutex_);
        tasks.swap(uiTasks_);
    }
    for (auto& task : tasks) task();

    model::Status next = status_;
    next.switchConnected = online();
    next.switchName = account_.email;
    next.switchIp.clear();
    next.pcName = controller_.settings().pcName;
    next.pcIps = controller_.status().pcIps;
    {
        std::lock_guard<std::mutex> lock(progressMutex_);
        next.activity = activity_;
        next.done = done_;
        next.total = total_;
    }
    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        next.busy = busy_ && !signingIn_;
        next.queued = static_cast<uint32_t>(queue_.size());
    }
    if (next.switchConnected != status_.switchConnected || next.switchName != status_.switchName ||
        next.pcName != status_.pcName || next.pcIps != status_.pcIps || next.activity != status_.activity ||
        next.done != status_.done || next.total != status_.total || next.busy != status_.busy ||
        next.queued != status_.queued) {
        status_ = next;
        dirty_ = true;
    }
    // Jeux ou réglages changés par le contrôleur (mode local, app Switch...).
    const uint64_t revision = controller_.status().revision;
    if (revision != seenRevision_) {
        seenRevision_ = revision;
        dirty_ = true;
    }
    if (dirty_) rebuild();
}

bool CloudModel::active() const {
    // L'attente de l'accord sur la page de Google (jusqu'à 30 min) n'anime rien : la réponse
    // arrive par message, la fenêtre peut économiser le processeur pendant ce temps.
    if (account_.state == AccountState::Starting) return true;
    std::lock_guard<std::mutex> lock(queueMutex_);
    return (busy_ && !signingIn_) || !queue_.empty();
}

void CloudModel::setConsole(Console console) {
    if (console_ == console) return;
    console_ = console;
    dirty_ = true;
    if (started_) rebuild();  // la liste de l'autre partie ne s'affiche pas, même une image
}

void CloudModel::activate() {
    if (online() && list_.optionsFor(console_).autoCheck) checkAll();
}

void CloudModel::saveList() {
    std::string err;
    if (!writeFile(listFile_, cloud::listToJson(list_), err)) controller_.addLog("Google Drive · " + err);
}

model::Settings CloudModel::mergedSettings() const {
    model::Settings s = controller_.settings();
    s.confirmOverwrite = list_.optionsFor(console_).confirmOverwrite;
    s.autoCheck = list_.optionsFor(console_).autoCheck;
    s.driveBackups = snap_ ? snap_->keepFor("") : -1;
    return s;
}

std::string CloudModel::driveOnlyKey(const std::string& id) const {
    for (const auto& [key, driveId] : driveIds_) {
        if (driveId == id) return key;
    }
    return "";
}

// Identifiant libre : ni dans la liste, ni déjà montré pour un jeu seulement sur le Drive.
std::string CloudModel::newId() const {
    return cloud::newListId(list_, [this](const std::string& id) { return !driveOnlyKey(id).empty(); });
}

fs::path CloudModel::backupRoot() const { return controller_.backupRoot() / "Google Drive"; }

fs::path CloudModel::backupDirFor(const cloud::ListGame& game) const {
    // Un dossier par jeu, "<nom>_<id>" à la création : retrouvé même après un renommage.
    const fs::path root = backupRoot();
    std::error_code ec;
    const std::string suffix = "_" + game.id;
    for (const auto& item : fs::directory_iterator(root, ec)) {
        const std::string name = pathToUtf8(item.path().filename());
        if (name.size() > suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0) {
            return item.path();
        }
    }
    std::string name = sanitizeName(game.name);
    if (name.empty()) name = "game";
    return root / pathFromUtf8(name + suffix);
}

CloudModel::GameTask CloudModel::taskFor(const cloud::ListGame& game) const {
    GameTask t;
    t.id = game.id;
    t.name = game.name;
    t.pcDir = game.pcDir;
    t.key = cloud::gameKey(game.loc);
    t.reference = game.hash;
    t.keep = game.backupsKeep >= 0 ? game.backupsKeep : controller_.settings().backupsToKeep;
    t.backupDir = backupDirFor(game);
    t.meta.name = game.name;
    t.meta.loc = game.loc;
    t.meta.titleName = game.titleName;
    t.meta.userName = game.userName;
    t.iconRef = game.icon;
    return t;
}

void CloudModel::queue(Job job) {
    if (!started_) return;
    if (job.kind == Job::Kind::Check || job.kind == Job::Kind::Sync) prepareIcons(job);
    for (const auto& t : job.games) {
        GameState& st = states_[t.id];
        st.pending++;
        if (job.kind == Job::Kind::Sync) st.lastMessage.clear();
    }
    if ((job.kind == Job::Kind::Trash || job.kind == Job::Kind::Keep) && !job.id.empty()) states_[job.id].pending++;
    if (job.kind == Job::Kind::Sync || job.kind == Job::Kind::Trash) transfers_++;
    job.device = controller_.settings().pcName;
    job.console = console_;
    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        queue_.push_back(std::move(job));
    }
    queueCv_.notify_one();
    dirty_ = true;
}

// Abandonne les travaux en attente et interrompt celui en cours (rien n'est laissé à moitié).
void CloudModel::cancelQueued() {
    std::deque<Job> dropped;
    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        dropped.swap(queue_);
        if (busy_) drive_->cancel();
    }
    for (const auto& job : dropped) {
        for (const auto& t : job.games) finishGame(t.id, false, "");
        if ((job.kind == Job::Kind::Trash || job.kind == Job::Kind::Keep) && !job.id.empty()) finishGame(job.id, false, "");
        if (job.kind == Job::Kind::Sync || job.kind == Job::Kind::Trash) transfers_--;
    }
}

void CloudModel::finishGame(const std::string& id, bool ok, const std::string& message) {
    auto it = states_.find(id);
    if (it == states_.end()) return;
    if (it->second.pending > 0) it->second.pending--;
    if (!message.empty()) {
        it->second.lastMessage = message;
        it->second.lastOk = ok;
    }
    dirty_ = true;
}

void CloudModel::applyScan(bool ok, std::shared_ptr<const cloud::Snapshot> snap, const std::string& err) {
    if (!online()) return;  // déconnecté entre-temps
    if (ok) {
        snap_ = std::move(snap);
        scanError_.clear();
    } else if (!err.empty()) {
        snap_.reset();
        scanError_ = err;
    }
    dirty_ = true;
}

// Nombre d'anciennes versions sur le Drive (key "" : réglage général) : affiché tout de suite,
// enregistré sur le Drive par le thread du Drive, puis la liste relue montre ce qui l'a été.
void CloudModel::queueKeep(const std::string& key, const std::string& id, int keep) {
    if (!snap_) return;
    auto shown = std::make_shared<cloud::Snapshot>(*snap_);
    if (key.empty()) {
        shown->keep = keep;
    } else if (auto it = shown->games.find(key); it != shown->games.end()) {
        it->second.keep = keep;
    }
    snap_ = std::move(shown);
    Job job;
    job.kind = Job::Kind::Keep;
    job.key = key;
    job.id = id;
    job.keep = keep;
    queue(std::move(job));
}

void CloudModel::recordDrive(const std::string& id, const std::string& hash, const std::string& from) {
    cloud::ListGame* g = list_.find(id);
    if (!g || !cloud::recordCopy(*g, hash, from)) return;
    saveList();
    dirty_ = true;
}

void CloudModel::applyOutcome(const GameTask& task, const Outcome& out) {
    GameState& st = states_[task.id];
    if (out.pcKnown || !out.pcError.empty()) {
        st.pcKnown = out.pcKnown;
        st.pc = out.pc;
        st.pcError = out.pcError;
    }
    if (!out.hash.empty()) recordDrive(task.id, out.hash, out.from);
    if (!out.message.empty()) controller_.addLog("Google Drive · " + task.name + " : " + out.message);
    finishGame(task.id, out.ok, out.message);
}

// Identiques sur le PC et sur le Drive : c'est la nouvelle référence.
void CloudModel::refreshReferences() {
    if (!snap_) return;
    std::vector<std::pair<std::string, std::string>> changes;
    for (const auto& g : list_.games) {
        auto st = states_.find(g.id);
        if (st == states_.end() || !st->second.pcKnown || !st->second.pc.exists) continue;
        const cloud::RemoteGame* r = snap_->find(cloud::gameKey(g.loc));
        if (r && r->hasSave && r->save.hash == st->second.pc.hashHex && g.hash != r->save.hash) {
            changes.emplace_back(g.id, r->save.hash);
        }
    }
    for (const auto& [id, hash] : changes) recordDrive(id, hash, "");
}

void CloudModel::lostAccount(const std::string& why) {
    if (account_.state != AccountState::SignedIn) return;
    std::error_code ec;
    fs::remove(accountFile_, ec);
    account_ = GoogleAccount();
    account_.error = why;
    snap_.reset();
    scanError_.clear();
    controller_.addLog("Google Drive · " + why);
    dirty_ = true;
}

void CloudModel::rebuild() {
    dirty_ = false;
    settings_ = mergedSettings();
    const bool driveKnown = snap_ != nullptr;

    // Images : celle du jeu du mode local au même emplacement, s'il y en a un (lecture seule).
    struct LocalGame {
        const Controller* from;
        const GameConfig* game;
    };
    std::map<std::string, LocalGame> localByKey;
    const auto addLocals = [&](const Controller& c) {
        for (const auto& l : c.config().games) {
            if (l.switchConfigured()) localByKey.emplace(cloud::gameKey(l.loc), LocalGame{&c, &l});
        }
    };
    addLocals(controller_);
    for (const Controller* c : locals_) addLocals(*c);
    iconIds_.clear();
    driveIconIds_.clear();
    // L'image du Drive (faite par la Switch, ou mise par un appareil), gardée ici ; sinon celle du
    // jeu au même emplacement en mode local.
    const auto lendIcon = [&](const std::string& key, model::GameInfo& info) {
        auto drive = driveIcons_.find(key);
        if (drive != driveIcons_.end()) {
            driveIconIds_[info.id] = key;
            info.iconVersion = drive->second.version;
            return;
        }
        auto local = localByKey.find(key);
        if (local == localByKey.end()) return;
        const GameConfig& game = *local->second.game;
        const ui::IconImage* image = local->second.from->findIcon(game.id);
        if (!image || image->version == 0) return;
        iconIds_[info.id] = {local->second.from, game.id};
        info.iconVersion = image->version;
        info.iconSource = game.iconSource;
    };

    games_.clear();
    std::set<std::string> listKeys;
    for (const auto& g : list_.games) {
        const std::string key = cloud::gameKey(g.loc);
        listKeys.insert(key);
        if (!shown(g)) continue;
        const cloud::RemoteGame* r = driveKnown ? snap_->find(key) : nullptr;
        const bool driveHas = r && r->hasSave;
        const GameState& st = states_[g.id];
        model::GameInfo info;
        info.id = g.id;
        info.name = g.name;
        model::setLocation(info, g.loc);
        info.titleName = g.titleName;
        info.userName = g.userName;
        info.pcDir = g.pcDir;
        info.pending = st.pending;
        info.lastMessage = st.lastMessage;
        info.lastOk = st.lastOk;
        info.swKnown = driveKnown;
        info.swExists = driveHas;
        if (driveHas) {
            info.swFiles = r->save.files;
            info.swBytes = r->save.bytes;
            info.swHash = r->save.hash;
        }
        info.pcKnown = st.pcKnown;
        info.pcExists = st.pc.exists;
        info.pcFiles = st.pc.files;
        info.pcBytes = st.pc.bytes;
        info.pcHash = st.pc.hashHex;
        info.lastHash = g.hash;
        info.lastSync = g.sync;
        info.lastFrom = g.from;
        info.backupsKeep = g.backupsKeep;
        info.driveKeep = r ? r->keep : -1;
        lendIcon(key, info);
        if (g.pcDir.empty()) {
            info.verdict = Verdict::NotConfigured;
        } else if (!st.pcError.empty()) {
            info.verdict = Verdict::Error;
            info.errorText = trf("PC: {0}", st.pcError);
        } else if (!scanError_.empty()) {
            info.verdict = Verdict::Error;
            info.errorText = trf("Google Drive: {0}", scanError_);
        } else if (!st.pcKnown || !driveKnown) {
            info.verdict = Verdict::Unknown;
        } else {
            info.verdict = cloud::verdict(st.pc.exists, st.pc.hashHex, driveHas, driveHas ? r->save.hash : "", g.hash);
        }
        games_.push_back(std::move(info));
    }

    // Jeux seulement sur le Drive (envoyés par un autre appareil) : à ajouter à ce PC.
    if (driveKnown) {
        std::vector<model::GameInfo> extra;
        for (const auto& [key, r] : snap_->games) {
            if (listKeys.count(key) || !r.hasSave || consoleOf(cloud::platformOfKey(key)) != console_) continue;
            auto known = driveIds_.find(key);
            if (known == driveIds_.end()) {
                const std::string id = newId();
                if (id.empty()) continue;  // pas de hasard du système : montré à la vérification suivante
                known = driveIds_.emplace(key, id).first;
            }
            const std::string& id = known->second;
            const GameState& st = states_[id];
            model::GameInfo info;
            info.driveOnly = true;
            info.id = id;
            info.name = r.hasMeta && !r.meta.name.empty() ? r.meta.name : r.folderName;
            if (info.name.empty()) info.name = tr("Unknown game");
            if (r.hasMeta) {
                model::setLocation(info, r.meta.loc);
                info.titleName = r.meta.titleName;
                info.userName = r.meta.userName;
                info.verdict = Verdict::NotConfigured;
            } else {
                info.verdict = Verdict::Error;
                info.errorText = tr("This game's description on Google Drive is damaged: it cannot be added to this PC.");
            }
            info.pending = st.pending;
            info.lastMessage = st.lastMessage;
            info.lastOk = st.lastOk;
            info.swKnown = true;
            info.swExists = true;
            info.swFiles = r.save.files;
            info.swBytes = r.save.bytes;
            info.swHash = r.save.hash;
            info.driveKeep = r.keep;
            lendIcon(key, info);
            extra.push_back(std::move(info));
        }
        std::sort(extra.begin(), extra.end(),
                  [](const model::GameInfo& a, const model::GameInfo& b) { return a.name < b.name; });
        for (auto& info : extra) games_.push_back(std::move(info));
    }
    status_.revision++;
}

// ---------------------------------------------------------------- Actions (ui::Model)

void CloudModel::check(const std::string& id) {
    const cloud::ListGame* g = list_.find(id);
    if (!g || g->pcDir.empty() || !online()) return;
    Job job;
    job.kind = Job::Kind::Check;
    job.games.push_back(taskFor(*g));
    queue(std::move(job));
}

void CloudModel::checkAll() {
    if (!online()) return;
    Job job;
    job.kind = Job::Kind::Check;
    for (const auto& g : list_.games) {
        if (shown(g) && !g.pcDir.empty()) job.games.push_back(taskFor(g));
    }
    queue(std::move(job));  // même sans jeu : la liste du Drive montre ceux des autres appareils
}

void CloudModel::sync(const std::string& id, SyncMode mode) {
    const cloud::ListGame* g = list_.find(id);
    if (!g || g->pcDir.empty() || !online()) return;
    Job job;
    job.kind = Job::Kind::Sync;
    job.mode = mode;
    job.games.push_back(taskFor(*g));
    queue(std::move(job));
}

void CloudModel::syncAll(SyncMode mode) {
    if (!online()) return;
    Job job;
    job.kind = Job::Kind::Sync;
    job.mode = mode;
    for (const auto& g : list_.games) {
        if (shown(g) && !g.pcDir.empty()) job.games.push_back(taskFor(g));
    }
    if (job.games.empty()) {
        controller_.addLog(tr("No game is fully set up."));
        return;
    }
    queue(std::move(job));
}

std::string CloudModel::addGame(const model::NewGame& ng, std::string& err) {
    cloud::ListGame g;
    if (!cloud::makeGame(list_, ng, g, err)) return "";
    PcPlace checked;
    if (!checkPcPlace(g.pcDir, g.loc, checked, err)) return "";
    // Le même jeu était déjà sur le Drive (autre appareil) : il garde son identifiant (sa place à l'écran).
    auto known = driveIds_.find(cloud::gameKey(g.loc));
    if (known != driveIds_.end()) {
        g.id = known->second;
        driveIds_.erase(known);
    } else {
        g.id = newId();
        if (g.id.empty()) {
            err = tr("System random generator unavailable");
            return "";
        }
    }
    const std::string id = g.id;
    controller_.addLog("Google Drive · " + trf("Game added: {0}", g.name));
    states_.erase(id);
    list_.games.push_back(std::move(g));
    saveList();
    dirty_ = true;
    check(id);
    return id;
}

bool CloudModel::updateGame(const std::string& id, const std::string& key, const std::vector<std::string>& values,
                            std::string& err) {
    cloud::ListGame* g = list_.find(id);
    if (key == "drive-backups") {  // réglage enregistré sur le Drive : jeu de la liste ou seulement sur le Drive
        const std::string driveKey = g ? cloud::gameKey(g->loc) : driveOnlyKey(id);
        const cloud::RemoteGame* r = snap_ && !driveKey.empty() ? snap_->find(driveKey) : nullptr;
        int n = -1;
        if (!online() || !r || r->folderId.empty() || values.size() != 1 || !cloud::backupsValue(values[0], n)) {
            err = tr("Unable to apply the change");
            return false;
        }
        if (n != r->keep) queueKeep(driveKey, id, n);
        return true;
    }
    if (!g) {
        // Jeu trouvé sur le Drive : choisir son dossier du PC l'ajoute à cette liste (même identifiant).
        const std::string driveKey = driveOnlyKey(id);
        if (driveKey.empty()) {
            err = tr("Game not found");
            return false;
        }
        if (key != "pc" || values.size() != 1) {
            err = cloud::platformOfKey(driveKey) == Platform::Nds ? tr("Choose the save file of this game on the PC first")
                                               : tr("Choose the PC folder of this game first");
            return false;
        }
        const cloud::RemoteGame* r = snap_ ? snap_->find(driveKey) : nullptr;
        if (!r || !r->hasMeta) {
            err = tr("This game's description on Google Drive is damaged: it cannot be added to this PC.");
            return false;
        }
        model::NewGame ng;
        model::setLocation(ng, r->meta.loc);
        ng.name = r->meta.name;
        ng.titleName = r->meta.titleName;
        ng.userName = r->meta.userName;
        ng.pcDir = values[0];
        return !addGame(ng, err).empty();
    }
    if (key == "remove-drive" && values.empty()) {
        // Retiré de la liste, puis ses saves et son image mises dans la corbeille du Drive : il
        // reste affiché (même identifiant) comme jeu seulement sur le Drive jusqu'à la fin.
        const std::string driveKey = cloud::gameKey(g->loc);
        if (!online() || states_[id].pending > 0) {
            err = tr("Unable to apply the change");
            return false;
        }
        const bool onDrive = snap_ && snap_->find(driveKey);
        removeGame(id);
        if (onDrive) {
            driveIds_[driveKey] = id;
            Job job;
            job.kind = Job::Kind::Trash;
            job.key = driveKey;
            job.id = id;
            queue(std::move(job));
        }
        return true;
    }
    if (values.size() != 1) {
        err = tr("Unable to apply the change");
        return false;
    }
    if (key == "name") {
        const std::string name = cloud::gameName(values[0]);
        if (name.empty()) {
            err = tr("Unable to apply the change");
            return false;
        }
        g->name = name;
    } else if (key == "backups") {
        // Possible pendant un transfert : celui en cours garde le nombre qu'il avait au départ.
        if (!cloud::backupsValue(values[0], g->backupsKeep)) {
            err = tr("Unable to apply the change");
            return false;
        }
    } else if (key == "pc") {
        if (states_[id].pending > 0) {
            err = tr("Transfer in progress, please wait.");
            return false;
        }
        PcPlace checked;
        if (!checkPcPlace(values[0], g->loc, checked, err)) return false;
        g->pcDir = values[0];
        GameState& st = states_[id];
        st.pcKnown = false;
        st.pcError.clear();
        st.lastMessage.clear();
    } else {
        // L'emplacement sur la Switch est l'identité du jeu sur le Drive : il ne change pas.
        err = tr("Unable to apply the change");
        return false;
    }
    saveList();
    dirty_ = true;
    if (key == "pc") check(id);
    return true;
}

void CloudModel::removeGame(const std::string& id) {
    for (auto it = list_.games.begin(); it != list_.games.end(); ++it) {
        if (it->id != id) continue;
        if (states_[id].pending > 0) return;  // l'interface ne le propose pas pendant un transfert
        controller_.addLog("Google Drive · " + trf("Game removed from the list: {0}", it->name));
        list_.games.erase(it);
        states_.erase(id);
        saveList();
        dirty_ = true;
        return;
    }
    const std::string key = driveOnlyKey(id);
    if (key.empty() || !online()) return;
    Job job;
    job.kind = Job::Kind::Trash;
    job.key = key;
    job.id = id;
    queue(std::move(job));
}

bool CloudModel::setSettings(const model::Settings& settings, std::string& err) {
    // Réglages de l'app : ceux du contrôleur (les mêmes dans les deux modes) ; synchro : ceux de ce mode ;
    // anciennes versions sur le Drive : enregistré sur le Drive (pour tous les appareils).
    const bool driveChanged = settings.driveBackups >= 0 && settings.driveBackups != settings_.driveBackups;
    if (driveChanged && (!online() || !snap_ || settings.driveBackups > cloud::kMaxDriveKeep)) {
        err = tr("Unable to apply the change");
        return false;
    }
    model::Settings app = settings;
    app.confirmOverwrite = controller_.settings().confirmOverwrite;
    app.autoCheck = controller_.settings().autoCheck;
    if (!controller_.setSettings(app, err)) return false;
    cloud::ListOptions& options = list_.optionsFor(console_);
    if (options != cloud::ListOptions{settings.confirmOverwrite, settings.autoCheck}) {
        options = {settings.confirmOverwrite, settings.autoCheck};
        saveList();
    }
    if (driveChanged) queueKeep("", "", settings.driveBackups);
    settings_ = mergedSettings();
    dirty_ = true;
    return true;
}

const ui::IconImage* CloudModel::icon(const std::string& id) {
    auto it = iconIds_.find(id);
    if (it != iconIds_.end()) return it->second.first->findIcon(it->second.second);
    auto key = driveIconIds_.find(id);
    if (key == driveIconIds_.end()) return nullptr;
    auto d = driveIcons_.find(key->second);
    if (d == driveIcons_.end()) return nullptr;
    DriveIcon& icon = d->second;
    if (!icon.loaded) {  // lue une seule fois, au premier affichage
        icon.loaded = true;
        if (!iconFromPng(readSmallFile(icon.file, cloud::kMaxIconFile), icon.version, icon.image)) {
            std::error_code ec;
            fs::remove(icon.file, ec);  // abîmée : redemandée au prochain lancement
            driveIcons_.erase(d);
            dirty_ = true;
            return nullptr;
        }
    }
    return &icon.image;
}

// Thread de l'interface : ce que la vérification doit faire des images (voir syncIcons).
void CloudModel::prepareIcons(Job& job) {
    for (const auto& [key, d] : driveIcons_) job.iconHave[key] = d.version;
    std::map<std::string, const ui::IconImage*> localByKey;  // clé -> image du jeu du mode local
    const auto addLocals = [&localByKey](const Controller& c) {
        for (const auto& l : c.config().games) {
            if (!l.switchConfigured()) continue;
            const ui::IconImage* image = c.findIcon(l.id);
            if (image && image->version != 0 && image->width > 0) localByKey.emplace(cloud::gameKey(l.loc), image);
        }
    };
    addLocals(controller_);
    for (const Controller* c : locals_) addLocals(*c);
    const cloud::Snapshot* snap = snap_.get();
    for (auto& t : job.games) {
        auto local = localByKey.find(t.key);
        if (local == localByKey.end()) continue;
        const ui::IconImage* image = local->second;
        const std::string version = hex8(image->version);
        const cloud::RemoteGame* r = snap ? snap->find(t.key) : nullptr;
        if (t.iconRef == version && r && r->hasIcon) continue;  // déjà sur le Drive
        t.icon = std::make_shared<const ui::IconImage>(*image);
        t.iconVersion = version;
    }
}

void CloudModel::recordIcon(const std::string& id, const std::string& version) {
    cloud::ListGame* g = list_.find(id);
    if (!g || g->icon == version) return;
    g->icon = version;
    saveList();
}

void CloudModel::storeDriveIcon(const std::string& key, uint32_t version, const fs::path& file, ui::IconImage image) {
    if (account_.state != AccountState::SignedIn) {  // déconnecté pendant la réception
        std::error_code ec;
        fs::remove(file, ec);
        return;
    }
    DriveIcon& d = driveIcons_[key];
    if (!d.file.empty() && d.file != file) {
        std::error_code ec;
        fs::remove(d.file, ec);
    }
    d.version = version;
    d.file = file;
    d.loaded = true;
    d.image = std::move(image);
    dirty_ = true;
}

// Après une vérification : les images des jeux qui ne sont plus nulle part partent.
void CloudModel::pruneDriveIcons() {
    if (!snap_) return;
    for (auto it = driveIcons_.begin(); it != driveIcons_.end();) {
        if (snap_->find(it->first) || list_.findKey(it->first)) {
            ++it;
            continue;
        }
        std::error_code ec;
        fs::remove(it->second.file, ec);
        it = driveIcons_.erase(it);
        dirty_ = true;
    }
}

void CloudModel::listSd(const std::string& path, ui::RowsCallback cb) { controller_.listSd(path, std::move(cb)); }
void CloudModel::listProfiles(ui::RowsCallback cb) { controller_.listProfiles(std::move(cb)); }
void CloudModel::listTitles(const std::string& userId, ui::RowsCallback cb) {
    controller_.listTitles(userId, std::move(cb));
}
void CloudModel::listApps(ui::RowsCallback cb) { controller_.listApps(std::move(cb)); }
void CloudModel::listPc(const std::string& path, bool withImages, ui::RowsCallback cb) {
    controller_.listPc(path, withImages, std::move(cb));
}

// ---------------------------------------------------------------- Compte Google

void CloudModel::signIn() {
    if (!started_ || !hasClient() || account_.state != AccountState::SignedOut) return;
    account_ = GoogleAccount();
    account_.state = AccountState::Starting;
    Job job;
    job.kind = Job::Kind::SignIn;
    job.gen = ++signInGen_;
    queue(std::move(job));
}

void CloudModel::cancelSignIn() {
    if (account_.state != AccountState::Starting && account_.state != AccountState::Waiting) return;
    signInGen_++;
    account_ = GoogleAccount();
    dirty_ = true;
}

void CloudModel::signOut() {
    if (account_.state != AccountState::SignedIn) return;
    cancelQueued();
    std::error_code ec;
    fs::remove(accountFile_, ec);
    account_ = GoogleAccount();
    snap_.reset();
    scanError_.clear();
    driveIds_.clear();
    // Un autre compte peut avoir d'autres saves : plus de référence, les différences deviennent
    // des conflits (l'utilisateur choisit) au lieu d'être copiées d'office.
    if (cloud::clearReferences(list_)) saveList();
    for (auto& [key, d] : driveIcons_) fs::remove(d.file, ec);  // images de l'ancien compte
    driveIcons_.clear();
    for (auto& [id, st] : states_) st.lastMessage.clear();
    Job job;
    job.kind = Job::Kind::SignOut;
    queue(std::move(job));
    controller_.addLog(tr("Signed out of Google."));
    dirty_ = true;
}

// ================================================================= Thread du Drive

void CloudModel::progress(const std::string& activity, uint64_t done, uint64_t total) {
    {
        std::lock_guard<std::mutex> lock(progressMutex_);
        activity_ = activity;
        done_ = done;
        total_ = total;
    }
    if (wake_) wake_();
}

fs::path CloudModel::tempFile(const char* prefix) const {
    uint8_t random[8] = {};
    crypto::randomBytes(random, sizeof(random));
    return tempDir_ / (std::string(prefix) + crypto::toHex(random, sizeof(random)) + ".zip");
}

void CloudModel::run() {
    for (;;) {
        Job job;
        {
            std::unique_lock<std::mutex> lock(queueMutex_);
            queueCv_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
            if (stopping_) return;
            job = std::move(queue_.front());
            queue_.pop_front();
            busy_ = true;
            signingIn_ = job.kind == Job::Kind::SignIn;
            drive_->resetCancel();  // sous le verrou : une annulation demandée après compte pour ce travail
        }
        const i18n::ConsoleScope scope(consoleName(job.console));
        device_ = job.device;
        switch (job.kind) {
            case Job::Kind::SignIn: runSignIn(job.gen); break;
            case Job::Kind::SignOut: {
                // Une autorisation précise (connexion annulée au dernier moment), sinon celle du compte.
                std::string token = job.token;
                if (token.empty() || drive_->refreshToken() == token) {
                    if (token.empty()) token = drive_->refreshToken();
                    drive_->setRefreshToken("");
                }
                google::revoke(*http_, token);
                wipe(token);
                wipe(job.token);
                iconsFetched_.clear();  // images de l'ancien compte
                break;
            }
            case Job::Kind::Check: runCheck(job); break;
            case Job::Kind::Sync: runSync(job); break;
            case Job::Kind::Trash: runTrash(job); break;
            case Job::Kind::Keep: runKeep(job); break;
        }
        progress("", 0, 0);
        {
            std::lock_guard<std::mutex> lock(queueMutex_);
            busy_ = false;
            signingIn_ = false;
        }
        if (drive_->revoked() && !drive_->refreshToken().empty()) {
            drive_->setRefreshToken("");
            post([this] { lostAccount(tr("Google access expired or withdrawn: sign in again")); });
        }
    }
}

void CloudModel::runSignIn(unsigned gen) {
    // Cette tentative compte encore (ni annulée, ni remplacée par une nouvelle, ni fermeture).
    const auto current = [this, gen] { return signInGen_ == gen && !stopping_; };
    // Côté interface : la tentative compte encore et l'écran l'attend.
    const auto shown = [this, gen] {
        return signInGen_ == gen && (account_.state == AccountState::Starting || account_.state == AccountState::Waiting);
    };
    if (!current()) return;
    google::DeviceCode code;
    std::string err;
    if (!google::requestDeviceCode(*http_, client_, code, err)) {
        post([this, shown, err] {
            if (!shown()) return;
            account_ = GoogleAccount();
            account_.error = err;
            dirty_ = true;
        });
        return;
    }
    const auto expires = std::chrono::steady_clock::now() + std::chrono::seconds(code.expiresIn);
    post([this, shown, userCode = code.userCode, url = code.url, expires] {
        if (!shown()) return;
        account_.state = AccountState::Waiting;
        account_.userCode = userCode;
        account_.url = url;
        account_.expires = expires;
        dirty_ = true;
    });

    // Attente de l'accord sur la page de Google : une demande toutes les `interval` secondes.
    auto fail = [this, shown](const std::string& why) {
        post([this, shown, why] {
            if (!shown()) return;
            account_ = GoogleAccount();
            account_.error = why;
            dirty_ = true;
        });
    };
    int interval = code.interval;
    google::Tokens tokens;
    for (bool granted = false; !granted;) {
        for (int waited = 0; waited < interval * 1000; waited += 100) {
            if (!current()) return;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        if (std::chrono::steady_clock::now() >= expires) return fail(tr("The code has expired: start again"));
        switch (google::pollDeviceCode(*http_, client_, code.deviceCode, tokens, err)) {
            case google::Poll::Pending:
            case google::Poll::Offline: break;
            case google::Poll::SlowDown: interval += 5; break;
            case google::Poll::Granted: granted = true; break;
            default: return fail(err);
        }
    }
    if (!current()) {  // annulé au dernier moment : Google oublie l'autorisation
        google::revoke(*http_, tokens.refresh);
        wipe(tokens.refresh);
        wipe(tokens.access);
        return;
    }
    drive_->setTokens(tokens);
    wipe(tokens.access);
    std::string email;
    std::string ignored;
    drive_->accountEmail(email, ignored);  // sans gravité : l'adresse n'est qu'affichée
    // Le compte n'est enregistré que par l'interface, et seulement si la tentative compte encore :
    // une connexion annulée entre-temps ne peut ni écrire google.ini, ni toucher à un autre compte.
    post([this, shown, email, refresh = std::move(tokens.refresh)]() mutable {
        if (!shown()) {
            Job job;
            job.kind = Job::Kind::SignOut;
            job.token = refresh;
            wipe(refresh);
            queue(std::move(job));
            return;
        }
        StoredAccount stored{email, std::move(refresh)};
        std::string saveErr;
        const bool saved = saveAccount(accountFile_, stored, saveErr);
        wipe(stored.refresh);
        account_ = GoogleAccount();
        account_.state = AccountState::SignedIn;
        account_.email = email;
        if (!saved) account_.error = trf("Signed in, but the account could not be saved: {0}", saveErr);
        controller_.addLog(tr("Signed in to Google."));  // sans l'adresse : le journal finit parfois en capture d'écran
        dirty_ = true;
        checkAll();
    });
}

void CloudModel::runCheck(const Job& job) {
    progress(tr("Checking Google Drive"), 0, 0);
    auto snap = std::make_shared<cloud::Snapshot>();
    std::string err;
    const bool ok = store_->scan(*snap, err);
    if (ok) store_->tidy(*snap);  // dossiers d'avant la 0.7 rangés dans celui de leur machine
    if (drive_->cancelled()) err.clear();
    std::vector<std::pair<std::string, Outcome>> pcs;
    for (const auto& t : job.games) {
        Outcome o;
        o.pcKnown = describePc(t.pcDir, t.meta.loc, o.pc, o.pcError);
        pcs.emplace_back(t.id, std::move(o));
    }
    post([this, ok, snap = std::shared_ptr<const cloud::Snapshot>(snap), err, pcs = std::move(pcs)] {
        applyScan(ok, snap, err);
        for (const auto& [id, o] : pcs) {
            GameState& st = states_[id];
            st.pcKnown = o.pcKnown;
            st.pc = o.pc;
            st.pcError = o.pcError;
            finishGame(id, true, "");
        }
        refreshReferences();
        if (ok) pruneDriveIcons();
    });
    // Les images après les statuts (qui s'affichent sans les attendre).
    if (!ok || drive_->cancelled()) return;
    cloud::Snapshot withIcons = *snap;
    if (syncIcons(job, withIcons)) {
        post([this, copy = std::make_shared<const cloud::Snapshot>(std::move(withIcons))] { applyScan(true, copy, ""); });
    }
}

void CloudModel::runSync(const Job& job) {
    progress(tr("Checking Google Drive"), 0, 0);
    cloud::Snapshot snap;
    std::string err;
    if (!store_->scan(snap, err)) {
        const bool cancelled = drive_->cancelled();
        const std::string why = cancelled ? std::string(tr("Transfer cancelled")) : trf("Google Drive: {0}", err);
        post([this, games = job.games, why, cancelled, err] {
            if (!cancelled) applyScan(false, nullptr, err);
            for (const auto& t : games) {
                Outcome o;
                o.message = why;
                applyOutcome(t, o);
            }
            transfers_--;
        });
        return;
    }
    for (const auto& t : job.games) {
        Outcome out;
        if (drive_->cancelled()) out.message = tr("Transfer cancelled");
        else syncOne(t, job.mode, snap, out);
        post([this, t, out, copy = std::make_shared<const cloud::Snapshot>(snap)] {
            applyScan(true, copy, "");
            applyOutcome(t, out);
            refreshReferences();
        });
    }
    if (!drive_->cancelled() && syncIcons(job, snap)) {
        post([this, copy = std::make_shared<const cloud::Snapshot>(snap)] { applyScan(true, copy, ""); });
    }
    post([this] {
        transfers_--;
        dirty_ = true;
    });
}

// Images, après une vérification ou une synchro. Celle du Drive passe en premier (faite par la
// Switch, ou mise par un appareil) : reçue et gardée ici si elle est nouvelle ou a changé. Celle
// de ce PC (jeu du mode local au même emplacement) n'y va que si le Drive n'en a pas, ou si elle a
// changé ici depuis son dernier envoi (image choisie sur le PC). Un échec est sans gravité : c'est
// refait à la prochaine vérification. true : le Drive a changé.
bool CloudModel::syncIcons(const Job& job, cloud::Snapshot& snap) {
    bool changed = false;
    std::set<std::string> sent;
    for (const auto& t : job.games) {
        if (!t.icon || drive_->cancelled()) continue;
        const cloud::RemoteGame* r = snap.find(t.key);
        if (!r || !r->hasSave) continue;  // jeu pas encore sur le Drive : à son premier envoi
        if (r->hasIcon && (t.iconRef == t.iconVersion || t.iconRef.empty())) {
            // Jamais envoyée d'ici : celle du Drive est gardée ; un changement ici l'emportera.
            if (t.iconRef.empty()) post([this, id = t.id, version = t.iconVersion] { recordIcon(id, version); });
            continue;
        }
        std::string file, err;
        if (!png::encode(t.icon->width, t.icon->height, t.icon->rgba.data(), file)) continue;
        if (!store_->putIcon(snap, t.key, t.meta, file, err)) {
            if (!drive_->cancelled()) {
                post([this, name = t.name, err] {
                    controller_.addLog("Google Drive · " + name + " : " + trf("Image not sent: {0}", err));
                });
            }
            continue;
        }
        sent.insert(t.key);
        changed = true;
        post([this, id = t.id, version = t.iconVersion] { recordIcon(id, version); });
        // Gardée comme image du Drive : la même partout, même si le Drive ne l'a plus.
        const uint32_t version = cloud::iconVersion(cloud::iconHash(file));
        ui::IconImage image;
        const fs::path path = iconDir_ / pathFromUtf8(t.key + "-" + hex8(version) + ".png");
        if (iconFromPng(file, version, image) && writeFile(path, file, err)) {
            post([this, key = t.key, version, path, image] { storeDriveIcon(key, version, path, image); });
        }
    }
    for (const auto& [key, r] : snap.games) {
        if (!r.hasIcon || sent.count(key) || drive_->cancelled()) continue;
        const uint32_t version = cloud::iconVersion(r.icon.hash);
        auto have = job.iconHave.find(key);
        auto fetched = iconsFetched_.find(key);
        if ((have != job.iconHave.end() && have->second == version) ||
            (fetched != iconsFetched_.end() && fetched->second == version)) {
            continue;
        }
        std::string file, err;
        if (!store_->getIcon(r.icon, file, err)) continue;
        iconsFetched_[key] = version;  // même illisible : pas redemandée tant qu'elle ne change pas
        ui::IconImage image;
        if (!iconFromPng(file, version, image)) continue;
        const fs::path path = iconDir_ / pathFromUtf8(key + "-" + hex8(version) + ".png");
        if (!writeFile(path, file, err)) continue;
        post([this, key = key, version, path, image] { storeDriveIcon(key, version, path, image); });
    }
    return changed;
}

void CloudModel::syncOne(const GameTask& task, SyncMode mode, cloud::Snapshot& snap, Outcome& out) {
    const cloud::RemoteGame* r = snap.find(task.key);
    const bool driveHas = r && r->hasSave;
    out.pcKnown = describePc(task.pcDir, task.meta.loc, out.pc, out.pcError);
    if (!out.pcKnown) {
        out.message = trf("PC: {0}", out.pcError);
        return;
    }
    const Verdict v =
        cloud::verdict(out.pc.exists, out.pc.hashHex, driveHas, driveHas ? r->save.hash : "", task.reference);
    bool nothingOk = false;
    std::string why;
    const cloud::Action action = cloud::decide(mode, v, out.pc.exists, driveHas, false, nothingOk, why);
    if (action == cloud::Action::Nothing) {
        out.ok = nothingOk;
        out.message = why;
        return;
    }
    std::string err;
    if (action == cloud::Action::Push) {
        if (!pushOne(task, snap, out, err)) {
            out.ok = false;
            out.message = trf("Sending to Google Drive failed: {0}", err);
        }
    } else {
        const cloud::SaveFile save = r->save;  // copie : snap peut changer
        if (!pullOne(task, save, out, err)) {
            out.ok = false;
            out.message = trf("Receiving from Google Drive failed: {0}", err);
        }
    }
}

bool CloudModel::pushOne(const GameTask& task, cloud::Snapshot& snap, Outcome& out, std::string& err) {
    PcPlace place;
    if (!checkPcPlace(task.pcDir, task.meta.loc, place, err)) return false;
    const TempFile temp{tempFile("mistyfile-up-")};
    std::fstream file(temp.path, std::ios::in | std::ios::out | std::ios::binary | std::ios::trunc);
    if (!file) {
        err = trf("Unable to write: {0}", pathToUtf8(temp.path));
        return false;
    }

    // 1. La save du PC dans un zip (empreinte calculée en même temps), dossier verrouillé.
    uint64_t zipSize = 0;
    Sha256::Digest digest{};
    uint64_t files = 0;
    uint64_t bytes = 0;
    {
        std::lock_guard<std::mutex> lock(pcSaveMutex());
        if (place.empty()) {
            err = tr("No save data in the PC folder");
            return false;
        }
        const auto reader = place.reader();
        std::vector<Entry> entries;
        if (!reader->list(entries, err)) return false;
        for (const auto& e : entries) files += e.isDir ? 0 : 1;
        bytes = totalBytes(entries);
        const std::string label = trf("Compressing: {0}", task.name);
        progress(label, 0, bytes);
        const zip::WriteAt write = [&file](uint64_t offset, const void* data, size_t len) {
            file.seekp(static_cast<std::streamoff>(offset));
            file.write(static_cast<const char*>(data), static_cast<std::streamsize>(len));
            return static_cast<bool>(file);
        };
        if (!zip::zipTree(*reader, std::move(entries), write, zipSize, digest, err,
                          [&](uint64_t done, uint64_t total) { progress(label, done, total); })) {
            return false;
        }
    }
    file.flush();
    if (!file) {
        err = trf("Unable to write: {0}", pathToUtf8(temp.path));
        return false;
    }
    const std::string hash = Sha256::toHex(digest);
    out.pcKnown = true;  // la save du PC telle qu'envoyée
    out.pc.exists = true;
    out.pc.hashHex = hash;
    out.pc.files = files;
    out.pc.bytes = bytes;
    out.pcError.clear();

    const cloud::RemoteGame* r = snap.find(task.key);
    if (r && r->hasSave && r->save.hash == hash) {
        out.ok = true;
        out.message = tr("Already the same on Google Drive");
        out.hash = hash;
        return true;
    }

    // 2. Envoi ; l'ancienne save du Drive devient une ancienne version.
    cloud::SaveFile info;
    info.hash = hash;
    info.zipSize = zipSize;
    info.files = files;
    info.bytes = bytes;
    info.date = nowText();
    info.from = "pc";
    info.device = device_;
    const google::Drive::ReadAt read = [&file](uint64_t offset, void* buf, size_t len) -> size_t {
        file.clear();
        file.seekg(static_cast<std::streamoff>(offset));
        file.read(static_cast<char*>(buf), static_cast<std::streamsize>(len));
        return static_cast<size_t>(file.gcount());
    };
    const std::string label = trf("Sending to Google Drive: {0}", task.name);
    if (!store_->putSave(snap, task.key, task.meta, info, read, err,
                         [&](uint64_t done, uint64_t total) { progress(label, done, total); })) {
        return false;
    }
    out.ok = true;
    out.message = tr("Sent to Google Drive.");
    out.hash = hash;
    out.from = "pc";
    return true;
}

bool CloudModel::pullOne(const GameTask& task, const cloud::SaveFile& save, Outcome& out, std::string& err) {
    PcPlace place;
    if (!checkPcPlace(task.pcDir, task.meta.loc, place, err)) return false;
    if (save.zipSize > kMaxZip) {
        err = tr("Zip content too large");
        return false;
    }

    // 1. Téléchargement du zip dans un fichier de passage.
    const TempFile temp{tempFile("mistyfile-down-")};
    std::fstream file(temp.path, std::ios::in | std::ios::out | std::ios::binary | std::ios::trunc);
    if (!file) {
        err = trf("Unable to write: {0}", pathToUtf8(temp.path));
        return false;
    }
    uint64_t written = 0;
    bool tooLarge = false;
    const std::string label = trf("Receiving from Google Drive: {0}", task.name);
    const http::Sink sink = [&](const void* data, size_t len) {
        if (written + len > save.zipSize) {
            tooLarge = true;
            return false;
        }
        file.write(static_cast<const char*>(data), static_cast<std::streamsize>(len));
        written += len;
        progress(label, written, save.zipSize);
        return static_cast<bool>(file);
    };
    const std::function<bool()> restart = [&] {
        file.close();
        file.open(temp.path, std::ios::in | std::ios::out | std::ios::binary | std::ios::trunc);
        written = 0;
        return static_cast<bool>(file);
    };
    if (!store_->getSave(save, sink, restart, err)) {
        if (tooLarge) err = tr("The file on Google Drive is larger than announced: refused");
        return false;
    }
    file.flush();
    if (!file || written != save.zipSize) {
        err = tr("Incomplete download from Google Drive");
        return false;
    }

    // 2. Décompression à côté de la save du PC : elle n'est pas touchée avant la fin.
    const fs::path incoming = place.incoming(".mistyfile-drive");
    removeQuietly(incoming);
    std::error_code ec;
    fs::create_directories(incoming, ec);
    if (ec) {
        err = trf("Unable to create the folder: {0}", pathToUtf8(incoming) + " (" + ec.message() + ")");
        return false;
    }
    const zip::ReadAt read = [&file](uint64_t offset, void* buf, size_t len) -> size_t {
        file.clear();
        file.seekg(static_cast<std::streamoff>(offset));
        file.read(static_cast<char*>(buf), static_cast<std::streamsize>(len));
        return static_cast<size_t>(file.gcount());
    };
    Sha256::Digest digest{};
    {
        DirWriter writer(incoming, true);  // venu d'ailleurs : programmes et scripts refusés
        const std::string unpack = trf("Unpacking: {0}", task.name);
        if (!zip::unzipTree(read, written, writer, digest, err,
                            [&](uint64_t done, uint64_t total) { progress(unpack, done, total); })) {
            if (!writer.refused().empty()) {
                err = trf("Program or script refused for safety: {0}. A save never contains one.", writer.refused());
            }
            removeQuietly(incoming);
            return false;
        }
    }
    file.close();
    if (Sha256::toHex(digest) != save.hash) {
        err = tr("The save data received does not match the one sent to Google Drive: nothing was changed");
        removeQuietly(incoming);
        return false;
    }
    if (agent::isEmptyTreeDigest(digest)) {
        err = tr("Google Drive's save data is empty: refused");
        removeQuietly(incoming);
        return false;
    }

    // 3. Copie de sécurité de la save du PC, puis remplacement d'un coup.
    std::string note;
    if (!installIncoming(place, incoming, digest, task.backupDir, task.keep, note, err)) return false;
    out.pcKnown = describePc(task.pcDir, task.meta.loc, out.pc, out.pcError);
    out.ok = true;
    out.message = tr("Received from Google Drive.");
    if (!note.empty()) out.message += " " + note;
    out.hash = save.hash;
    out.from = "drive";
    return true;
}

void CloudModel::runTrash(const Job& job) {
    progress(tr("Moving to the Google Drive trash"), 0, 0);
    auto snap = std::make_shared<cloud::Snapshot>();
    std::string err;
    const bool ok = store_->scan(*snap, err) && store_->trashGame(*snap, job.key, err);
    post([this, ok, err, id = job.id, key = job.key, snap = std::shared_ptr<const cloud::Snapshot>(snap)] {
        if (ok) {
            applyScan(true, snap, "");
            driveIds_.erase(key);
            controller_.addLog("Google Drive · " + std::string(tr("Game moved to the Google Drive trash.")));
        }
        if (!ok) controller_.addLog("Google Drive · " + err);
        finishGame(id, ok, ok ? std::string() : trf("Google Drive: {0}", err));
        transfers_--;
    });
}

void CloudModel::runKeep(const Job& job) {
    progress(tr("Saving the setting on Google Drive"), 0, 0);
    auto snap = std::make_shared<cloud::Snapshot>();
    std::string err;
    const bool scanned = store_->scan(*snap, err);
    const bool ok = scanned && store_->setKeep(*snap, job.key, job.keep, err);
    if (drive_->cancelled()) err.clear();
    post([this, scanned, ok, err, id = job.id, snap = std::shared_ptr<const cloud::Snapshot>(snap)] {
        // Relue : montre ce qui est vraiment enregistré (l'ancienne valeur si cela a échoué).
        applyScan(scanned, scanned ? snap : nullptr, scanned ? std::string() : err);
        if (!ok && !err.empty()) controller_.addLog("Google Drive · " + err);
        if (!id.empty()) finishGame(id, ok, ok || err.empty() ? std::string() : trf("Google Drive: {0}", err));
    });
}

}  // namespace sb::pc
