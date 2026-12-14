#include "console_app.hpp"

#include <algorithm>
#include <cstdlib>
#include <sstream>

#include "i18n.hpp"

namespace sb::compact {

using remote::KnownPc;
using remote::RemoteModel;
using remote::link::Outcome;
using remote::link::Plan;
using remote::link::quoted;
using remote::link::trim;

namespace {

const char* const kLastIpFile = "last_ip.txt";
const char* const kSettingsFile = "settings.txt";
const char* const kIdentityFile = "device_id.txt";
const char* const kPcsFile = "pcs.txt";
const char* const kCacheFile = "offline.txt";
constexpr int kMaxBackups = 50;

}  // namespace

ConsoleApp::ConsoleApp(Host& host, const AppOptions& options)
    : host_(host), options_(options), local_(host.backend()) {
    mainThread_ = std::this_thread::get_id();
    drive_ = std::make_unique<remote::DriveModel>(host_);
    drive_->setLog([this](const std::string& text) { log(text); });
    local_.onLog = [this](const std::string& text) { log(text); };
    hooks_.log = [this](const std::string& text) { log(text); };
    hooks_.progress = [this](const std::string& label) { return progressFor(label); };
}

ConsoleApp::~ConsoleApp() {
    inTransfer_ = false;
    drive_->stop();  // copie avec Google Drive annulée, sans rien laisser à moitié
    if (worker_.valid()) worker_.get();
    disconnect();
    for (auto& pc : pcs_) crypto::wipe(pc.key.data(), pc.key.size());
}

bool ConsoleApp::start() {
    loadIdentity();
    std::string text = host_.loadText(kPcsFile);
    pcs_ = remote::link::parsePcs(text);
    if (!text.empty()) crypto::wipe(&text[0], text.size());
    lastIp_ = trim(host_.loadText(kLastIpFile));
    loadSettings();
    loadCache();
    return !me_.id.empty();
}

ui::Model& ConsoleApp::model() {
    if (view_ == View::Cloud) return *drive_;
    return local_;
}

uint64_t ConsoleApp::changes() const {
    return changes_ + local_.stateVersion() + local_.status().done + drive_->status().revision + drive_->status().done;
}

void ConsoleApp::log(const std::string& text) {
    log_.push_back(remote::link::nowHms() + "  " + text);
    while (log_.size() > 100) log_.pop_front();
    ++changes_;
}

// ================================================================= Modes

void ConsoleApp::choose(View mode) {
    if (mode == View::Home) return goHome();
    if (mode != lastMode_) {
        lastMode_ = mode;
        saveSettings();  // carte SD écrite seulement si le choix change
    }
    view_ = mode;
    gameBackupsSeen_ = ~uint64_t{0};  // copies par jeu : d'après la liste de ce mode
    cartridge_ = host_.cartridge();
    ++changes_;
    if (mode == View::Cloud) {
        remote::DriveOptions o;
        o.http = options_.http;
        o.client = options_.googleClient;
        drive_->start(o);
        drive_->setBackupsToKeep(backups_);
        drive_->tick();
        drive_->activate();
        return;
    }
    if (!pcs_.empty()) {
        autoRetry_ = true;  // PC associé : on s'y connecte tout seul
        failures_ = 0;
        nextRetry_ = Clock::now();
    }
}

void ConsoleApp::goHome() {
    if (view_ == View::Cloud) {
        drive_->stop();  // rien ne tourne avec Google Drive à l'accueil ni en mode local
    } else if (view_ == View::Local) {
        if (inTransfer_) return;
        autoRetry_ = false;
        disconnect(tr("Back to the home screen: disconnected from the PC"));
    }
    view_ = View::Home;
    ++changes_;
}

// ================================================================= Identité et PC associés

void ConsoleApp::loadIdentity() {
    me_.name = host_.deviceName();
    me_.id = trim(host_.loadText(kIdentityFile));
    if (secure::isValidId(me_.id)) return;
    me_.id = secure::newId();
    if (!me_.id.empty()) host_.saveText(kIdentityFile, me_.id + "\n");
}

void ConsoleApp::savePcs() {
    std::string text = remote::link::formatPcs(pcs_);
    host_.saveText(kPcsFile, text);
    crypto::wipe(&text[0], text.size());
}

void ConsoleApp::rememberPc(const KnownPc& pc) {
    auto it = std::find_if(pcs_.begin(), pcs_.end(), [&](const KnownPc& p) { return p.id == pc.id; });
    if (it == pcs_.end()) {
        pcs_.insert(pcs_.begin(), pc);  // le plus récent en premier
    } else {
        if (it->name == pc.name && it->ip == pc.ip && it->key == pc.key) return;
        *it = pc;
    }
    savePcs();
}

void ConsoleApp::forgetPc(const std::string& id) {
    const size_t before = pcs_.size();
    pcs_.erase(std::remove_if(pcs_.begin(), pcs_.end(), [&](const KnownPc& p) { return p.id == id; }), pcs_.end());
    if (pcs_.size() != before) savePcs();
}

const KnownPc* ConsoleApp::knownPc() const {
    for (const auto& pc : pcs_) {
        if (pc.ip == lastIp_) return &pc;
    }
    return pcs_.empty() ? nullptr : &pcs_.front();
}

int ConsoleApp::retryIn() const {
    if (!autoRetry_ || connected() || connecting() || pcs_.empty()) return -1;
    const auto left = std::chrono::duration_cast<std::chrono::seconds>(nextRetry_ - Clock::now()).count();
    return static_cast<int>(std::max<long long>(0, left + 1));
}

// ================================================================= Connexion

void ConsoleApp::launch(const Plan& plan) {
    if (worker_.valid()) return;
    workerPlan_ = plan;
    if (plan.manual) connectError_.clear();
    ++changes_;
    auto snap = std::make_shared<remote::link::Snapshot>();
    snap->me = me_;
    snap->pcs = pcs_;
    snap->options = {options_.ports, options_.connectTimeoutMs, options_.discoveryMs, true, options_.switchPort};
    if (plan.discover) snap->broadcast = host_.broadcastTargets();
    try {
        worker_ = std::async(std::launch::async, [plan, snap] { return remote::link::attempt(plan, *snap); });
    } catch (const std::exception&) {
        handle(remote::link::attempt(plan, *snap), plan);  // pas de fil disponible : on le fait ici
    }
}

Plan ConsoleApp::autoPlan() const {
    Plan p;
    p.discover = true;  // l'adresse du PC a pu changer
    if (!lastIp_.empty()) p.ips.push_back(lastIp_);
    for (const auto& pc : pcs_) {
        if (!pc.ip.empty() && std::find(p.ips.begin(), p.ips.end(), pc.ip) == p.ips.end()) p.ips.push_back(pc.ip);
    }
    return p;
}

void ConsoleApp::reconnect() {
    failures_ = 0;
    Plan p = autoPlan();
    p.manual = true;
    launch(p);
}

void ConsoleApp::search() {
    Plan p;
    p.discover = true;
    p.allowPairing = true;
    p.manual = true;
    launch(p);
}

void ConsoleApp::enterIp() {
    if (worker_.valid() || inTransfer_) return;
    std::string ip;
    if (!host_.askIp(remote::link::ipPrefill(lastIp_, host_.broadcastTargets()), ip)) return;
    ip = trim(ip);
    if (ip.empty()) return;
    ++changes_;
    if (!net::isLocalAddress(ip)) {
        connectError_ = trf("{0} is not a local network address.", ip);
        return;
    }
    if (connected()) disconnect(tr("Switching PCs"));
    Plan p;
    p.ips = {ip};
    p.discover = true;  // rien à cette adresse : le PC répond peut-être à la recherche, sur une autre
    p.allowPairing = true;
    p.manual = true;
    launch(p);
}

void ConsoleApp::handle(Outcome outcome, const Plan& plan) {
    ++changes_;
    for (const auto& line : outcome.log) log(line);
    switch (outcome.kind) {
        case Outcome::Kind::Connected: {
            agent_ = std::move(outcome.agent);
            local_.attach(std::move(outcome.control));
            pcName_ = outcome.server.name;
            pcIp_ = outcome.ip;
            connectError_.clear();
            lastLogged_.clear();
            failures_ = 0;
            autoRetry_ = true;
            KnownPc pc{outcome.server.id, outcome.server.name, outcome.ip, {}};
            for (const auto& known : pcs_) {
                if (known.id == pc.id) pc.key = known.key;
            }
            rememberPc(pc);
            crypto::wipe(pc.key.data(), pc.key.size());
            if (outcome.ip != lastIp_) {
                host_.saveText(kLastIpFile, outcome.ip + "\n");
                lastIp_ = outcome.ip;
            }
            host_.setKeepAwake(true);
            log(trf("Connected to {0} ({1}), encrypted connection", outcome.server.name, outcome.ip));
            return;
        }
        case Outcome::Kind::NeedCode:
            enterCode(outcome);
            return;
        case Outcome::Kind::Forgotten:
            forgetPc(outcome.server.id);
            connectError_ = trf("{0} has unpaired this Switch. Enter the PC's IP address to pair it again.",
                                quoted(outcome.server.name));
            log(connectError_);
            autoRetry_ = !pcs_.empty();
            failures_ = 0;
            nextRetry_ = Clock::now() + std::chrono::milliseconds(options_.retryMs);
            return;
        case Outcome::Kind::Failed:
            connectError_ = host_.networkProblem();
            if (connectError_.empty()) connectError_ = outcome.error.empty() ? std::string(tr("PC not found.")) : outcome.error;
            if (plan.manual || connectError_ != lastLogged_) log(connectError_);
            lastLogged_ = connectError_;
            ++failures_;
            // Quelques essais rapprochés, puis plus espacés (le PC est peut-être éteint).
            nextRetry_ = Clock::now() + std::chrono::milliseconds(failures_ <= 5 ? options_.retryMs : options_.retryMs * 3);
            return;
    }
}

void ConsoleApp::enterCode(Outcome& outcome) {
    const std::string pcName = outcome.server.name;
    log(trf("Pairing with {0} ({1}): enter the code shown on the PC", quoted(pcName), outcome.ip));
    std::string header = trf("Enter the code shown on {0}", quoted(pcName));
    for (;;) {
        std::string typed, err;
        if (!host_.askCode(header, tr("6-digit code"), typed)) {
            connectError_ = tr("Pairing cancelled.");
            log(connectError_);
            return;  // la connexion se ferme : le PC retire son code de l'écran
        }
        const int r = outcome.pairing->finishClient(*outcome.control, typed, err);
        if (r == 1) {
            rememberPc({outcome.server.id, pcName, outcome.ip, outcome.pairing->key()});
            log(trf("PC paired: {0}", pcName));
            autoRetry_ = true;
            failures_ = 0;
            outcome.control.reset();
            Plan p;
            p.ips = {outcome.ip};
            p.manual = true;
            launch(p);
            return;
        }
        if (r == 0) {
            header = err + " " + trf("Enter the code shown on {0}", quoted(pcName)) + ".";
            continue;
        }
        connectError_ = trf("Pairing failed: {0}", err);
        log(connectError_);
        return;
    }
}

void ConsoleApp::disconnect(const std::string& why) {
    if (inTransfer_) return;  // jamais au milieu d'un transfert
    const bool was = agent_ != nullptr || local_.attached();
    agent_.reset();
    local_.detach();
    local_.setLocalActivity(false, "", 0, 0);
    if (!was) return;
    ++changes_;
    saveCache(true);  // date du dernier état connu
    host_.setKeepAwake(false);
    if (!why.empty()) log(why);
    failures_ = 0;
    nextRetry_ = Clock::now() + std::chrono::milliseconds(500);  // reconnexion presque tout de suite
}

void ConsoleApp::onResume() {
    checkResume_ = true;
    if (!connected()) {
        failures_ = 0;
        nextRetry_ = std::min(nextRetry_, Clock::now() + std::chrono::milliseconds(1500));  // le temps que le Wi-Fi revienne
    }
}

// ================================================================= Copies

bool ConsoleApp::copying() const {
    return inTransfer_ || (connected() && local_.status().busy) || drive_->transferring();
}

bool ConsoleApp::restoreBackup(const Host::BackupSet& set, const std::string& copy, std::string& note,
                               std::string& err) {
    // Une copie avec Google Drive utilise les saves en ce moment : jamais deux à la fois.
    const std::unique_lock<std::mutex> lock = drive_->tryLockBackend();
    if (!lock.owns_lock()) {
        err = tr("Transfer in progress, please wait.");
        return false;
    }
    if (host_.backend().isBusy(set.loc)) {
        err = set.loc.card ? agent::busyText(set.loc) : std::string(tr("Close the game completely (HOME, then X), then try again."));
        return false;
    }
    const bool ok = host_.restoreBackup(set, copy, note, err);
    local_.setLocalActivity(false, "", 0, 0);
    ++changes_;
    return ok;
}

Progress ConsoleApp::progressFor(const std::string& label) {
    // Copie faite par le fil du mode Google Drive : jamais de dessin hors du fil principal.
    if (std::this_thread::get_id() != mainThread_ && drive_->onDriveThread()) return drive_->progressFor(label);
    local_.setLocalActivity(true, label, 0, 0);
    return [this, label](uint64_t done, uint64_t total) {
        const auto now = Clock::now();
        if (now - lastRender_ < std::chrono::milliseconds(100)) return;
        lastRender_ = now;
        local_.setLocalActivity(true, label, done, total);
        host_.renderFrame();
    };
}

// ================================================================= Boucle

void ConsoleApp::update() {
    if (view_ == View::Cloud) drive_->tick();
    if (worker_.valid() && worker_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const Plan plan = workerPlan_;
        Outcome outcome = worker_.get();
        // Revenu à l'accueil pendant la tentative : la connexion est refermée sans suite.
        if (view_ == View::Local) handle(std::move(outcome), plan);
    }
    // Retour de veille : la liaison a pu mourir sans prévenir.
    if (checkResume_) {
        checkResume_ = false;
        if (connected() && !local_.checkAlive(2500)) {
            local_.takeLost();
            disconnect(tr("Connection lost during sleep mode: reconnecting…"));
        }
    }
    local_.service();
    if (local_.takeLost()) disconnect(tr("Connection to the PC lost"));
    // Le PC ne voit plus notre liaison de transfert (coupée pendant la veille) : on la refait.
    if (connected() && local_.online() && !local_.status().switchConnected) {
        const auto now = Clock::now();
        if (agentMissingSince_ == Clock::time_point{}) agentMissingSince_ = now;
        if (now - agentMissingSince_ > std::chrono::seconds(6)) {
            agentMissingSince_ = {};
            disconnect(tr("Transfer connection lost: reconnecting…"));
        }
    } else {
        agentMissingSince_ = {};
    }
    syncLanguage();
    syncGameBackups();
    watchCartridge();
    // Dernier état connu : écrit au plus toutes les 5 s, et seulement s'il a changé.
    if (local_.online() && local_.stateVersion() != cacheSeen_ && Clock::now() >= nextCacheCheck_) {
        cacheSeen_ = local_.stateVersion();
        nextCacheCheck_ = Clock::now() + std::chrono::seconds(5);
        saveCache(false);
    }
    if (view_ == View::Local && autoRetry_ && !connected() && !worker_.valid() && !pcs_.empty() &&
        Clock::now() >= nextRetry_) {
        launch(autoPlan());
    }
    serveRequests();
}

// Requêtes du PC (lecture, écriture des saves...).
void ConsoleApp::serveRequests() {
    for (int n = 0; n < 8 && agent_; ++n) {
        if (!agent_->waitReadable(0)) break;
        proto::Request req;
        if (!proto::recvRequest(*agent_, req)) {
            disconnect(tr("Connection to the PC lost"));
            break;
        }
        inTransfer_ = true;
        const bool keep = agent::handleRequest(*agent_, host_.backend(), req, hooks_);
        inTransfer_ = false;
        local_.setLocalActivity(false, "", 0, 0);
        ++changes_;
        if (!keep) {
            disconnect(req.op == proto::Op::Bye ? tr("The PC closed the connection") : tr("Connection to the PC lost"));
            break;
        }
    }
}

// ================================================================= Réglages

void ConsoleApp::loadSettings() {
    std::istringstream in(host_.loadText(kSettingsFile));
    std::string line;
    while (std::getline(in, line)) {
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trim(line.substr(0, eq));
        const std::string value = trim(line.substr(eq + 1));
        if (key == "backups_keep") backups_ = std::clamp(std::atoi(value.c_str()), 0, kMaxBackups);
        else if (key == "lang") lang_ = i18n::normalize(value);
        else if (key == "lang_pending") langPending_ = value == "1";
        else if (key == "mode") lastMode_ = value == "cloud" ? View::Cloud : View::Local;
    }
    host_.setBackupsToKeep(backups_);
    i18n::setLanguage(lang_);
}

void ConsoleApp::saveSettings() {
    const std::string text = "backups_keep=" + std::to_string(backups_) + "\nlang=" + lang_ +
                             "\nlang_pending=" + (langPending_ ? "1" : "0") +
                             "\nmode=" + (lastMode_ == View::Cloud ? "cloud" : "local") + "\n";
    if (!host_.saveText(kSettingsFile, text)) log(tr("Setting not saved to the SD card"));
}

void ConsoleApp::setBackupsToKeep(int n) {
    backups_ = std::clamp(n, 0, kMaxBackups);
    host_.setBackupsToKeep(backups_);
    drive_->setBackupsToKeep(backups_);
    saveSettings();
    ++changes_;
}

void ConsoleApp::setLanguage(const std::string& code) {
    lang_ = i18n::normalize(code);
    i18n::setLanguage(lang_);
    langPending_ = true;
    saveSettings();
    ++changes_;
}

// Langue commune aux deux apps : celle choisie ici part vers le PC ; sinon on suit celle du PC.
void ConsoleApp::syncLanguage() {
    if (!local_.online()) return;
    if (langPending_) {
        model::Settings next = local_.settings();
        next.language = lang_;
        std::string err;
        local_.setSettings(next, err);  // refusée : celle du PC s'applique au tour suivant
        langPending_ = false;
        saveSettings();
        return;
    }
    const std::string pcLang = i18n::normalize(local_.settings().language);
    if (pcLang == lang_) return;
    lang_ = pcLang;
    i18n::setLanguage(lang_);
    saveSettings();
    ++changes_;
}

// Nombre de copies propre à certains jeux : la console l'applique à ses propres copies, rangées par
// emplacement de save. D'après la liste du mode affiché (chaque mode a la sienne).
void ConsoleApp::syncGameBackups() {
    std::map<std::string, int> byLocation;
    if (view_ == View::Cloud) {
        if (drive_->status().revision == gameBackupsSeen_) return;
        gameBackupsSeen_ = drive_->status().revision;
        byLocation = drive_->gameBackups();
    } else {
        if (local_.stateVersion() == gameBackupsSeen_) return;
        gameBackupsSeen_ = local_.stateVersion();
        for (const auto& g : local_.games()) {
            if (g.backupsKeep < 0) continue;
            agent::Location loc;
            if (g.platform == Platform::Ctr) {
                loc.kind = agent::Location::Kind::Ctr;
                loc.titleId = g.titleId;
                loc.card = g.card;
            } else if (g.platform == Platform::Nds) {
                loc.kind = agent::Location::Kind::Nds;
                loc.path = g.sdPath;
            }
            if (loc.complete()) byLocation[loc.key()] = std::min(g.backupsKeep, 100);
        }
    }
    if (byLocation == gameBackups_) return;
    gameBackups_ = std::move(byLocation);
    host_.setGameBackups(gameBackups_);
}

// Cartouche insérée ou retirée : les jeux qu'elle concerne sont vérifiés de nouveau.
void ConsoleApp::watchCartridge() {
    if (view_ == View::Home || copying() || Clock::now() < nextCartridge_) return;
    nextCartridge_ = Clock::now() + std::chrono::milliseconds(500);
    const std::string now = host_.cartridge();
    if (now == cartridge_) return;
    const std::string before = cartridge_;
    cartridge_ = now;
    ++changes_;
    ui::Model& m = model();
    if (!m.online()) return;
    std::vector<std::string> ids;
    for (const auto& g : m.games()) {
        if (g.card && !g.driveOnly && (g.titleId == before || g.titleId == now)) ids.push_back(g.id);
    }
    for (const auto& id : ids) m.check(id);
}

// ================================================================= Hors ligne (carte SD)

void ConsoleApp::loadCache() {
    using remote::link::iconFile;
    local_.saveIcon = [this](const std::string& id, const ui::IconImage& image) {
        const std::string name = iconFile(id);
        if (!name.empty()) host_.saveText(name, RemoteModel::encodeIcon(image));
    };
    local_.loadIcon = [this](const std::string& id, ui::IconImage& image) {
        const std::string name = iconFile(id);
        return !name.empty() && RemoteModel::decodeIcon(host_.loadText(name), image);
    };
    if (local_.importCache(host_.loadText(kCacheFile))) {
        cacheContent_ = local_.exportCache(true);
        for (const auto& g : local_.games()) cachedIds_.insert(g.id);
    }
}

void ConsoleApp::saveCache(bool force) {
    if (!local_.hasState()) return;
    const std::string content = local_.exportCache(true);
    if (!force && content == cacheContent_) return;
    if (!host_.saveText(kCacheFile, local_.exportCache())) return;  // réessayé au prochain changement
    cacheContent_ = content;
    std::set<std::string> ids;
    for (const auto& g : local_.games()) ids.insert(g.id);
    for (const auto& id : cachedIds_) {
        const std::string name = remote::link::iconFile(id);
        if (!ids.count(id) && !name.empty()) host_.removeFile(name);
    }
    cachedIds_ = std::move(ids);
}

}  // namespace sb::compact
