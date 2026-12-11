#include "switch_app.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <ctime>
#include <sstream>

#include "google_page.hpp"
#include "i18n.hpp"
#include "sound.hpp"
#include "widgets.hpp"

namespace sb::remote {
namespace {

using Clock = std::chrono::steady_clock;

const char* const kLastIpFile = "last_ip.txt";
const char* const kSettingsFile = "settings.txt";  // réglages propres à la Switch
const char* const kIdentityFile = "device_id.txt";
const char* const kPcsFile = "pcs.txt";
const char* const kCacheFile = "offline.txt";  // dernier état connu (affiché hors ligne)

// Image gardée d'un jeu : "icon_<id>.rgba" ("" si l'id ne convient pas à un nom de fichier).
std::string iconFile(const std::string& id) {
    if (id.empty() || id.size() > 32) return "";
    for (unsigned char c : id) {
        if (!std::isalnum(c)) return "";
    }
    return "icon_" + id + ".rgba";
}

std::string nowHms() {
    const std::time_t now = std::time(nullptr);
    const std::tm* local = std::localtime(&now);
    char buf[16] = {};
    if (local) std::strftime(buf, sizeof(buf), "%H:%M:%S", local);
    return buf;
}

std::string trim(const std::string& text) {
    const size_t a = text.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    const size_t b = text.find_last_not_of(" \t\r\n");
    return text.substr(a, b - a + 1);
}

// Une valeur par champ, séparés par des tabulations.
std::string field(std::string text) {
    for (auto& c : text) {
        if (c == '\t' || c == '\n' || c == '\r') c = ' ';
    }
    return text;
}

std::string quoted(const std::string& name) { return name.empty() ? std::string(tr("the PC")) : trf("\"{0}\"", name); }

}  // namespace

SwitchApp::Snapshot::~Snapshot() {
    for (auto& pc : pcs) crypto::wipe(pc.key.data(), pc.key.size());
}

SwitchApp::SwitchApp(SwitchHost& host, const SwitchAppOptions& options)
    : host_(host), options_(options), model_(host.backend()) {
    mainThread_ = std::this_thread::get_id();
    screens_ = std::make_unique<ui::Screens>(model_, host_);
    screens_->setVersion(options_.version);
    // Mode Google Drive : sa propre liste de jeux et ses propres écrans (démarré en y entrant).
    drive_ = std::make_unique<DriveModel>(host_);
    drive_->setLog([this](const std::string& text) { log(text); });
    driveScreens_ = std::make_unique<ui::Screens>(*drive_, host_);
    driveScreens_->setVersion(options_.version);
    driveScreens_->setCloud(true);
    home_ = std::make_unique<ui::Home>(host_);
    home_->setVersion(options_.version);
    model_.onLog = [this](const std::string& text) { log(text); };
    hooks_.log = [this](const std::string& text) { log(text); };
    hooks_.progress = [this](const std::string& label) { return progressFor(label); };
}

SwitchApp::~SwitchApp() {
    inTransfer_ = false;
    if (drive_) drive_->stop();  // copie avec Google Drive annulée, sans rien laisser à moitié
    if (worker_.valid()) worker_.get();  // tentative en cours : on attend sa fin (quelques secondes au plus)
    disconnect();
    home_.reset();
    driveScreens_.reset();
    screens_.reset();
    drive_.reset();
    for (auto& pc : pcs_) crypto::wipe(pc.key.data(), pc.key.size());
}

bool SwitchApp::start() {
    std::vector<ui::ExtraPage> pages;
    pages.push_back({"connect", N_("PC connection"), ui::Glyph::Connect, [this] { drawConnectPage(); }, false});
    for (auto& page : hostPages_) pages.push_back(page);
    pages.push_back({"log", N_("Log"), ui::Glyph::Log, [this] { drawLogPage(); }, true});
    screens_->setExtras(std::move(pages));
    // Mode Google Drive : compte Google (pas de navigateur ici : le code se tape sur un téléphone
    // ou un ordinateur), pages de la console (copies de sécurité), journal.
    std::vector<ui::ExtraPage> drivePages;
    drivePages.push_back({"google", N_("Google account"), ui::Glyph::Cloud,
                          [this] { ui::drawGooglePage(*drive_, *driveScreens_, nullptr, nullptr); }, false});
    for (auto& page : hostPages_) drivePages.push_back(page);
    drivePages.push_back({"log", N_("Log"), ui::Glyph::Log, [this] { drawLogPage(); }, true});
    driveScreens_->setExtras(std::move(drivePages));

    loadIdentity();
    loadPcs();
    lastIp_ = trim(host_.loadText(kLastIpFile));
    loadSwitchSettings();
    loadCache();
    // Jeux déjà connus : on les affiche tout de suite (dernier état), la connexion se fait derrière.
    screens_->select(model_.offlineSince().empty() ? "x:connect" : "all");
    screens_->setSettingsExtra([this] { drawSwitchSettings(*screens_); });
    driveScreens_->setSettingsExtra([this] {
        ui::drawGoogleSettingsRows(*drive_, *driveScreens_);
        drawSwitchSettings(*driveScreens_);
    });
    screens_->setLanguageHandler([this](const std::string& code) { setLanguage(code); });
    driveScreens_->setLanguageHandler([this](const std::string& code) { setLanguage(code); });
    screens_->setHomeHandler([this] { goHome(); });
    driveScreens_->setHomeHandler([this] { goHome(); });
    if (me_.id.empty()) {
        connectError_ = tr("System random generator unavailable: unable to secure the connection.");
        return false;
    }
    // Toujours l'accueil au lancement, curseur sur la dernière case choisie.
    home_->focus(ui::modeFromKey(homeMode_));
    if (options_.home) view_ = View::Home;
    else enterLocal();
    return true;
}

void SwitchApp::chooseMode(ui::AppMode mode) {
    const std::string key = ui::modeKey(mode);
    if (key != homeMode_) {
        homeMode_ = key;
        saveSwitchSettings();  // carte SD écrite seulement si le choix change
    }
    if (mode == ui::AppMode::Local) enterLocal();
    else enterCloud();
}

// Langue de l'app, choisie dans l'un ou l'autre mode : envoyée au PC dès qu'il est connecté
// (tout de suite s'il l'est).
void SwitchApp::setLanguage(const std::string& code) {
    lang_ = i18n::normalize(code);
    i18n::setLanguage(lang_);
    langPending_ = true;
    saveSwitchSettings();
}

// Mode Google Drive : sa liste et son compte sont relus sur la carte SD, puis vérifiés.
void SwitchApp::enterCloud() {
    view_ = View::Cloud;
    gameBackupsSeen_ = ~uint64_t{0};  // copies par jeu : d'après la liste de ce mode
    DriveOptions o;
    o.http = options_.http;
    o.client = options_.googleClient;
    drive_->start(o);
    drive_->setBackupsToKeep(switchBackups_);
    drive_->tick();
    driveScreens_->select(drive_->online() ? "all" : "x:google");
    drive_->activate();
}

// Mode local : connexion au PC associé (ou adresse du PC demandée la première fois).
void SwitchApp::enterLocal() {
    view_ = View::Local;
    gameBackupsSeen_ = ~uint64_t{0};  // copies par jeu : d'après la liste du mode local
    frames_ = 0;  // le clavier attend que l'écran du mode soit dessiné derrière
    if (!options_.autoConnect) return;
    if (!pcs_.empty()) {
        autoRetry_ = true;  // PC associé : on s'y connecte tout seul
        failures_ = 0;
        nextRetry_ = Clock::now();
    } else {
        askIpPending_ = true;  // première fois : adresse du PC, puis code affiché sur le PC
    }
}

void SwitchApp::goHome() {
    if (view_ == View::Cloud) {
        if (drive_->transferring()) {
            driveScreens_->confirm(tr("Go back to the home screen?"),
                                   tr("A copy is in progress. If you go back to the home screen, it is cancelled and the save data is not damaged."),
                                   tr("Back to home"), [this] { homeRequested_ = true; }, true);
            return;
        }
        homeRequested_ = true;
        return;
    }
    if (view_ != View::Local || inTransfer_) return;
    if (connected() && model_.status().busy) {
        // Comme pour Quitter : une copie en cours est annulée, sans abîmer la save.
        screens_->confirm(tr("Go back to the home screen?"),
                          tr("A copy is in progress. If you go back to the home screen, it is cancelled and the save data is not damaged."),
                          tr("Back to home"), [this] { homeRequested_ = true; }, true);
        return;
    }
    homeRequested_ = true;  // fait par update(), hors de l'image en cours
}

void SwitchApp::log(const std::string& text) {
    log_.push_back(nowHms() + "  " + text);
    while (log_.size() > 200) log_.pop_front();
}

// ================================================================= Identité et PC associés

void SwitchApp::loadIdentity() {
    me_.name = host_.deviceName();
    me_.id = trim(host_.loadText(kIdentityFile));
    if (secure::isValidId(me_.id)) return;
    me_.id = secure::newId();
    if (!me_.id.empty()) host_.saveText(kIdentityFile, me_.id + "\n");
}

void SwitchApp::loadPcs() {
    pcs_.clear();
    std::istringstream in(host_.loadText(kPcsFile));
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        std::vector<std::string> parts;
        std::istringstream fields(line);
        std::string part;
        while (std::getline(fields, part, '\t')) parts.push_back(part);
        if (parts.size() < 4) continue;
        KnownPc pc;
        pc.id = parts[0];
        pc.ip = parts[2];
        pc.name = parts[3];
        if (!secure::isValidId(pc.id) || !crypto::fromHex(parts[1], pc.key.data(), pc.key.size())) continue;
        pcs_.push_back(pc);
    }
}

