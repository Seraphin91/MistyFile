#include "controller.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>

#include "fs_tree.hpp"
#include "i18n.hpp"
#include "pc_util.hpp"

#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#endif

namespace sb::pc {
namespace {

namespace fs = std::filesystem;
using model::Verdict;

std::string lowerAlnum(const std::string& text) {
    std::string out;
    for (unsigned char c : text) {
        if (std::isalnum(c)) out += static_cast<char>(std::tolower(c));
    }
    return out;
}

// "Dusklight" et "dusklight" ; "Zelda TP" et "Zelda TP (Dusklight)".
bool namesMatch(const std::string& a, const std::string& b) {
    const std::string x = lowerAlnum(a);
    const std::string y = lowerAlnum(b);
    if (x.empty() || y.empty()) return false;
    if (x == y) return true;
    if (x.size() >= 4 && y.find(x) != std::string::npos) return true;
    return y.size() >= 4 && x.find(y) != std::string::npos;
}

bool endsWithNro(const std::string& name) {
    return name.size() > 4 && lowerAlnum(name.substr(name.size() - 4)) == "nro" && name[name.size() - 4] == '.';
}

// "sdmc:/switch/Dusklight/save" -> "Dusklight"
std::string switchFolderOf(const std::string& sdPath) {
    const std::string prefix = "sdmc:/switch/";
    if (sdPath.compare(0, prefix.size(), prefix) != 0) return "";
    const std::string rest = sdPath.substr(prefix.size());
    const size_t slash = rest.find('/');
    return slash == std::string::npos ? rest : rest.substr(0, slash);
}

}  // namespace

// ================================================================= Démarrage / arrêt

Controller::~Controller() { stop(); }

bool Controller::start(const ControllerOptions& options, std::string& err) {
    options_ = options;
    dataDir_ = options.dataDir.empty() ? appDataDir() : options.dataDir;
    configFile_ = dataDir_ / "config.ini";
    backupRoot_ = dataDir_ / "backups";
    iconDir_ = dataDir_ / "icons";
    std::error_code ec;
    fs::create_directories(backupRoot_, ec);

    std::string loadErr;
    const bool loaded = cfg_.load(configFile_, loadErr);
    i18n::setLanguage(cfg_.app.language);  // anglais à la première installation
    if (!loaded) addLog(trf("Unreadable configuration: {0}", loadErr));
    if (cfg_.app.pcName.empty()) cfg_.app.pcName = hostName();
    loadIcons();

    std::string ipText;
    for (const auto& ip : localIPv4Addresses()) ipText += (ipText.empty() ? "" : ", ") + ip;
    status_.pcIps = options.localOnly ? "127.0.0.1 " + std::string(tr("(test mode)")) : ipText;
    status_.pcName = cfg_.app.pcName;

    // Identité du PC et Switch associées : sans elles, personne ne peut se connecter.
    if (!pairings_.load(dataDir_ / "pairings.ini", err)) return false;
    EngineSecurity security;
    security.pcId = pairings_.pcId();
    security.keyFor = [this](const std::string& id, crypto::Key& key) { return pairings_.find(id, key); };
    security.seen = [this](const std::string& id, const std::string& name) { pairings_.seen(id, name); };
    engine_.setSecurity(std::move(security));

    const std::string bindIp = options.localOnly ? "127.0.0.1" : "0.0.0.0";
    if (!engine_.start(bindIp, options.ports, cfg_.app.pcName, err)) return false;
    {
        std::lock_guard<std::mutex> lock(invokeMutex_);
        started_ = true;
    }
    addLog(options.localOnly ? tr("MistyFile is ready. Waiting for the Switch (test mode: this PC only).")
                             : tr("MistyFile is ready. Waiting for the Switch."));
    checkAll();  // côté PC tout de suite ; côté Switch dès qu'elle se connecte
    touch();
    rebuild();
    return true;
}

void Controller::stop() {
    {
        std::lock_guard<std::mutex> lock(invokeMutex_);
        if (!started_) return;
        started_ = false;
        // Les demandes en attente ne seront plus traitées.
        for (auto& inv : invocations_) inv.done->set_value();
        invocations_.clear();
    }
    engine_.stop();
    saveConfig();
}

bool Controller::invoke(std::function<void()> fn, int timeoutMs) {
    auto done = std::make_shared<std::promise<void>>();
    auto future = done->get_future();
    {
        std::lock_guard<std::mutex> lock(invokeMutex_);
        if (!started_) return false;
        invocations_.push_back(Invocation{std::move(fn), done});
    }
    if (options_.wake) options_.wake();
    return future.wait_for(std::chrono::milliseconds(timeoutMs)) == std::future_status::ready;
}

void Controller::later(std::function<void()> fn) { later_.push_back(std::move(fn)); }


// ================================================================= Association des Switch

// Secondes à attendre, arrondies au-dessus (au moins 1).
static long long waitSeconds(std::chrono::steady_clock::duration d) {
    return std::max<long long>(1, std::chrono::ceil<std::chrono::seconds>(d).count());
}

secure::Identity Controller::identity() const { return {pairings_.pcId(), engine_.pcName()}; }

bool Controller::pairingKey(const std::string& switchId, crypto::Key& key) const {
    return pairings_.find(switchId, key);
}

void Controller::forgetSwitch(const std::string& switchId) {
    for (const auto& s : pairings_.list()) {
        if (s.id == switchId) {
            addLog(trf("Switch unpaired: {0}. To reconnect, it will need to enter a new code.", s.name));
        }
    }
    pairings_.remove(switchId);
    // Ses connexions ouvertes sont coupées (après le transfert en cours, s'il y en a un).
    engine_.kick(switchId);
    touch();
}

std::shared_ptr<PairingRequest> Controller::requestPairing(const std::string& switchId, const std::string& name,
                                                           const std::string& ip, std::string* why) {
    using Clock = std::chrono::steady_clock;
    auto request = std::make_shared<PairingRequest>();
    request->switchId = switchId;
    request->switchName = name;
    request->ip = ip;
    {
        std::lock_guard<std::mutex> lock(pairingMutex_);
        if (pendingPairing_ && !pendingPairing_->finished) {
            if (why) *why = tr("Another Switch is pairing with this PC. Try again in a moment.");
            return nullptr;
        }
        const auto now = Clock::now();
        if (now < lockedUntil_) {
            if (why) *why = trf("Too many wrong codes. Try again in {0} s.", waitSeconds(lockedUntil_ - now));
            return nullptr;
        }
        // Une heure sans code faux : le compte repart de zéro.
        if (wrongStreak_ > 0 && now - lastWrong_ >= std::chrono::hours(1)) wrongStreak_ = 0;
        // Un seul code à la fois, quelle que soit la Switch : se reconnecter, ou se présenter sous
        // une autre identité, ne donne ni nouveau code ni nouveaux essais.
        if (codeSlot_.code.empty() || now >= codeSlot_.expires || codeSlot_.triesLeft <= 0) {
            codeSlot_.code = secure::newPairingCode();
            codeSlot_.expires = now + std::chrono::minutes(5);
            // Les codes faux d'un code expiré comptent encore : le blocage arrive au 3e d'affilée.
            codeSlot_.triesLeft = secure::kMaxCodeTries - wrongStreak_ % secure::kMaxCodeTries;
        }
        if (codeSlot_.code.empty()) {  // aléa indisponible
            if (why) *why = tr("Unable to make a pairing code. Try again in a moment.");
            return nullptr;
        }
        request->code = codeSlot_.code;
        request->expires = codeSlot_.expires;
        request->triesLeft = codeSlot_.triesLeft;
        pendingPairing_ = request;
    }
    engine_.log(trf("Pairing request: {0} ({1})", name, ip));
    if (options_.wake) options_.wake();
    return request;
}

int Controller::pairingCodeWrong(const std::shared_ptr<PairingRequest>& request, long long* lockedSeconds) {
    int left = 0;
    long long lockedFor = 0;
    {
        std::lock_guard<std::mutex> lock(pairingMutex_);
        const auto now = std::chrono::steady_clock::now();
        ++wrongStreak_;
        lastWrong_ = now;
        if (codeSlot_.code == request->code) left = --codeSlot_.triesLeft;
        if (left <= 0) {
            // Code abandonné, et plus d'association pendant un moment : deviner un code
            // de 6 chiffres prendrait des années.
            codeSlot_ = {};
            const int rounds = std::min((wrongStreak_ - 1) / secure::kMaxCodeTries, 5);
            lockedUntil_ = now + options_.pairingLockout * (1 << rounds);
            lockedFor = waitSeconds(lockedUntil_ - now);
        }
    }
    request->triesLeft = left < 0 ? 0 : left;
    engine_.log(trf("Wrong pairing code ({0})", request->switchName));
    if (lockedFor > 0) engine_.log(trf("Pairing blocked for {0} s after three wrong codes", lockedFor));
    if (lockedSeconds) *lockedSeconds = lockedFor;
    if (options_.wake) options_.wake();
    return left;
}

void Controller::finishPairing(const std::shared_ptr<PairingRequest>& request, bool ok, const crypto::Key& key,
                               const std::string& why) {
    if (!request) return;
    if (ok) {
        pairings_.add(request->switchId, request->switchName, key);
        {
            std::lock_guard<std::mutex> lock(pairingMutex_);
            codeSlot_ = {};  // le code ne sert qu'une fois
            wrongStreak_ = 0;
        }
        engine_.log(trf("Switch paired: {0}. The connection is encrypted.", request->switchName));
    } else {
        engine_.log(trf("Pairing cancelled ({0}): {1}", request->switchName, why));
    }
    request->why = why;
    request->success = ok;
    request->finished = true;
    {
        std::lock_guard<std::mutex> lock(pairingMutex_);
        if (pendingPairing_ == request) pendingPairing_.reset();
    }
    if (options_.wake) options_.wake();
}

std::shared_ptr<PairingRequest> Controller::pendingPairing() const {
    std::lock_guard<std::mutex> lock(pairingMutex_);
    return pendingPairing_;
}

void Controller::answerPairing(bool accept) {
    std::lock_guard<std::mutex> lock(pairingMutex_);
    if (pendingPairing_) pendingPairing_->decision = accept ? 1 : 0;
}

// ================================================================= Boucle

void Controller::tick() {
    engine_.runUiTasks();
    for (auto& line : engine_.takeLog()) addLog(line);

    std::vector<std::function<void()>> tasks;
    tasks.swap(later_);
    for (auto& task : tasks) task();

    std::vector<Invocation> calls;
    {
        std::lock_guard<std::mutex> lock(invokeMutex_);
        calls.swap(invocations_);
    }
    for (auto& call : calls) {
        call.fn();
        call.done->set_value();
    }

    const EngineStatus es = engine_.status();
    // Nouvelle connexion : on vérifie tout et on cherche les images manquantes.
    if (es.connected && es.connectionId != seenConnection_) {
        seenConnection_ = es.connectionId;
        if (cfg_.app.autoCheck) checkAll();
        for (const auto& g : cfg_.games) {
            if (g.iconSource.empty()) autoIcon(g.id);
        }
    }
    // Déconnexion : l'état de la Switch est périmé.
    if (wasConnected_ && !es.connected) {
        for (auto& [id, st] : states_) {
            st.swKnown = false;
            st.swBusy = false;
            st.swError.clear();
        }
        touch();
    }
    wasConnected_ = es.connected;

    const uint32_t queued = static_cast<uint32_t>(es.queued);
    if (status_.switchConnected != es.connected || status_.switchName != es.peerName ||
        status_.switchIp != es.peerIp || status_.busy != es.busy || status_.activity != es.activity ||
        status_.done != es.done || status_.total != es.total || status_.queued != queued) {
        status_.switchConnected = es.connected;
        status_.switchName = es.peerName;
        status_.switchIp = es.peerIp;
        status_.busy = es.busy;
        status_.activity = es.activity;
        status_.done = es.done;
        status_.total = es.total;
        status_.queued = queued;
        touch();
    }
    if (dirty_) rebuild();
}

void Controller::rebuild() {
    dirty_ = false;
    settings_.pcName = cfg_.app.pcName;
    settings_.backupsToKeep = cfg_.app.backupsToKeep;
    settings_.confirmOverwrite = cfg_.app.confirmOverwrite;
    settings_.autoCheck = cfg_.app.autoCheck;
    settings_.textScale = cfg_.app.textScale;
    settings_.language = cfg_.app.language;
    status_.pcName = cfg_.app.pcName;

    games_.clear();
    for (const auto& g : cfg_.games) {
        const GameState& st = states_[g.id];
        model::GameInfo info;
        info.id = g.id;
        info.name = g.name;
        info.official = g.loc.kind == agent::Location::Kind::Official;
        info.sdPath = g.loc.path;
        info.titleId = g.loc.titleId;
        info.userId = g.loc.userId;
        info.titleName = g.titleName;
        info.userName = g.userName;
        info.pcDir = g.pcDir;
        info.verdict = verdictOf(g, st);
        if (!st.pcError.empty()) info.errorText = trf("PC: {0}", st.pcError);
        else if (!st.swError.empty()) info.errorText = trf("Switch: {0}", st.swError);
        info.pending = st.pending;
        info.lastMessage = st.lastMessage;
        info.lastOk = st.lastOk;
        info.swKnown = st.swKnown;
        info.swExists = st.sw.exists;
        info.swFiles = st.sw.files;
        info.swBytes = st.sw.bytes;
        info.swHash = st.sw.hashHex;
        info.pcKnown = st.pcKnown;
        info.pcExists = st.pc.exists;
        info.pcFiles = st.pc.files;
        info.pcBytes = st.pc.bytes;
        info.pcHash = st.pc.hashHex;
        info.lastHash = g.lastHash;
        info.lastSync = g.lastSync;
        info.lastFrom = g.lastFrom;
        auto icon = icons_.find(g.id);
        info.iconVersion = icon == icons_.end() ? 0 : icon->second.version;
        info.iconSource = g.iconSource;
        info.backupsKeep = g.backupsKeep;
        games_.push_back(std::move(info));
    }
    status_.revision = ++revision_;
    auto rows = std::make_shared<ui::Rows>();
    rows->push_back(model::toRow(status_));
    rows->push_back(model::toRow(settings_));
    for (const auto& g : games_) rows->push_back(model::toRow(g));
    std::lock_guard<std::mutex> lock(publishMutex_);
    published_ = std::move(rows);
    publishedRevision_ = status_.revision;
}

std::shared_ptr<const ui::Rows> Controller::publishedState(uint64_t& revision) const {
    std::lock_guard<std::mutex> lock(publishMutex_);
    revision = publishedRevision_;
    return published_;
}

void Controller::addLog(const std::string& text) {
    log_.push_back(text);
    while (log_.size() > 500) log_.pop_front();
}

bool Controller::working() const {
    const EngineStatus es = engine_.status();
    return es.busy || es.queued > 0;
}

void Controller::saveConfig() {
    std::string err;
    if (!cfg_.save(configFile_, err)) addLog(trf("Unable to save the configuration: {0}", err));
}

fs::path Controller::backupDirFor(const std::string& id) const {
    // Un dossier par jeu, nommé "<nom>_<id>" à la création : on le retrouve même après un renommage.
    std::error_code ec;
    const std::string suffix = "_" + id;
    for (const auto& item : fs::directory_iterator(backupRoot_, ec)) {
        const std::string name = pathToUtf8(item.path().filename());
        if (name.size() > suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0) {
            return item.path();
        }
    }
    const GameConfig* g = const_cast<Config&>(cfg_).find(id);
    std::string name = sanitizeName(g ? g->name : "");
    if (name.empty()) name = "jeu";
    return backupRoot_ / (name + suffix);
}

bool Controller::configuredForSync(const GameConfig& game) const {
    return game.pcConfigured() && game.switchConfigured();
}

// ================================================================= Actions

void Controller::check(const std::string& id) {
    const GameConfig* g = cfg_.find(id);
    if (!g || (!g->pcConfigured() && !g->switchConfigured())) return;
    const GameConfig copy = *g;
    states_[id].pending++;
    touch();
    engine_.post(trf("Checking: {0}", copy.name), [this, copy](JobContext& ctx) {
        const Snapshot snap = takeSnapshot(ctx, copy);
        ctx.ui([this, id = copy.id, snap] {
            applySnapshot(id, snap);
            finishJob(id, true, "");
        });
    });
}

void Controller::checkAll() {
    for (const auto& g : cfg_.games) check(g.id);
}

void Controller::sync(const std::string& id, Mode mode) { syncGame(id, mode); }

void Controller::syncGame(const std::string& id, Mode mode) {
    const GameConfig* g = cfg_.find(id);
    if (!g || !configuredForSync(*g)) return;
    const GameConfig copy = *g;
    const fs::path backupDir = backupDirFor(id);
    const int keep = copy.backupsKeep >= 0 ? copy.backupsKeep : cfg_.app.backupsToKeep;  // propre au jeu, sinon général
    states_[id].pending++;
    states_[id].lastMessage.clear();
    touch();
    const std::string what = mode == Mode::Push   ? trf("Copying to the Switch: {0}", copy.name)
                             : mode == Mode::Pull ? trf("Copying to the PC: {0}", copy.name)
                                                  : trf("Syncing: {0}", copy.name);
    engine_.post(what, [this, copy, backupDir, keep, mode](JobContext& ctx) {
        runSync(ctx, copy, backupDir, keep, mode);
    });
}

void Controller::syncAll(Mode mode) {
    int count = 0;
    for (const auto& g : cfg_.games) {
        if (!configuredForSync(g)) continue;
        syncGame(g.id, mode);
        ++count;
    }
    if (count == 0) addLog(tr("No game is fully set up."));
}

std::string Controller::addGame(const model::NewGame& in, std::string& err) {
    GameConfig g;
    do g.id = newGameId();
    while (cfg_.find(g.id));
    g.name = in.name;
    if (in.official) {
        if (!agent::isHex(in.titleId, 16) || !agent::isHex(in.userId, 32)) {
            err = tr("Choose the game and user on the Switch.");
            return "";
        }
        g.loc.kind = agent::Location::Kind::Official;
        g.loc.titleId = in.titleId;
        g.loc.userId = in.userId;
        g.titleName = in.titleName;
        g.userName = in.userName;
        if (g.name.empty()) g.name = in.titleName;
    } else {
        g.loc.kind = agent::Location::Kind::Sd;
        g.loc.path = agent::normalizeSdPath(in.sdPath);
        if (!agent::checkSdPath(g.loc.path, true, err)) return "";
    }
    fs::path checked;
    if (!checkPcDir(in.pcDir, checked, err)) return "";
    g.pcDir = in.pcDir;
    if (g.name.empty()) g.name = tr("New game");
    cfg_.games.push_back(g);
    saveConfig();
    addLog(trf("Game added: {0}", g.name));
    touch();
    check(g.id);
    if (status_.switchConnected) autoIcon(g.id);
    return g.id;
}

bool Controller::updateGame(const std::string& id, const std::string& key, const std::vector<std::string>& values,
                            std::string& err) {
    GameConfig* g = cfg_.find(id);
    if (!g) {
        err = tr("Game not found");
        return false;
    }
    // Copies de sécurité propres au jeu : "-1" (réglage général) à 100. Possible pendant un
    // transfert : celui en cours garde le nombre qu'il avait au départ.
    if (key == "backups" && values.size() == 1) {
        const std::string& v = values[0];
        const bool number = !v.empty() && v.size() <= 3 &&
                            (v == "-1" || std::all_of(v.begin(), v.end(), [](char ch) { return ch >= '0' && ch <= '9'; }));
        const int n = number ? std::atoi(v.c_str()) : -2;
        if (n < -1 || n > kMaxBackups) {
            err = tr("Invalid number of backups (0 to 100)");
            return false;
        }
        g->backupsKeep = n;
        saveConfig();
        touch();
        return true;
    }
    if (states_[id].pending > 0) {
        err = tr("Wait until this game's transfer is finished");
        return false;
    }
    if (key == "name" && values.size() == 1) {
        std::string name = values[0];
        if (name.empty()) {
            err = tr("The name cannot be empty");
            return false;
        }
        g->name = name;
        saveConfig();
        touch();
        return true;
    }
    if (key == "sd" && values.size() == 1 && g->loc.kind == agent::Location::Kind::Sd) {
        const std::string path = agent::normalizeSdPath(values[0]);
        if (!agent::checkSdPath(path, true, err)) return false;
        g->loc.path = path;
    } else if (key == "title" && values.size() == 4 && g->loc.kind == agent::Location::Kind::Official) {
        if (!agent::isHex(values[0], 16) || !agent::isHex(values[1], 32)) {
            err = tr("Invalid game or user");
            return false;
        }
        g->loc.titleId = values[0];
        g->loc.userId = values[1];
        g->titleName = values[2];
        g->userName = values[3];
    } else if (key == "pc" && values.size() == 1) {
        fs::path checked;
        if (!checkPcDir(values[0], checked, err)) return false;
        g->pcDir = values[0];
    } else {
        err = tr("Unable to apply the change");
        return false;
    }
    gameChanged(id);
    return true;
}

void Controller::gameChanged(const std::string& id) {
    saveConfig();
    GameState& st = states_[id];
    st.pcKnown = st.swKnown = st.swBusy = false;
    st.pcError.clear();
    st.swError.clear();
    st.lastMessage.clear();
    touch();
    check(id);
}

void Controller::removeGame(const std::string& id) {
    auto it = std::find_if(cfg_.games.begin(), cfg_.games.end(), [&](const GameConfig& g) { return g.id == id; });
    if (it == cfg_.games.end()) return;
    addLog(trf("Game removed from the list: {0}", it->name));
    cfg_.games.erase(it);
    states_.erase(id);
    icons_.erase(id);
    std::error_code ec;
    fs::remove(iconFile(id), ec);
    saveConfig();
    touch();
}

void Controller::setHomeMode(const std::string& mode) {
    const std::string m = mode == "cloud" ? "cloud" : "local";
    if (cfg_.app.homeMode == m) return;
    cfg_.app.homeMode = m;
    saveConfig();
}

bool Controller::setSettings(const model::Settings& s, std::string& err) {
    if (s.backupsToKeep < 0 || s.backupsToKeep > 100) {
        err = tr("Invalid number of backups (0 to 100)");
        return false;
    }
    cfg_.app.pcName = s.pcName.empty() ? hostName() : s.pcName.substr(0, 60);
    cfg_.app.backupsToKeep = s.backupsToKeep;
    cfg_.app.confirmOverwrite = s.confirmOverwrite;
    cfg_.app.autoCheck = s.autoCheck;
    cfg_.app.textScale = std::clamp(s.textScale, 0.8f, 1.6f);
    cfg_.app.language = i18n::normalize(s.language);
    i18n::setLanguage(cfg_.app.language);
    engine_.setPcName(cfg_.app.pcName);
    saveConfig();
    touch();
    return true;
}

void Controller::agentList(const std::string& label, proto::Op op, std::vector<std::string> args,
                           ui::RowsCallback cb) {
    if (!status_.switchConnected) {
        later([cb] { cb(false, tr("Switch not connected"), {}); });
        return;
    }
    engine_.post(label, [op, args, cb](JobContext& ctx) {
        proto::Response r;
        std::string err;
        const bool ok = ctx.call(op, args, r, err);
        ctx.ui([cb, ok, r, err] {
            if (!ok) cb(false, err, {});
            else if (!r.ok()) cb(false, r.message, {});
            else cb(true, "", r.rows);
        });
    });
}

void Controller::listSd(const std::string& path, ui::RowsCallback cb) {
    agentList(tr("Reading the SD card"), proto::Op::ListDir, {path}, std::move(cb));
}

void Controller::listProfiles(ui::RowsCallback cb) {
    agentList(tr("Reading users"), proto::Op::ListProfiles, {}, std::move(cb));
}

void Controller::listTitles(const std::string& userId, ui::RowsCallback cb) {
    agentList(tr("Reading the Switch's games"), proto::Op::ListTitles, {userId}, std::move(cb));
}

void Controller::listApps(ui::RowsCallback cb) {
    agentList(tr("Reading installed games and apps"), proto::Op::ListApps, {}, std::move(cb));
}

void Controller::listPc(const std::string& path, bool withImages, ui::RowsCallback cb) {
    ui::Rows rows;
    std::string err;
    const bool ok = listPcRows(path, withImages, rows, err);
    later([cb, ok, err, rows] { cb(ok, err, rows); });
}

// ================================================================= Images

fs::path Controller::iconFile(const std::string& id) const { return iconDir_ / (id + ".rgba"); }

// Version d'une image = empreinte de son contenu (FNV-1a) : la même d'un lancement à l'autre,
// donc la Switch réutilise les images gardées sur sa carte SD au lieu de les redemander.
static uint32_t iconVersion(const Image& image) {
    uint32_t h = 2166136261u;
    auto mix = [&h](uint8_t b) { h = (h ^ b) * 16777619u; };
    for (int v : {image.width, image.height}) {
        for (int i = 0; i < 4; ++i) mix(static_cast<uint8_t>(v >> (8 * i)));
    }
    for (uint8_t b : image.rgba) mix(b);
    return h ? h : 1;  // 0 veut dire « pas d'image »
}

void Controller::loadIcons() {
    for (const auto& g : cfg_.games) {
        Image image;
        if (!loadIcon(iconFile(g.id), image)) continue;
        ui::IconImage& icon = icons_[g.id];
        icon.version = iconVersion(image);
        icon.width = image.width;
        icon.height = image.height;
        icon.rgba = std::move(image.rgba);
    }
}

void Controller::storeIcon(const std::string& id, const Image& image, const std::string& source) {
    GameConfig* g = cfg_.find(id);
    if (!g) return;
    std::string err;
    if (!saveIcon(iconFile(id), image, err)) addLog(trf("Icon of \"{0}\": {1}", g->name, err));
    ui::IconImage& icon = icons_[id];
    icon.width = image.width;
    icon.height = image.height;
    icon.rgba = image.rgba;
    icon.version = iconVersion(image);
    setIconSource(id, source);
}

void Controller::setIconSource(const std::string& id, const std::string& source) {
    if (GameConfig* g = cfg_.find(id)) {
        g->iconSource = source;
        saveConfig();
    }
    touch();
}

const ui::IconImage* Controller::icon(const std::string& id) {
    auto it = icons_.find(id);
    return it == icons_.end() ? nullptr : &it->second;
}

void Controller::setIcon(const std::string& id, const std::string& source, const std::string& value) {
    GameConfig* g = cfg_.find(id);
    if (!g) return;
    if (source == "none") {
        icons_.erase(id);
        std::error_code ec;
        fs::remove(iconFile(id), ec);
        setIconSource(id, "none");
    } else if (source == "file") {
        Image image;
        std::string err;
        if (!decodeImageFile(pathFromUtf8(value), kIconSize, image, err)) {
            states_[id].lastMessage = trf("Icon: {0}", err);
            states_[id].lastOk = false;
            touch();
            return;
        }
        storeIcon(id, image, "file");
    } else if (source == "title" || source == "nro") {
        fetchIcon(id, source, value, source + ":" + value);
    } else if (source == "auto") {
        autoIcon(id);
    }
}

void Controller::fetchIcon(const std::string& id, const std::string& kind, const std::string& arg,
                           const std::string& source) {
    if (!status_.switchConnected) {
        states_[id].lastMessage = tr("Icon: connect the Switch first");
        states_[id].lastOk = false;
        touch();
        return;
    }
    engine_.post(tr("Reading the icon"), [this, id, kind, arg, source](JobContext& ctx) {
        proto::Response r;
        std::string jpeg;
        std::string err;
        bool ok = ctx.callBlob(proto::Op::GetIcon, {kind, arg}, r, jpeg, err);
        if (ok && !r.ok()) {
            ok = false;
            err = r.message;
        }
        Image image;
        if (ok && !decodeImage(jpeg, kIconSize, image, err)) ok = false;
        ctx.ui([this, id, ok, image, err, source] {
            if (ok) {
                storeIcon(id, image, source);
            } else if (states_.count(id)) {
                states_[id].lastMessage = trf("Icon: {0}", err);
                states_[id].lastOk = false;
                touch();
            }
        });
    });
}

void Controller::autoIcon(const std::string& id) {
    const GameConfig* g = cfg_.find(id);
    if (!g || !status_.switchConnected || !g->switchConfigured()) return;
    const GameConfig copy = *g;
    engine_.post(trf("Looking for the icon: {0}", copy.name), [this, copy](JobContext& ctx) {
        std::string jpeg;
        auto tryIcon = [&](const std::string& kind, const std::string& arg) {
            proto::Response r;
            std::string blob;
            std::string err;
            if (!ctx.callBlob(proto::Op::GetIcon, {kind, arg}, r, blob, err) || !r.ok() || blob.empty()) return false;
            jpeg = blob;
            return true;
        };
        bool found = false;
        std::string err;
        if (copy.loc.kind == agent::Location::Kind::Official) {
            found = tryIcon("title", copy.loc.titleId);
        } else {
            // 1. Homebrew installé sur l'écran d'accueil (forwarder) avec le même nom.
            proto::Response apps;
            if (ctx.call(proto::Op::ListApps, {}, apps, err) && apps.ok()) {
                for (const auto& row : apps.rows) {
                    if (row.size() >= 2 && namesMatch(row[1], copy.name) && tryIcon("title", row[0])) {
                        found = true;
                        break;
                    }
                }
            }
            // 2. Fichier .nro rangé avec la save : sdmc:/switch/<jeu>/...
            const std::string folder = switchFolderOf(copy.loc.path);
            if (!found && !folder.empty() && !ctx.lost()) {
                proto::Response list;
                const std::string dir = "sdmc:/switch/" + folder;
                if (ctx.call(proto::Op::ListDir, {dir}, list, err) && list.ok()) {
                    std::vector<std::string> nros;
                    for (const auto& row : list.rows) {
                        if (row.size() >= 2 && row[1] == "f" && endsWithNro(row[0])) nros.push_back(row[0]);
                    }
                    std::stable_sort(nros.begin(), nros.end(), [&](const std::string& a, const std::string& b) {
                        return namesMatch(a.substr(0, a.size() - 4), folder) &&
                               !namesMatch(b.substr(0, b.size() - 4), folder);
                    });
                    for (const auto& nro : nros) {
                        if (tryIcon("nro", dir + "/" + nro)) {
                            found = true;
                            break;
                        }
                    }
                }
                if (!found && !ctx.lost()) found = tryIcon("nro", "sdmc:/switch/" + folder + ".nro");
            }
        }
        Image image;
        if (found && !decodeImage(jpeg, kIconSize, image, err)) found = false;
        ctx.ui([this, id = copy.id, found, image] {
            if (found) storeIcon(id, image, "auto");
            else setIconSource(id, "auto-none");
        });
    });
}

// ================================================================= Dossiers du PC

bool Controller::listPcRows(const std::string& path, bool withImages, ui::Rows& rows, std::string& err) {
    rows.clear();
    if (path.empty()) {
#ifdef _WIN32
        struct Place {
            const KNOWNFOLDERID* id;
            const char* label;
        };
        const Place places[] = {
            {&FOLDERID_Desktop, N_("Desktop")},
            {&FOLDERID_Documents, N_("Documents")},
            {&FOLDERID_Downloads, N_("Downloads")},
            {&FOLDERID_SavedGames, N_("Saved Games")},
            {&FOLDERID_RoamingAppData, "AppData\\Roaming"},
            {&FOLDERID_LocalAppData, "AppData\\Local"},
            {&FOLDERID_Profile, N_("Home folder")},
        };
        for (const auto& place : places) {
            PWSTR raw = nullptr;
            if (SUCCEEDED(SHGetKnownFolderPath(*place.id, 0, nullptr, &raw)) && raw) {
                rows.push_back({tr(place.label), pathToUtf8(fs::path(raw)), "place"});
            }
            if (raw) CoTaskMemFree(raw);
        }
        const DWORD drives = GetLogicalDrives();
        for (int i = 0; i < 26; ++i) {
            if (!(drives & (1u << i))) continue;
            const std::string root = std::string(1, static_cast<char>('A' + i)) + ":\\";
            const UINT type = GetDriveTypeA(root.c_str());
            if (type == DRIVE_FIXED || type == DRIVE_REMOVABLE) rows.push_back({trf("Drive {0}", root), root, "drive"});
        }
#else
        const char* home = std::getenv("HOME");
        if (home) rows.push_back({tr("Home folder"), home, "place"});
        rows.push_back({"/", "/", "drive"});
#endif
        return true;
    }
    const fs::path dir = pathFromUtf8(path);
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) {
        err = trf("Folder not found: {0}", path);
        return false;
    }
    std::vector<std::pair<std::string, std::string>> dirs;
    std::vector<std::pair<std::string, std::string>> images;
    for (fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end;
         it.increment(ec)) {
        std::error_code e2;
        const std::string name = pathToUtf8(it->path().filename());
        if (!it->is_directory(e2)) {
            if (!withImages || !it->is_regular_file(e2)) continue;
            std::string ext = pathToUtf8(it->path().extension());
            for (auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp" || ext == ".gif") {
                if (images.size() < 3000) images.push_back({name, pathToUtf8(it->path())});
            }
            continue;
        }
        if (name.empty() || name[0] == '$') continue;
#ifdef _WIN32
        const DWORD attr = GetFileAttributesW(it->path().c_str());
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_SYSTEM)) continue;
#endif
        dirs.push_back({name, pathToUtf8(it->path())});
        if (dirs.size() >= 3000) break;
    }
    std::sort(dirs.begin(), dirs.end(), [](const auto& a, const auto& b) {
        std::string x = a.first, y = b.first;
        for (auto& c : x) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        for (auto& c : y) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return x < y;
    });
    std::sort(images.begin(), images.end());
    for (const auto& d : dirs) rows.push_back({d.first, d.second, "dir"});
    for (const auto& f : images) rows.push_back({f.first, f.second, "image"});
    return true;
}