void SwitchApp::savePcs() {
    std::string text = "# PCs paired with MistyFile (ID, key, last IP, name).\n";
    for (const auto& pc : pcs_) {
        text += pc.id + "\t" + crypto::toHex(pc.key.data(), pc.key.size()) + "\t" + field(pc.ip) + "\t" +
                field(pc.name) + "\n";
    }
    host_.saveText(kPcsFile, text);
    crypto::wipe(&text[0], text.size());
}

bool SwitchApp::findPcKey(const std::string& id, crypto::Key& key) const {
    for (const auto& pc : pcs_) {
        if (pc.id == id) {
            key = pc.key;
            return true;
        }
    }
    return false;
}

void SwitchApp::rememberPc(const KnownPc& pc) {
    auto it = std::find_if(pcs_.begin(), pcs_.end(), [&](const KnownPc& p) { return p.id == pc.id; });
    if (it == pcs_.end()) {
        pcs_.insert(pcs_.begin(), pc);  // le plus récent en premier
    } else {
        if (it->name == pc.name && it->ip == pc.ip && it->key == pc.key) return;
        *it = pc;
    }
    savePcs();
}

void SwitchApp::forgetPc(const std::string& id) {
    const size_t before = pcs_.size();
    pcs_.erase(std::remove_if(pcs_.begin(), pcs_.end(), [&](const KnownPc& p) { return p.id == id; }), pcs_.end());
    if (pcs_.size() != before) savePcs();
}