// ================================================================= Travaux (thread réseau)

Controller::Snapshot Controller::takeSnapshot(JobContext& ctx, const GameConfig& game) {
    Snapshot s;
    if (game.pcConfigured()) s.pcKnown = describePc(game.pcDir, s.pc, s.pcError);
    if (game.switchConfigured() && ctx.connected() && !ctx.lost()) {
        std::string err;
        s.swKnown = describeSwitch(ctx, game.loc, s.sw, s.swBusy, err);
        if (!s.swKnown && !s.swBusy && !ctx.lost()) s.swError = err;
    }
    return s;
}

void Controller::runSync(JobContext& ctx, const GameConfig& game, const fs::path& backupDir, int keep, Mode mode) {
    std::string from;  // origine de la save copiée
    auto finish = [&](bool ok, const std::string& message, const Snapshot* snap, const std::string& newHash) {
        ctx.log(game.name + " : " + message);
        const bool hasSnap = snap != nullptr;
        const Snapshot copy = hasSnap ? *snap : Snapshot();
        ctx.ui([this, id = game.id, ok, message, hasSnap, copy, newHash, from] {
            if (!newHash.empty()) recordSync(id, newHash, from);
            if (hasSnap) applySnapshot(id, copy);
            finishJob(id, ok, message);
        });
    };

    if (!ctx.connected()) return finish(false, tr("Switch not connected"), nullptr, "");
    const Snapshot before = takeSnapshot(ctx, game);
    if (ctx.lost()) return finish(false, tr("Connection to the Switch lost"), nullptr, "");
    if (!before.pcError.empty()) return finish(false, trf("PC: {0}", before.pcError), &before, "");
    if (before.swBusy) return finish(false, tr("The game is running on the Switch: close it (HOME, then X)."), &before, "");
    if (!before.swError.empty()) return finish(false, trf("Switch: {0}", before.swError), &before, "");

    GameState probe;
    probe.pcKnown = before.pcKnown;
    probe.pc = before.pc;
    probe.swKnown = before.swKnown;
    probe.sw = before.sw;
    const Verdict v = verdictOf(game, probe);

    bool nothingOk = false;
    std::string why;
    const SyncAction action = decideSync(mode, v, before.pc.exists, before.sw.exists, nothingOk, why);
    if (action == SyncAction::Nothing) return finish(nothingOk, why, &before, "");
    const bool push = action == SyncAction::Push;

    std::string hash;
    std::string note;
    std::string err;
    const bool ok = push ? pushToSwitch(ctx, game, hash, note, err) : pullToPc(ctx, game, backupDir, keep, hash, note, err);
    const Snapshot after = takeSnapshot(ctx, game);
    if (!ok) {
        return finish(false, push ? trf("Copy to the Switch failed: {0}", err) : trf("Copy to the PC failed: {0}", err),
                      &after, "");
    }
    from = push ? "pc" : "switch";
    std::string message = push ? tr("Copied to the Switch.") : tr("Copied to the PC.");
    if (!note.empty()) message += " " + note;
    if (after.swKnown && after.pcKnown && after.sw.hashHex != after.pc.hashHex) {
        message += " ";
        message += tr("Warning: the two saves still differ, please check them.");
    }
    finish(true, message, &after, hash);
}