// ================================================================= Connexion (thread de fond)

SwitchApp::Outcome SwitchApp::attempt(const Plan& plan, const Snapshot& snap) {
    Outcome out;
    const secure::KeyLookup keyFor = [&snap](const std::string& id, crypto::Key& key) {
        for (const auto& pc : snap.pcs) {
            if (pc.id == id) {
                key = pc.key;
                return true;
            }
        }
        return false;
    };
    auto known = [&snap](const std::string& id) {
        return std::any_of(snap.pcs.begin(), snap.pcs.end(), [&](const KnownPc& pc) { return pc.id == id; });
    };
    const auto& ports = snap.options.ports;
    // true : résultat définitif (connecté, code à taper, refus...) ; false : essayer ailleurs.
    auto tryIp = [&](const std::string& ip) -> bool {
        std::string err;
        if (!net::isLocalAddress(ip)) {
            out.error = trf("{0} is not a local network address: MistyFile only connects to devices on your home network.", ip);
            return false;
        }
        auto agent = net::TcpStream::connectTo(ip, ports.tcp, err, snap.options.connectTimeoutMs);
        if (!agent) {
            out.error = trf("The PC at {0} is not responding. Is the PC app open?", ip);
            return false;
        }
        secure::Identity server;
        secure::Result r = secure::openSession(*agent, snap.me, keyFor, server, err);
        out.ip = ip;
        out.server = server;
        if (r == secure::Result::NotPaired || r == secure::Result::WrongKey) {
            if (!plan.allowPairing) {
                if (known(server.id)) {
                    out.kind = Outcome::Kind::Forgotten;  // ce PC a déconnecté cette Switch
                    return true;
                }
                out.error = trf("{0} ({1}) is not paired with this Switch.", quoted(server.name), ip);
                return false;
            }
            // Première connexion à ce PC : il affiche un code, qu'on tapera ici.
            agent.reset();
            auto conn = net::TcpStream::connectTo(ip, ports.control, err, 4000);
            auto pairing = std::make_unique<secure::Pairing>();
            if (!conn || !pairing->startClient(*conn, snap.me, err)) {
                out.error = trf("Pairing failed: {0}", err);
                return true;
            }
            out.server = pairing->peer();
            out.control = std::move(conn);
            out.pairing = std::move(pairing);
            out.kind = Outcome::Kind::NeedCode;
            return true;
        }
        if (r == secure::Result::Refused) {
            out.error = err;
            return true;
        }
        if (r != secure::Result::Ok) {
            out.error = trf("Unable to connect to {0}: {1}", ip, err);
            return false;
        }
        auto control = net::TcpStream::connectTo(ip, ports.control, err, snap.options.connectTimeoutMs);
        secure::Identity server2;
        if (!control || secure::openSession(*control, snap.me, keyFor, server2, err) != secure::Result::Ok ||
            server2.id != server.id) {
            out.error = err.empty() ? std::string(tr("The PC refused the control channel"))
                                    : trf("The PC refused the control channel: {0}", err);
            return false;
        }
        out.agent = std::move(agent);
        out.control = std::move(control);
        out.kind = Outcome::Kind::Connected;
        return true;
    };

    for (const auto& ip : plan.ips) {
        if (tryIp(ip)) return out;
    }
    if (plan.discover) {
        std::string ip, name, err;
        if (net::discoverServer(snap.broadcast, ports.discovery, proto::kDiscoveryRequest,
                                proto::kDiscoveryReplyPrefix, snap.options.discoveryMs, ip, name, err)) {
            if (std::find(plan.ips.begin(), plan.ips.end(), ip) == plan.ips.end()) {
                out.log.push_back(trf("PC found on the network: {0} ({1})", name, ip));
                if (tryIp(ip)) return out;
            }
        } else if (plan.ips.empty() || out.error.empty()) {
            out.error = tr("PC not found on the network. Is the PC app open?");
        }
    }
    out.kind = Outcome::Kind::Failed;
    out.agent.reset();
    out.control.reset();
    out.pairing.reset();
    return out;
}