// ================================================================= Retours (thread de l'interface)

void Controller::applySnapshot(const std::string& id, const Snapshot& snap) {
    GameState& st = states_[id];
    st.pcKnown = snap.pcKnown;
    st.pc = snap.pc;
    st.pcError = snap.pcError;
    st.swKnown = snap.swKnown;
    st.sw = snap.sw;
    st.swError = snap.swError;
    st.swBusy = snap.swBusy;
    touch();

    // Identiques des deux côtés : c'est la nouvelle référence.
    GameConfig* g = cfg_.find(id);
    if (g && verdictOf(*g, st) == Verdict::UpToDate && st.sw.exists && g->lastHash != st.sw.hashHex) {
        g->lastHash = st.sw.hashHex;
        saveConfig();
    }
}

void Controller::finishJob(const std::string& id, bool ok, const std::string& message) {
    auto it = states_.find(id);
    if (it == states_.end()) return;
    if (it->second.pending > 0) it->second.pending--;
    if (!message.empty()) {
        it->second.lastMessage = message;
        it->second.lastOk = ok;
    }
    touch();
}

void Controller::recordSync(const std::string& id, const std::string& hash, const std::string& from) {
    GameConfig* g = cfg_.find(id);
    if (!g) return;
    g->lastHash = hash;
    g->lastSync = nowText();
    g->lastFrom = from;
    saveConfig();
    touch();
}

}  // namespace sb::pc