void SwitchApp::launch(const Plan& plan) {
    if (worker_.valid()) return;
    workerPlan_ = plan;
    if (plan.manual) connectError_.clear();
    auto snap = std::make_shared<Snapshot>();
    snap->me = me_;
    snap->pcs = pcs_;
    snap->options = options_;
    if (plan.discover) snap->broadcast = host_.broadcastTargets();
    try {
        worker_ = std::async(std::launch::async, [plan, snap] { return attempt(plan, *snap); });
    } catch (const std::exception&) {
        handle(attempt(plan, *snap), plan);  // pas de thread disponible : on le fait ici
    }
}

SwitchApp::Plan SwitchApp::autoPlan() const {
    Plan p;
    p.discover = true;  // l'adresse du PC a pu changer
    if (!lastIp_.empty()) p.ips.push_back(lastIp_);
    for (const auto& pc : pcs_) {
        if (!pc.ip.empty() && std::find(p.ips.begin(), p.ips.end(), pc.ip) == p.ips.end()) p.ips.push_back(pc.ip);
    }
    return p;
}

void SwitchApp::handle(Outcome outcome, const Plan& plan) {
    for (const auto& line : outcome.log) log(line);
    switch (outcome.kind) {
        case Outcome::Kind::Connected: {
            agent_ = std::move(outcome.agent);
            model_.attach(std::move(outcome.control));
            pcName_ = outcome.server.name;
            pcIp_ = outcome.ip;
            connectError_.clear();
            lastLogged_.clear();
            failures_ = 0;
            autoRetry_ = true;
            crypto::Key key{};
            findPcKey(outcome.server.id, key);
            rememberPc({outcome.server.id, outcome.server.name, outcome.ip, key});
            crypto::wipe(key.data(), key.size());
            if (outcome.ip != lastIp_) {
                host_.saveText(kLastIpFile, outcome.ip + "\n");
                lastIp_ = outcome.ip;
            }
            host_.setKeepAwake(true);
            log(trf("Connected to {0} ({1}), encrypted connection", outcome.server.name, outcome.ip));
            screens_->select("all", true);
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
            connectError_ = outcome.error.empty() ? std::string(tr("PC not found.")) : outcome.error;
            if (plan.manual || connectError_ != lastLogged_) log(connectError_);
            lastLogged_ = connectError_;
            ++failures_;
            // Quelques essais rapprochés, puis plus espacés (le PC est peut-être éteint).
            nextRetry_ = Clock::now() + std::chrono::milliseconds(failures_ <= 5 ? options_.retryMs : options_.retryMs * 3);
            return;
    }
}

void SwitchApp::enterCode(Outcome& outcome) {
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

std::string SwitchApp::ipPrefill() {
    if (!lastIp_.empty()) return lastIp_;
    // Début de l'adresse du réseau local de la Switch : il reste le dernier nombre à taper.
    for (const auto& target : host_.broadcastTargets()) {
        if (target == "255.255.255.255") continue;
        const size_t dot = target.rfind('.');
        if (dot != std::string::npos) return target.substr(0, dot + 1);
    }
    return "192.168.";
}

void SwitchApp::askIpAndConnect() {
    std::string ip;
    if (!host_.askIp(ipPrefill(), ip)) {
        if (pcs_.empty()) connectError_ = tr("Enter the PC's IP address to connect (shown in the PC app's settings).");
        return;
    }
    ip = trim(ip);
    if (ip.empty()) return;
    if (!net::isLocalAddress(ip)) {
        connectError_ = trf("{0} is not a local network address.", ip);
        return;
    }
    if (connected()) disconnect(tr("Switching PCs"));
    Plan p;
    p.ips = {ip};
    p.allowPairing = true;
    p.manual = true;
    launch(p);
}

bool SwitchApp::connectNow(const std::string& ip, std::string& err) {
    if (worker_.valid()) handle(worker_.get(), workerPlan_);
    disconnect();
    Plan p;
    p.ips = {ip};
    p.allowPairing = true;
    p.manual = true;
    Snapshot snap;
    snap.me = me_;
    snap.pcs = pcs_;
    snap.options = options_;
    handle(attempt(p, snap), p);
    if (worker_.valid()) handle(worker_.get(), workerPlan_);  // connexion qui suit l'association
    err = connectError_;
    return connected();
}

void SwitchApp::disconnect(const std::string& why) {
    if (inTransfer_) return;  // jamais au milieu d'un transfert
    const bool was = agent_ != nullptr || model_.attached();
    agent_.reset();
    model_.detach();
    model_.setLocalActivity(false, "", 0, 0);
    if (!was) return;
    saveCache(true);  // date du dernier état connu
    host_.setKeepAwake(false);
    if (!why.empty()) log(why);
    // Sans état gardé, rien à montrer : page de connexion. Sinon on reste (affichage hors ligne).
    if (screens_ && model_.offlineSince().empty()) screens_->select("x:connect");
    failures_ = 0;
    nextRetry_ = Clock::now() + std::chrono::milliseconds(500);  // reconnexion presque tout de suite
}

void SwitchApp::onResume() {
    checkResume_ = true;
    if (!connected()) {
        // Pas connecté : on retente tout de suite au lieu d'attendre la prochaine tentative.
        failures_ = 0;
        nextRetry_ = std::min(nextRetry_, Clock::now() + std::chrono::milliseconds(1500));  // le temps que le Wi-Fi revienne
    }
}

bool SwitchApp::copying() const {
    return inTransfer_ || (connected() && model_.status().busy) || (drive_ && drive_->transferring());
}

bool SwitchApp::backendFree(std::unique_lock<std::mutex>& lock) {
    lock = drive_->tryLockBackend();
    return lock.owns_lock();
}

Progress SwitchApp::progressFor(const std::string& label) {
    // Copie faite par le thread du mode Google Drive : jamais de dessin hors du thread principal,
    // seulement l'avancement montré par l'écran de ce mode.
    if (std::this_thread::get_id() != mainThread_ && drive_ && drive_->onDriveThread()) return drive_->progressFor(label);
    model_.setLocalActivity(true, label, 0, 0);
    return [this, label](uint64_t done, uint64_t total) {
        model_.setLocalActivity(true, label, done, total);
        const auto now = Clock::now();
        if (now - lastRender_ >= std::chrono::milliseconds(50)) {
            lastRender_ = now;
            host_.renderFrame();
        }
    };
}

// ================================================================= Boucle

void SwitchApp::update() {
    if (homeRequested_) {
        homeRequested_ = false;
        if (view_ == View::Cloud) {
            drive_->stop();  // rien ne tourne avec Google Drive à l'accueil ni en mode local
            view_ = View::Home;
            home_->focus(ui::AppMode::Cloud);
        } else if (view_ == View::Local && !inTransfer_) {
            autoRetry_ = false;
            askIpPending_ = false;
            disconnect(tr("Back to the home screen: disconnected from the PC"));
            view_ = View::Home;
            home_->focus(ui::AppMode::Local);
        }
    }
    if (view_ == View::Cloud) drive_->tick();
    if (worker_.valid() && worker_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const Plan plan = workerPlan_;
        Outcome outcome = worker_.get();
        // Revenu à l'accueil pendant la tentative : la connexion est refermée sans suite.
        if (view_ == View::Local) handle(std::move(outcome), plan);
    }
    // Retour de veille : la liaison a pu mourir sans prévenir (Wi-Fi coupé pendant la veille).
    if (checkResume_) {
        checkResume_ = false;
        if (connected() && !inTransfer_ && !model_.checkAlive(2500)) {
            model_.takeLost();
            disconnect(tr("Connection lost during sleep mode: reconnecting…"));
        }
    }
    if (model_.takeLost()) disconnect(tr("Connection to the PC lost"));
    // Le PC ne voit plus notre liaison de transfert (coupée pendant la veille) : on la refait.
    if (connected() && !inTransfer_ && model_.online() && !model_.status().switchConnected) {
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
    // Dernier état connu, gardé pour l'affichage hors ligne : écrit au plus toutes les 5 s, et
    // seulement s'il a changé (la carte SD n'est pas réécrite à chaque transfert).
    if (model_.online() && model_.stateVersion() != cacheSeen_ && Clock::now() >= nextCacheCheck_) {
        cacheSeen_ = model_.stateVersion();
        nextCacheCheck_ = Clock::now() + std::chrono::seconds(5);
        saveCache(false);
    }
    // Claviers (IP) : après quelques images, pour que l'écran soit dessiné derrière.
    if (askIpPending_ && frames_ >= 2 && !worker_.valid()) {
        askIpPending_ = false;
        askIpAndConnect();
    }
    if (autoRetry_ && !connected() && !worker_.valid() && !askIpPending_ && !pcs_.empty() &&
        Clock::now() >= nextRetry_) {
        launch(autoPlan());
    }

    // Requêtes du PC (lecture, écriture des saves...).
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
        model_.setLocalActivity(false, "", 0, 0);
        if (!keep) {
            disconnect(req.op == proto::Op::Bye ? tr("The PC closed the connection") : tr("Connection to the PC lost"));
            break;
        }
    }
}

void SwitchApp::draw() {
    model_.service();
    ++frames_;
    switch (view_) {
        case View::Home: {
            ui::AppMode mode = ui::AppMode::Local;
            if (home_->draw(mode)) chooseMode(mode);
            break;
        }
        case View::Cloud: driveScreens_->draw(); break;
        case View::Local: screens_->draw(); break;
    }
}

// ================================================================= Pages

void SwitchApp::drawConnectPage() {
    using namespace ui;
    bigTitle(tr("PC connection"), 1.45f);
    if (connected()) {
        textDim(tr("Everything can be controlled from this screen (or from the PC app)."));
        spacing(0.6f);
        infoRow("PC", pcName_, col::kValue);
        infoRow(tr("IP address"), pcIp_, col::kValue);
        infoRow(tr("Connection"), tr("encrypted, local network"), col::kGreen);
        spacing(0.6f);
        textDim(tr("This Switch stays paired and reconnects automatically. To unpair it: on the PC, Settings, \"Paired Switch consoles\"."));
        spacing(0.6f);
        if (listRowSub("##other", tr("Connect to another PC…"), tr("Enter its IP address"), "", col::kValue,
                       !inTransfer_)) {
            askIpPending_ = true;
        }
        return;
    }

    const KnownPc* pc = nullptr;
    for (const auto& p : pcs_) {
        if (p.ip == lastIp_) pc = &p;
    }
    if (!pc && !pcs_.empty()) pc = &pcs_.front();

    if (connecting()) {
        textColored(col::kTeal, workerPlan_.allowPairing || !pc ? std::string(tr("Connecting to the PC…"))
                                                                : trf("Connecting to {0}…", quoted(pc->name)));
    } else if (!connectError_.empty()) {
        textColored(col::kOrange, connectError_);
        if (autoRetry_ && pc) {
            const auto left = std::chrono::duration_cast<std::chrono::seconds>(nextRetry_ - Clock::now()).count();
            textDim((left > 0 ? trf("Retrying in {0} s.", left + 1) : std::string(tr("Retrying now."))) + " " +
                    tr("A firewall or VPN can block the local network."));
        }
    } else if (!pc) {
        textDim(tr("Open MistyFile on the PC (same network as the Switch), then enter its IP address, shown in the PC app's settings. The PC will display a code to enter here."));
    }
    spacing(0.6f);
    const std::string since = model_.offlineSince();
    if (!since.empty() && listRowSub("##offline", tr("View games offline"),
                                     trf("Last known state: {0}", i18n::date(since)), "", col::kValue)) {
        screens_->select("all", true);
    }
    if (pc && listRowSub("##now", tr("Reconnect now"), pc->name + " · " + pc->ip, "", col::kValue,
                         !connecting())) {
        failures_ = 0;
        Plan p = autoPlan();
        p.manual = true;
        launch(p);
    }
    if (listRowSub("##ip", pc ? tr("Pair another PC…") : tr("Enter the PC's IP address…"),
                   tr("It is shown in the PC app's settings"), "", col::kValue, !askIpPending_)) {
        askIpPending_ = true;
    }
    if (listRowSub("##search", tr("Search for the PC on the network"), tr("If you don't know its address"), "",
                   col::kValue, !connecting())) {
        Plan p;
        p.discover = true;
        p.allowPairing = true;
        p.manual = true;
        launch(p);
    }
    spacing(0.4f);
    textDim(tr("Encrypted connection (ChaCha20-Poly1305), local network only."));
}

void SwitchApp::loadSwitchSettings() {
    std::istringstream in(host_.loadText(kSettingsFile));
    std::string line;
    while (std::getline(in, line)) {
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trim(line.substr(0, eq));
        const std::string value = trim(line.substr(eq + 1));
        if (key == "backups_keep") switchBackups_ = std::clamp(std::atoi(value.c_str()), 0, 50);
        else if (key == "lang") lang_ = i18n::normalize(value);
        else if (key == "lang_pending") langPending_ = value == "1";
        else if (key == "mode") homeMode_ = value == "cloud" ? "cloud" : "local";
        else if (key == "sounds") sounds_ = value != "0";
    }
    ui::setSoundsEnabled(sounds_);
    host_.setBackupsToKeep(switchBackups_);
    screens_->setLocalBackups(switchBackups_);
    driveScreens_->setLocalBackups(switchBackups_);
    i18n::setLanguage(lang_);
}

void SwitchApp::saveSwitchSettings() {
    const std::string text = "backups_keep=" + std::to_string(switchBackups_) + "\nlang=" + lang_ +
                             "\nlang_pending=" + (langPending_ ? "1" : "0") + "\nmode=" + homeMode_ +
                             "\nsounds=" + (sounds_ ? "1" : "0") + "\n";
    if (!host_.saveText(kSettingsFile, text)) log(tr("Setting not saved to the SD card"));
}

void SwitchApp::setSounds(bool on) {
    sounds_ = on;
    ui::setSoundsEnabled(on);
    if (on) ui::playSound(ui::Sound::Select);  // A a été appuyé sons coupés : on l'entend maintenant
    saveSwitchSettings();
}

void SwitchApp::setSwitchBackups(int n) {
    switchBackups_ = std::clamp(n, 0, 50);
    host_.setBackupsToKeep(switchBackups_);
    screens_->setLocalBackups(switchBackups_);
    driveScreens_->setLocalBackups(switchBackups_);
    drive_->setBackupsToKeep(switchBackups_);
    saveSwitchSettings();
}

// Nombre de copies propre à certains jeux (choisi sur le PC ou ici) : la console l'applique
// à ses propres copies, rangées par emplacement de save. Recalculé quand l'état des jeux change,
// d'après la liste du mode affiché (chaque mode a la sienne).
void SwitchApp::syncGameBackups() {
    std::map<std::string, int> byLocation;
    if (view_ == View::Cloud) {
        if (drive_->status().revision == gameBackupsSeen_) return;
        gameBackupsSeen_ = drive_->status().revision;
        byLocation = drive_->gameBackups();
    } else {
        if (model_.stateVersion() == gameBackupsSeen_) return;
        gameBackupsSeen_ = model_.stateVersion();
        byLocation = localGameBackups();
    }
    if (byLocation == gameBackups_) return;
    gameBackups_ = std::move(byLocation);
    host_.setGameBackups(gameBackups_);
}

std::map<std::string, int> SwitchApp::localGameBackups() const {
    std::map<std::string, int> byLocation;
    for (const auto& g : model_.games()) {
        if (g.backupsKeep < 0) continue;
        agent::Location loc;
        if (g.official) {
            if (g.titleId.empty() || g.userId.empty()) continue;
            loc.kind = agent::Location::Kind::Official;
            loc.titleId = g.titleId;
            loc.userId = g.userId;
        } else {
            if (g.sdPath.rfind("sdmc:/", 0) != 0) continue;
            loc.path = g.sdPath;
        }
        byLocation[loc.key()] = std::min(g.backupsKeep, 100);
    }
    return byLocation;
}

// Langue commune aux deux apps : celle choisie ici part vers le PC ; sinon on suit celle du PC.
void SwitchApp::syncLanguage() {
    if (!model_.online()) return;
    if (langPending_) {
        model::Settings next = model_.settings();
        next.language = lang_;
        std::string err;
        model_.setSettings(next, err);  // refusée : celle du PC s'applique à l'image suivante
        langPending_ = false;
        saveSwitchSettings();
        return;
    }
    const std::string pcLang = i18n::normalize(model_.settings().language);
    if (pcLang != lang_) {
        lang_ = pcLang;
        i18n::setLanguage(lang_);
        saveSwitchSettings();
    }
}

// ================================================================= Hors ligne (carte SD)

void SwitchApp::loadCache() {
    model_.saveIcon = [this](const std::string& id, const ui::IconImage& image) {
        const std::string name = iconFile(id);
        if (!name.empty()) host_.saveText(name, RemoteModel::encodeIcon(image));
    };
    model_.loadIcon = [this](const std::string& id, ui::IconImage& image) {
        const std::string name = iconFile(id);
        return !name.empty() && RemoteModel::decodeIcon(host_.loadText(name), image);
    };
    if (model_.importCache(host_.loadText(kCacheFile))) {
        cacheContent_ = model_.exportCache(true);
        for (const auto& g : model_.games()) cachedIds_.insert(g.id);
    }
}

void SwitchApp::saveCache(bool force) {
    if (!model_.hasState()) return;
    const std::string content = model_.exportCache(true);
    if (!force && content == cacheContent_) return;
    if (!host_.saveText(kCacheFile, model_.exportCache())) return;  // réessayé au prochain changement
    cacheContent_ = content;
    std::set<std::string> ids;
    for (const auto& g : model_.games()) ids.insert(g.id);
    for (const auto& id : cachedIds_) {
        if (!ids.count(id) && !iconFile(id).empty()) host_.removeFile(iconFile(id));
    }
    cachedIds_ = std::move(ids);
}

void SwitchApp::drawSwitchSettings(ui::Screens& screens) {
    using namespace ui;
    sectionTitle(tr("This Switch"));
    // Mode Google Drive : copies sur la carte SD, puis celles du Drive (réglage partagé, juste dessous).
    const std::string label = screens.isCloud() ? tr("Backups on this Switch (SD card)") : tr("Backups to keep (Switch)");
    if (listRow("##swkeep", label, backupsLabel(switchBackups_), col::kValue)) {
        static const int kValues[] = {0, 1, 3, 5, 10, 20};
        std::vector<std::pair<std::string, std::string>> options;
        int current = -1;
        for (int v : kValues) {
            options.push_back(backupsOption(v));
            if (v == switchBackups_) current = static_cast<int>(options.size()) - 1;
        }
        screens.chooseOption(label, std::move(options), current,
                             [this](int i) { setSwitchBackups(kValues[i]); });
    }
    if (screens.isCloud()) screens.driveBackupsRow();
    if (listRow("##sounds", tr("Interface sounds"), sounds_ ? tr("Enabled") : tr("Disabled"), col::kValue)) setSounds(!sounds_);
}

void SwitchApp::drawLogPage() {
    using namespace ui;
    bigTitle(tr("Log"), 1.45f);
    spacing(0.4f);
    if (log_.empty()) {
        textDim(tr("Nothing yet."));
        return;
    }
    for (auto it = log_.rbegin(); it != log_.rend(); ++it) textDim(*it);
}

}  // namespace sb::remote
