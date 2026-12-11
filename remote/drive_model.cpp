#include "drive_model.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <set>
#include <sstream>

#include "crypto.hpp"
#include "game_icon.hpp"
#include "i18n.hpp"
#include "jpeg.hpp"
#include "png.hpp"
#include "remote_model.hpp"
#include "switch_app.hpp"
#include "zip.hpp"

namespace sb::remote {

using model::SyncMode;
using model::Verdict;
using AccountState = ui::GoogleAccount::State;

struct DriveModel::Outcome {
    bool ok = false;
    std::string message;
    bool localKnown = false;
    agent::SaveInfo local;
    std::string localError;
    std::string hash;  // nouvelle référence ("" : inchangée)
    std::string from;  // "switch", "drive", ou "" (les deux étaient déjà identiques)
};

namespace {

constexpr const char* kAccountFile = "google_account.txt";
constexpr const char* kSealLabel = "MistyFile Google account v1";
constexpr uint64_t kMaxZip = 8ull * 1024 * 1024 * 1024;
constexpr const char* kIconList = "drive_icons.txt";
constexpr int kIconMax = 128;   // côté des images gardées (comme celles du mode local)
constexpr int kIconSend = 256;  // côté des images faites ici pour le Drive (comme celles du PC)

// Image reçue du Drive, sur la carte SD : "dicon_<clé>.rgba" (format de RemoteModel::encodeIcon).
std::string iconFile(const std::string& key) { return "dicon_" + key + ".rgba"; }

std::string hex8(uint32_t v) {
    char buf[9];
    std::snprintf(buf, sizeof(buf), "%08x", v);
    return buf;
}

bool parseHex8(const std::string& text, uint32_t& v) {
    if (text.size() != 8) return false;
    v = 0;
    for (char c : text) {
        int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else return false;
        v = (v << 4) | static_cast<uint32_t>(d);
    }
    return true;
}

void wipe(std::string& secret) {
    if (!secret.empty()) crypto::wipe(&secret[0], secret.size());
    secret.clear();
}

std::string busyText() { return tr("The game is running on the Switch: close it (HOME, then X)."); }

// Fichier de passage, supprimé en sortant de la fonction.
struct TempFile {
    std::string path;
    ~TempFile() {
        if (!path.empty()) std::remove(path.c_str());
    }
};

// Appareil sans réseau (les tests en fournissent toujours un).
class NoHttp : public http::Client {
public:
    bool send(const http::Request&, http::Response&, std::string& err, const http::Sink&,
              const Progress&) override {
        err = tr("No Internet connection (Google cannot be reached)");
        return false;
    }
};

// ---------------------------------------------------------------- Compte Google (google_account.txt)
// Le jeton de renouvellement est chiffré (ChaCha20-Poly1305) avec une clé tirée d'un secret de la
// console : copié sur une autre console, ou lu depuis la carte SD seule, il ne sert à rien.

bool accountKey(SwitchHost& host, crypto::Key& key) {
    std::string secret;
    if (!host.deviceSecret(secret) || secret.empty()) return false;
    const Sha256::Digest d = crypto::hmac(secret.data(), secret.size(), kSealLabel);
    wipe(secret);
    std::copy(d.begin(), d.end(), key.begin());
    return true;
}

std::string seal(const crypto::Key& key, const std::string& plain) {
    uint8_t nonce[12];
    if (!crypto::randomBytes(nonce, sizeof(nonce))) return "";
    std::vector<uint8_t> out(sizeof(nonce) + plain.size() + 16);
    std::memcpy(out.data(), nonce, sizeof(nonce));
    crypto::aeadSeal(key.data(), nonce, reinterpret_cast<const uint8_t*>(kSealLabel), std::strlen(kSealLabel),
                     reinterpret_cast<const uint8_t*>(plain.data()), plain.size(), out.data() + sizeof(nonce),
                     out.data() + sizeof(nonce) + plain.size());
    return "nx1:" + crypto::toHex(out.data(), out.size());
}

bool unseal(const crypto::Key& key, const std::string& text, std::string& plain) {
    if (text.compare(0, 4, "nx1:") != 0) return false;
    const std::string hex = text.substr(4);
    if (hex.size() % 2 != 0 || hex.size() < 2 * (12 + 16 + 1) || hex.size() > 8192) return false;
    std::vector<uint8_t> raw(hex.size() / 2);
    if (!crypto::fromHex(hex, raw.data(), raw.size())) return false;
    const size_t len = raw.size() - 12 - 16;
    std::string out(len, '\0');
    if (!crypto::aeadOpen(key.data(), raw.data(), reinterpret_cast<const uint8_t*>(kSealLabel),
                          std::strlen(kSealLabel), raw.data() + 12, len, raw.data() + 12 + len,
                          reinterpret_cast<uint8_t*>(&out[0]))) {
        return false;
    }
    plain = std::move(out);
    return true;
}

}  // namespace

// ================================================================= Démarrage / arrêt

DriveModel::DriveModel(SwitchHost& host) : host_(host), backend_(host.backend()) {}

DriveModel::~DriveModel() { stop(); }

void DriveModel::start(const DriveOptions& options) {
    if (started_) return;
    tempDir_ = host_.tempDir();
    client_ = options.client.valid() ? options.client : google::builtinClient();
    http_ = options.http ? options.http : std::make_shared<NoHttp>();
    drive_ = std::make_unique<google::Drive>(*http_, client_, "");
    store_ = std::make_unique<cloud::Store>(*drive_);
    // Relancé après un retour à l'accueil : rien ne reste de la fois d'avant (travaux annulés par
    // stop(), messages jamais livrés). Les listes demandées par l'interface restent à servir.
    states_.clear();
    snap_.reset();
    scanError_.clear();
    driveIds_.clear();
    transfers_ = 0;
    account_ = ui::GoogleAccount();
    busy_ = signingIn_ = false;
    progress("", 0, 0);
    dirty_ = true;
    loadGames();
    loadIcons();
    iconKeys_.clear();
    iconsFetched_.clear();  // le thread du Drive est arrêté

    // Compte enregistré : seulement s'il se déchiffre avec la clé de cette console.
    std::istringstream in(host_.loadText(kAccountFile));
    std::string line, email, refresh;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t eq = line.find('=');
        if (line.empty() || line[0] == ';' || eq == std::string::npos) continue;
        if (line.compare(0, eq, "email") == 0) email = line.substr(eq + 1, 200);
        else if (line.compare(0, eq, "refresh") == 0) refresh = line.substr(eq + 1);
    }
    crypto::Key key{};
    std::string token;
    if (client_.valid() && !refresh.empty() && accountKey(host_, key) && unseal(key, refresh, token) && !token.empty()) {
        drive_->setRefreshToken(token);
        account_.state = AccountState::SignedIn;
        account_.email = email;
    }
    wipe(token);
    crypto::wipe(key.data(), key.size());

    stopping_ = false;
    thread_ = std::thread([this] { run(); });
    threadId_ = thread_.get_id();
    started_ = true;
    rebuild();
}

void DriveModel::stop() {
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
    threadId_ = std::thread::id();
    std::lock_guard<std::mutex> lock(uiMutex_);
    uiTasks_.clear();
}

// ================================================================= Thread de l'interface

void DriveModel::loadGames() {
    // Liste illisible : gardée à côté (jamais écrasée), on repart d'une liste vide.
    const std::string text = host_.loadText(cloud::kListFile);
    if (!cloud::listFromJson(text, list_)) {
        list_ = cloud::GameList();
        const std::string damaged = std::string(cloud::kListFile) + ".damaged";
        host_.saveText(damaged, text);
        addLog("Google Drive · " + trf("Game list unreadable, set aside: {0}", damaged));
    }
    settings_.confirmOverwrite = list_.confirmOverwrite;
    settings_.autoCheck = list_.autoCheck;
}

void DriveModel::saveGames() {
    if (!host_.saveText(cloud::kListFile, cloud::listToJson(list_))) addLog(tr("Setting not saved to the SD card"));
}

// ---------------------------------------------------------------- Images reçues du Drive

// drive_icons.txt : une ligne "<clé> <version>" par image gardée ; les pixels sont lus au
// premier affichage seulement.
void DriveModel::loadIcons() {
    icons_.clear();
    std::istringstream in(host_.loadText(kIconList));
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.size() != 64 + 1 + 8 || line[64] != ' ') continue;
        const std::string key = line.substr(0, 64);
        uint32_t version = 0;
        if (!cloud::validKey(key) || !parseHex8(line.substr(65), version) || version == 0) continue;
        icons_[key].version = version;
    }
}

void DriveModel::saveIcons() {
    std::string text = "; Game images received from Google Drive (dicon_<key>.rgba)\n";
    for (const auto& [key, d] : icons_) text += key + " " + hex8(d.version) + "\n";
    host_.saveText(kIconList, text);
}

void DriveModel::storeIcon(const std::string& key, ui::IconImage image) {
    if (!online()) return;  // déconnecté pendant la réception
    host_.saveText(iconFile(key), RemoteModel::encodeIcon(image));  // sinon : gardée pour cette fois
    DriveIcon& d = icons_[key];
    d.version = image.version;
    d.loaded = true;
    d.image = std::move(image);
    saveIcons();
    dirty_ = true;
}

// Après une vérification : les images des jeux qui ne sont plus nulle part partent.
void DriveModel::pruneIcons() {
    if (!snap_) return;
    bool changed = false;
    for (auto it = icons_.begin(); it != icons_.end();) {
        if (snap_->find(it->first) || list_.findKey(it->first)) {
            ++it;
            continue;
        }
        host_.removeFile(iconFile(it->first));
        it = icons_.erase(it);
        changed = true;
    }
    if (changed) {
        saveIcons();
        dirty_ = true;
    }
}

// Déconnexion : les images venaient de l'ancien compte.
void DriveModel::dropIcons() {
    for (const auto& [key, d] : icons_) host_.removeFile(iconFile(key));
    icons_.clear();
    iconKeys_.clear();
    host_.removeFile(kIconList);
}

const ui::IconImage* DriveModel::icon(const std::string& id) {
    auto key = iconKeys_.find(id);
    if (key == iconKeys_.end()) return nullptr;
    auto it = icons_.find(key->second);
    if (it == icons_.end()) return nullptr;
    DriveIcon& d = it->second;
    if (!d.loaded) {  // lue une seule fois, au premier affichage
        d.loaded = true;
        if (!RemoteModel::decodeIcon(host_.loadText(iconFile(it->first)), d.image) || d.image.version != d.version) {
            host_.removeFile(iconFile(it->first));  // abîmée ou absente : redemandée au prochain lancement
            icons_.erase(it);
            saveIcons();
            dirty_ = true;
            return nullptr;
        }
    }
    return &d.image;
}

// Identifiant libre : ni dans la liste, ni déjà montré pour un jeu seulement sur le Drive.
std::string DriveModel::newId() const {
    return cloud::newListId(list_, [this](const std::string& id) { return !driveOnlyKey(id).empty(); });
}

void DriveModel::addLog(const std::string& text) {
    if (log_) log_(text);
}

void DriveModel::post(std::function<void()> fn) {
    std::lock_guard<std::mutex> lock(uiMutex_);
    uiTasks_.push_back(std::move(fn));
}

// Le backend est libre : la demande passe tout de suite ; sinon (copie en cours) à une image suivante.
void DriveModel::backendCall(std::function<void()> fn) {
    backendCalls_.push_back(std::move(fn));
    dirty_ = true;
}

void DriveModel::tick() {
    std::vector<std::function<void()>> tasks;
    {
        std::lock_guard<std::mutex> lock(uiMutex_);
        tasks.swap(uiTasks_);
    }
    for (auto& task : tasks) task();

    if (!backendCalls_.empty()) {
        std::unique_lock<std::mutex> lock(backendMutex_, std::try_to_lock);
        if (lock.owns_lock()) {
            std::vector<std::function<void()>> calls;
            calls.swap(backendCalls_);
            for (auto& call : calls) call();  // rappels de l'interface : après l'appel, jamais pendant
        }
    }

    model::Status next = status_;
    next.switchConnected = online();
    next.switchName = account_.email;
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
        next.activity != status_.activity || next.done != status_.done || next.total != status_.total ||
        next.busy != status_.busy || next.queued != status_.queued) {
        status_ = next;
        dirty_ = true;
    }
    if (dirty_) rebuild();
}

bool DriveModel::active() const {
    // L'attente de l'accord sur la page de Google n'anime rien : la réponse arrive par message.
    if (account_.state == AccountState::Starting || !backendCalls_.empty()) return true;
    std::lock_guard<std::mutex> lock(queueMutex_);
    return (busy_ && !signingIn_) || !queue_.empty();
}

void DriveModel::activate() {
    if (online() && settings_.autoCheck) checkAll();
}

void DriveModel::setBackupsToKeep(int n) {
    n = std::clamp(n, 0, 100);
    if (settings_.backupsToKeep == n) return;
    settings_.backupsToKeep = n;
    dirty_ = true;
}

std::map<std::string, int> DriveModel::gameBackups() const {
    std::map<std::string, int> out;
    for (const auto& g : list_.games) {
        if (g.backupsKeep >= 0) out[g.loc.key()] = std::min(g.backupsKeep, 100);
    }
    return out;
}

std::string DriveModel::driveOnlyKey(const std::string& id) const {
    for (const auto& [key, driveId] : driveIds_) {
        if (driveId == id) return key;
    }
    return "";
}

DriveModel::GameTask DriveModel::taskFor(const cloud::ListGame& game) const {
    GameTask t;
    t.id = game.id;
    t.name = game.name;
    t.loc = game.loc;
    t.key = cloud::gameKey(game.loc);
    t.reference = game.hash;
    t.meta.name = game.name;
    t.meta.loc = game.loc;
    t.meta.titleName = game.titleName;
    t.meta.userName = game.userName;
    t.iconSource = game.iconSource;
    t.iconSend = game.iconSend;
    return t;
}

void DriveModel::queue(Job job) {
    if (!started_) return;
    for (const auto& t : job.games) {
        GameState& st = states_[t.id];
        st.pending++;
        if (job.kind == Job::Kind::Sync) st.lastMessage.clear();
    }
    if ((job.kind == Job::Kind::Trash || job.kind == Job::Kind::Keep) && !job.id.empty()) states_[job.id].pending++;
    if (job.kind == Job::Kind::Sync || job.kind == Job::Kind::Trash) transfers_++;
    if (job.kind == Job::Kind::Check || job.kind == Job::Kind::Sync) {
        for (const auto& [key, d] : icons_) job.iconHave[key] = d.version;
        for (const auto& g : list_.games) {
            if (g.iconSend) job.iconHold.insert(cloud::gameKey(g.loc));
        }
    }
    job.device = host_.deviceName();
    {
        std::lock_guard<std::mutex> lock(queueMutex_);
        queue_.push_back(std::move(job));
    }
    queueCv_.notify_one();
    dirty_ = true;
}

void DriveModel::cancelQueued() {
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

void DriveModel::finishGame(const std::string& id, bool ok, const std::string& message) {
    auto it = states_.find(id);
    if (it == states_.end()) return;
    if (it->second.pending > 0) it->second.pending--;
    if (!message.empty()) {
        it->second.lastMessage = message;
        it->second.lastOk = ok;
    }
    dirty_ = true;
}

void DriveModel::applyScan(bool ok, std::shared_ptr<const cloud::Snapshot> snap, const std::string& err) {
    if (!online()) return;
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
void DriveModel::queueKeep(const std::string& key, const std::string& id, int keep) {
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

void DriveModel::recordDrive(const std::string& id, const std::string& hash, const std::string& from) {
    cloud::ListGame* g = list_.find(id);
    if (!g || !cloud::recordCopy(*g, hash, from)) return;
    saveGames();
    dirty_ = true;
}

void DriveModel::applyOutcome(const GameTask& task, const Outcome& out) {
    GameState& st = states_[task.id];
    if (out.localKnown || !out.localError.empty() || out.local.busy) {
        st.localKnown = out.localKnown;
        st.local = out.local;
        st.localError = out.localError;
    }
    if (!out.hash.empty()) recordDrive(task.id, out.hash, out.from);
    if (!out.message.empty()) addLog("Google Drive · " + task.name + " : " + out.message);
    finishGame(task.id, out.ok, out.message);
}

// Identiques sur la Switch et sur le Drive : c'est la nouvelle référence.
void DriveModel::refreshReferences() {
    if (!snap_) return;
    std::vector<std::pair<std::string, std::string>> changes;
    for (const auto& g : list_.games) {
        auto st = states_.find(g.id);
        if (st == states_.end() || !st->second.localKnown || !st->second.local.exists) continue;
        const cloud::RemoteGame* r = snap_->find(cloud::gameKey(g.loc));
        if (r && r->hasSave && r->save.hash == st->second.local.hashHex && g.hash != r->save.hash) {
            changes.emplace_back(g.id, r->save.hash);
        }
    }
    for (const auto& [id, hash] : changes) recordDrive(id, hash, "");
}

void DriveModel::lostAccount(const std::string& why) {
    if (account_.state != AccountState::SignedIn) return;
    host_.removeFile(kAccountFile);
    account_ = ui::GoogleAccount();
    account_.error = why;
    snap_.reset();
    scanError_.clear();
    addLog("Google Drive · " + why);
    dirty_ = true;
}

void DriveModel::rebuild() {
    dirty_ = false;
    settings_.confirmOverwrite = list_.confirmOverwrite;
    settings_.autoCheck = list_.autoCheck;
    const bool driveKnown = snap_ != nullptr;
    settings_.driveBackups = driveKnown ? snap_->keepFor("") : -1;
    games_.clear();
    iconKeys_.clear();
    const auto showIcon = [this](const std::string& key, model::GameInfo& info) {
        auto d = icons_.find(key);
        if (d == icons_.end()) return;
        info.iconVersion = d->second.version;
        iconKeys_[info.id] = key;
    };
    std::set<std::string> localKeys;
    for (const auto& g : list_.games) {
        const std::string key = cloud::gameKey(g.loc);
        localKeys.insert(key);
        const cloud::RemoteGame* r = driveKnown ? snap_->find(key) : nullptr;
        const bool driveHas = r && r->hasSave;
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
        info.pcKnown = st.localKnown;
        info.pcExists = st.local.exists;
        info.pcFiles = st.local.files;
        info.pcBytes = st.local.bytes;
        info.pcHash = st.local.hashHex;
        info.lastHash = g.hash;
        info.lastSync = g.sync;
        info.lastFrom = g.from;
        info.backupsKeep = g.backupsKeep;
        info.driveKeep = r ? r->keep : -1;
        info.iconSource = g.iconSource;
        showIcon(key, info);
        if (st.local.busy) {
            info.verdict = Verdict::Busy;
        } else if (!st.localError.empty()) {
            info.verdict = Verdict::Error;
            info.errorText = trf("Switch: {0}", st.localError);
        } else if (!scanError_.empty()) {
            info.verdict = Verdict::Error;
            info.errorText = trf("Google Drive: {0}", scanError_);
        } else if (!st.localKnown || !driveKnown) {
            info.verdict = Verdict::Unknown;
        } else {
            info.verdict = cloud::verdict(st.local.exists, st.local.hashHex, driveHas, driveHas ? r->save.hash : "",
                                          g.hash);
        }
        games_.push_back(std::move(info));
    }

    // Jeux seulement sur le Drive (envoyés par un autre appareil) : à ajouter à cette Switch.
    if (driveKnown) {
        std::vector<model::GameInfo> extra;
        for (const auto& [key, r] : snap_->games) {
            if (localKeys.count(key) || !r.hasSave) continue;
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
                info.official = r.meta.loc.kind == agent::Location::Kind::Official;
                info.sdPath = r.meta.loc.path;
                info.titleId = r.meta.loc.titleId;
                info.userId = r.meta.loc.userId;
                info.titleName = r.meta.titleName;
                info.userName = r.meta.userName;
                info.verdict = Verdict::NotConfigured;
            } else {
                info.verdict = Verdict::Error;
                info.errorText = tr("This game's description on Google Drive is damaged: it cannot be added to this Switch.");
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
            showIcon(key, info);
            extra.push_back(std::move(info));
        }
        std::sort(extra.begin(), extra.end(),
                  [](const model::GameInfo& a, const model::GameInfo& b) { return a.name < b.name; });
        for (auto& info : extra) games_.push_back(std::move(info));
    }
    status_.revision++;
}

// ---------------------------------------------------------------- Actions (ui::Model)

void DriveModel::check(const std::string& id) {
    const cloud::ListGame* g = list_.find(id);
    if (!g || !online()) return;
    Job job;
    job.kind = Job::Kind::Check;
    job.games.push_back(taskFor(*g));
    queue(std::move(job));
}

void DriveModel::checkAll() {
    if (!online()) return;
    Job job;
    job.kind = Job::Kind::Check;
    for (const auto& g : list_.games) job.games.push_back(taskFor(g));
    queue(std::move(job));  // même sans jeu : la liste du Drive montre ceux des autres appareils
}

void DriveModel::sync(const std::string& id, SyncMode mode) {
    const cloud::ListGame* g = list_.find(id);
    if (!g || !online()) return;
    Job job;
    job.kind = Job::Kind::Sync;
    job.mode = mode;
    job.games.push_back(taskFor(*g));
    queue(std::move(job));
}

void DriveModel::syncAll(SyncMode mode) {
    if (!online()) return;
    if (list_.games.empty()) {
        addLog(tr("No game is fully set up."));
        return;
    }
    Job job;
    job.kind = Job::Kind::Sync;
    job.mode = mode;
    for (const auto& g : list_.games) job.games.push_back(taskFor(g));
    queue(std::move(job));
}

std::string DriveModel::addGame(const model::NewGame& ng, std::string& err) {
    model::NewGame here = ng;
    here.pcDir.clear();  // pas de dossier du PC sur la Switch
    cloud::ListGame g;
    if (!cloud::makeGame(list_, here, g, err)) return "";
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
    addLog("Google Drive · " + trf("Game added: {0}", g.name));
    states_.erase(id);
    list_.games.push_back(std::move(g));
    saveGames();
    dirty_ = true;
    check(id);
    return id;
}

bool DriveModel::updateGame(const std::string& id, const std::string& key, const std::vector<std::string>& values,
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
        const std::string driveKey = driveOnlyKey(id);
        if (driveKey.empty() || key != "add") {
            err = tr("Game not found");
            return false;
        }
        // Jeu trouvé sur le Drive : ajouté à cette Switch, au même emplacement que sur l'autre appareil.
        const cloud::RemoteGame* r = snap_ ? snap_->find(driveKey) : nullptr;
        if (!r || !r->hasMeta) {
            err = tr("This game's description on Google Drive is damaged: it cannot be added to this Switch.");
            return false;
        }
        model::NewGame ng;
        ng.official = r->meta.loc.kind == agent::Location::Kind::Official;
        ng.name = r->meta.name;
        ng.sdPath = r->meta.loc.path;
        ng.titleId = r->meta.loc.titleId;
        ng.userId = r->meta.loc.userId;
        ng.titleName = r->meta.titleName;
        ng.userName = r->meta.userName;
        return !addGame(ng, err).empty();
    }
    if (key == "name" && values.size() == 1) {
        const std::string name = cloud::gameName(values[0]);
        if (name.empty()) {
            err = tr("Unable to apply the change");
            return false;
        }
        g->name = name;
    } else if (key == "backups" && values.size() == 1) {
        if (!cloud::backupsValue(values[0], g->backupsKeep)) {
            err = tr("Unable to apply the change");
            return false;
        }
    } else if (key == "remove-drive" && values.empty()) {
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
    } else {
        // L'emplacement sur la Switch est l'identité du jeu sur le Drive : il ne change pas.
        err = tr("Unable to apply the change");
        return false;
    }
    saveGames();
    dirty_ = true;
    return true;
}

void DriveModel::setIcon(const std::string& id, const std::string& source, const std::string& value) {
    cloud::ListGame* g = list_.find(id);
    if (!g) return;
    std::string src;
    if (source == "title") src = "title:" + value;
    else if (source == "nro") src = "nro:" + value;
    else if (source != "auto") return;
    if (!cloud::validIconSource(src)) return;
    g->iconSource = src;
    g->iconSend = true;  // faite à la prochaine vérification (tout de suite si connecté)
    saveGames();
    dirty_ = true;
    check(id);
}

void DriveModel::removeGame(const std::string& id) {
    for (auto it = list_.games.begin(); it != list_.games.end(); ++it) {
        if (it->id != id) continue;
        if (states_[id].pending > 0) return;  // l'interface ne le propose pas pendant un transfert
        addLog("Google Drive · " + trf("Game removed from the list: {0}", it->name));
        list_.games.erase(it);
        states_.erase(id);
        saveGames();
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

bool DriveModel::setSettings(const model::Settings& settings, std::string& err) {
    if (settings.driveBackups >= 0 && settings.driveBackups != settings_.driveBackups) {
        if (!online() || !snap_ || settings.driveBackups > cloud::kMaxDriveKeep) {
            err = tr("Unable to apply the change");
            return false;
        }
        queueKeep("", "", settings.driveBackups);
    }
    list_.confirmOverwrite = settings_.confirmOverwrite = settings.confirmOverwrite;
    list_.autoCheck = settings_.autoCheck = settings.autoCheck;
    saveGames();
    dirty_ = true;
    return true;
}

void DriveModel::listSd(const std::string& path, ui::RowsCallback cb) {
    backendCall([this, path, cb] {
        std::string err;
        const proto::Response r =
            agent::checkSdPath(path, false, err) ? backend_.listDir(path) : proto::Response::failure(err);
        cb(r.ok(), r.message, r.rows);
    });
}

void DriveModel::listProfiles(ui::RowsCallback cb) {
    backendCall([this, cb] {
        const proto::Response r = backend_.listProfiles();
        cb(r.ok(), r.message, r.rows);
    });
}

void DriveModel::listTitles(const std::string& userId, ui::RowsCallback cb) {
    backendCall([this, userId, cb] {
        const proto::Response r = backend_.listTitles(userId);
        cb(r.ok(), r.message, r.rows);
    });
}

void DriveModel::listApps(ui::RowsCallback cb) {
    backendCall([this, cb] {
        const proto::Response r = backend_.listApps();
        cb(r.ok(), r.message, r.rows);
    });
}

void DriveModel::listPc(const std::string&, bool, ui::RowsCallback cb) {
    post([cb] { cb(false, tr("Invalid request"), {}); });
}

// ---------------------------------------------------------------- Compte Google

void DriveModel::signIn() {
    if (!started_ || !hasClient() || account_.state != AccountState::SignedOut) return;
    account_ = ui::GoogleAccount();
    account_.state = AccountState::Starting;
    Job job;
    job.kind = Job::Kind::SignIn;
    job.gen = ++signInGen_;
    queue(std::move(job));
}

void DriveModel::cancelSignIn() {
    if (account_.state != AccountState::Starting && account_.state != AccountState::Waiting) return;
    signInGen_++;
    account_ = ui::GoogleAccount();
    dirty_ = true;
}

void DriveModel::signOut() {
    if (account_.state != AccountState::SignedIn) return;
    cancelQueued();
    host_.removeFile(kAccountFile);
    account_ = ui::GoogleAccount();
    snap_.reset();
    scanError_.clear();
    driveIds_.clear();
    // Un autre compte peut avoir d'autres saves : plus de référence, les différences deviennent
    // des conflits (l'utilisateur choisit) au lieu d'être copiées d'office.
    if (cloud::clearReferences(list_)) saveGames();
    dropIcons();
    for (auto& [id, st] : states_) st.lastMessage.clear();
    Job job;
    job.kind = Job::Kind::SignOut;
    queue(std::move(job));
    addLog(tr("Signed out of Google."));
    dirty_ = true;
}

// ================================================================= Thread du Drive

bool DriveModel::onDriveThread() const { return std::this_thread::get_id() == threadId_; }

void DriveModel::progress(const std::string& activity, uint64_t done, uint64_t total) {
    std::lock_guard<std::mutex> lock(progressMutex_);
    activity_ = activity;
    done_ = done;
    total_ = total;
}

Progress DriveModel::progressFor(const std::string& label) {
    progress(label, 0, 0);
    return [this, label](uint64_t done, uint64_t total) { progress(label, done, total); };
}

std::string DriveModel::tempFile(const char* prefix) const {
    if (tempDir_.empty()) return "";
    uint8_t random[8] = {};
    crypto::randomBytes(random, sizeof(random));
    return tempDir_ + "/" + prefix + crypto::toHex(random, sizeof(random)) + ".zip";
}

void DriveModel::run() {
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
            drive_->resetCancel();
        }
        device_ = job.device;
        switch (job.kind) {
            case Job::Kind::SignIn: runSignIn(job.gen); break;
            case Job::Kind::SignOut: {
                std::string token = job.token;
                if (token.empty() || drive_->refreshToken() == token) {
                    if (token.empty()) token = drive_->refreshToken();
                    drive_->setRefreshToken("");
                }
                google::revoke(*http_, token);
                wipe(token);
                wipe(job.token);
                iconsFetched_.clear();  // images de l'ancien compte
                iconsMade_.clear();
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

void DriveModel::runSignIn(unsigned gen) {
    const auto current = [this, gen] { return signInGen_ == gen && !stopping_; };
    const auto shown = [this, gen] {
        return signInGen_ == gen && (account_.state == AccountState::Starting || account_.state == AccountState::Waiting);
    };
    if (!current()) return;
    google::DeviceCode code;
    std::string err;
    auto fail = [this, shown](const std::string& why) {
        post([this, shown, why] {
            if (!shown()) return;
            account_ = ui::GoogleAccount();
            account_.error = why;
            dirty_ = true;
        });
    };
    if (!google::requestDeviceCode(*http_, client_, code, err)) return fail(err);
    const auto expires = std::chrono::steady_clock::now() + std::chrono::seconds(code.expiresIn);
    post([this, shown, userCode = code.userCode, url = code.url, expires] {
        if (!shown()) return;
        account_.state = AccountState::Waiting;
        account_.userCode = userCode;
        account_.url = url;
        account_.expires = expires;
        dirty_ = true;
    });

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
    // Le compte n'est enregistré que par l'interface, et seulement si la tentative compte encore.
    post([this, shown, email, refresh = std::move(tokens.refresh)]() mutable {
        if (!shown()) {
            Job job;
            job.kind = Job::Kind::SignOut;
            job.token = refresh;
            wipe(refresh);
            queue(std::move(job));
            return;
        }
        crypto::Key key{};
        std::string sealed;
        if (accountKey(host_, key)) sealed = seal(key, refresh);
        crypto::wipe(key.data(), key.size());
        wipe(refresh);
        std::string text = "; Google account of MistyFile (Google Drive mode). The key only works on this console.\n";
        std::string safeEmail = email;
        std::replace(safeEmail.begin(), safeEmail.end(), '\n', ' ');
        std::replace(safeEmail.begin(), safeEmail.end(), '\r', ' ');
        text += "email=" + safeEmail + "\nrefresh=" + sealed + "\n";
        const bool saved = !sealed.empty() && host_.saveText(kAccountFile, text);
        account_ = ui::GoogleAccount();
        account_.state = AccountState::SignedIn;
        account_.email = email;
        if (!saved) {
            account_.error = trf("Signed in, but the account could not be saved: {0}",
                                 sealed.empty() ? std::string(tr("this console's key is unavailable"))
                                                : std::string(tr("SD card not writable")));
        }
        addLog(tr("Signed in to Google."));  // sans l'adresse : le journal finit parfois en capture d'écran
        dirty_ = true;
        checkAll();
    });
}

bool DriveModel::describe(const agent::Location& loc, agent::SaveInfo& info, std::string& err) {
    std::lock_guard<std::mutex> lock(backendMutex_);
    info = agent::SaveInfo();
    info.busy = backend_.isBusy(loc);
    bool missing = false;
    auto handle = backend_.openRead(loc, missing, err);
    if (handle) return agent::summarize(handle->reader(), handle->entries, info, err);
    if (missing) return true;  // pas encore de save ici
    if (info.busy) err = busyText();
    return false;
}

void DriveModel::runCheck(const Job& job) {
    progress(tr("Checking Google Drive"), 0, 0);
    auto snap = std::make_shared<cloud::Snapshot>();
    std::string err;
    const bool ok = store_->scan(*snap, err);
    if (ok) store_->tidy(*snap);  // dossiers d'avant la 0.7 rangés dans MistyFile/switch
    if (drive_->cancelled()) err.clear();
    // L'état du Drive tout de suite, puis chaque jeu dès que sa save est lue : la liste se remplit
    // au fur et à mesure au lieu d'attendre la plus grosse save.
    post([this, ok, snap = std::shared_ptr<const cloud::Snapshot>(snap), err] { applyScan(ok, snap, err); });
    size_t done = 0;
    for (const auto& t : job.games) {
        if (drive_->cancelled() || stopping_) break;
        progress(trf("Checking: {0}", t.name), done, job.games.size());
        Outcome o;
        o.localKnown = describe(t.loc, o.local, o.localError);
        post([this, id = t.id, o = std::move(o)] {
            GameState& st = states_[id];
            st.localKnown = o.localKnown;
            st.local = o.local;
            st.localError = o.localError;
            finishGame(id, true, "");
            refreshReferences();
        });
        ++done;
    }
    post([this, ok, games = job.games, done] {
        for (size_t i = done; i < games.size(); ++i) finishGame(games[i].id, true, "");  // arrêt en cours de route
        refreshReferences();
        if (ok) pruneIcons();
    });
    // Les images après les statuts (qui s'affichent sans les attendre).
    if (ok && !drive_->cancelled() && !stopping_) {
        cloud::Snapshot copy = *snap;  // celui de l'interface ne change plus
        if (syncIcons(job, copy)) {
            post([this, s = std::make_shared<const cloud::Snapshot>(std::move(copy))] { applyScan(true, s, ""); });
        }
    }
}

void DriveModel::runSync(const Job& job) {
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
    if (!drive_->cancelled() && !stopping_ && syncIcons(job, snap)) {
        post([this, s = std::make_shared<const cloud::Snapshot>(snap)] { applyScan(true, s, ""); });
    }
    post([this] {
        transfers_--;
        dirty_ = true;
    });
}

// Images des jeux, après les saves (qui s'affichent sans les attendre). Pour chaque jeu de la
// liste, l'image est faite ici (sans le PC, comme en mode local) quand il n'y en a encore nulle
// part, ou quand l'utilisateur en a choisi une : gardée sur la carte SD, puis mise sur le Drive
// dès qu'il y a la save. Sinon l'image du Drive (mise par un autre appareil) est reçue si elle
// est nouvelle ou a changé. Un échec de réseau est sans gravité : refait à la vérification suivante.
bool DriveModel::syncIcons(const Job& job, cloud::Snapshot& snap) {
    bool changed = false;
    std::map<std::string, uint32_t> have = job.iconHave;  // avec les images faites ici
    for (const auto& t : job.games) {
        if (drive_->cancelled() || stopping_) return changed;
        const cloud::RemoteGame* r = snap.find(t.key);
        const uint32_t drive = r && r->hasIcon ? cloud::iconVersion(r->icon.hash) : 0;
        uint32_t& local = have[t.key];  // 0 : aucune image ici
        const bool canSend = r && r->hasSave;
        const bool make = t.iconSend || (drive == 0 && t.iconSource != "auto-none" && (local == 0 || canSend));
        if (!make) continue;
        std::string png;
        auto made = iconsMade_.find(t.key);
        if (!t.iconSend && made != iconsMade_.end()) {
            png = made->second;
        } else if (!makeIcon(t, png)) {
            if (drive_->cancelled() || stopping_) return changed;
            // Rien trouvé : l'image par défaut, sans chercher à chaque vérification.
            post([this, id = t.id, source = t.iconSource, send = t.iconSend] {
                cloud::ListGame* g = list_.find(id);
                if (!g || g->iconSource != source) return;  // changée entre-temps
                if (source.empty()) g->iconSource = "auto-none";
                if (send) {
                    g->iconSend = false;
                    if (!source.empty()) finishGame(id, false, trf("Icon: {0}", tr("No icon found")));
                }
                saveGames();
                dirty_ = true;
            });
            continue;
        }
        iconsMade_[t.key] = png;
        const uint32_t version = cloud::iconVersion(cloud::iconHash(png));
        if (version != local) {
            ui::IconImage image;
            if (png::decode(png, 1024, image.width, image.height, image.rgba)) {
                png::shrink(image.width, image.height, image.rgba, kIconMax);
                image.version = version;
                post([this, key = t.key, image = std::move(image)]() mutable { storeIcon(key, std::move(image)); });
            }
            local = version;
        }
        bool sent = drive == local;
        if (!sent && canSend) {
            std::string err;
            sent = store_->putIcon(snap, t.key, t.meta, png, err);
            if (sent) changed = true;
            else if (!drive_->cancelled()) post([this, err] { addLog("Google Drive · " + trf("Image not sent: {0}", err)); });
        }
        if (sent) iconsMade_.erase(t.key);
        // Choix de l'utilisateur fait : sur le Drive, ou rien encore là-bas (envoyé avec la save).
        if (t.iconSend && (sent || drive == 0)) {
            post([this, id = t.id, source = t.iconSource] {
                cloud::ListGame* g = list_.find(id);
                if (!g || g->iconSource != source || !g->iconSend) return;
                g->iconSend = false;
                saveGames();
            });
        }
    }
    // Images mises sur le Drive par un autre appareil.
    for (const auto& [key, r] : snap.games) {
        if (drive_->cancelled() || stopping_) return changed;
        if (!r.hasIcon || !r.hasSave || job.iconHold.count(key)) continue;
        const uint32_t version = cloud::iconVersion(r.icon.hash);
        auto here = have.find(key);
        auto fetched = iconsFetched_.find(key);
        if ((here != have.end() && here->second == version) ||
            (fetched != iconsFetched_.end() && fetched->second == version)) {
            continue;
        }
        std::string file, err;
        if (!store_->getIcon(r.icon, file, err)) continue;
        iconsFetched_[key] = version;  // même illisible : pas redemandée tant qu'elle ne change pas
        ui::IconImage image;
        if (!png::decode(file, 1024, image.width, image.height, image.rgba)) continue;
        png::shrink(image.width, image.height, image.rgba, kIconMax);
        image.version = version;
        post([this, key = key, image = std::move(image)]() mutable { storeIcon(key, std::move(image)); });
    }
    return changed;
}

// Image d'un jeu cherchée sur cette Switch (source choisie, sinon automatique), en PNG 256 x 256
// au plus : celui mis sur le Drive.
bool DriveModel::makeIcon(const GameTask& task, std::string& png) {
    std::string jpg;
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(backendMutex_);
        gameicon::Finder f;
        f.readIcon = [this](const std::string& kind, const std::string& arg, std::string& jpeg) {
            std::string err;
            return backend_.readIcon(kind, arg, jpeg, err);
        };
        f.listApps = [this](std::vector<proto::Row>& rows) {
            proto::Response r = backend_.listApps();
            if (!r.ok()) return false;
            rows = std::move(r.rows);
            return true;
        };
        f.listDir = [this](const std::string& dir, std::vector<proto::Row>& rows) {
            std::string err;
            if (!agent::checkSdPath(dir, false, err)) return false;
            proto::Response r = backend_.listDir(dir);
            if (!r.ok()) return false;
            rows = std::move(r.rows);
            return true;
        };
        f.stopped = [this] { return drive_->cancelled() || stopping_.load(); };
        found = task.iconSource.empty() || task.iconSource == "auto-none"
                    ? gameicon::findAuto(task.loc, task.name, f, jpg)
                    : gameicon::findSource(task.iconSource, f, jpg);
    }
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;
    if (!found || !jpeg::decode(jpg, 1024, w, h, rgba)) return false;
    png::shrink(w, h, rgba, kIconSend);
    return png::encode(w, h, rgba.data(), png) && png.size() <= cloud::kMaxIconFile;
}

void DriveModel::syncOne(const GameTask& task, SyncMode mode, cloud::Snapshot& snap, Outcome& out) {
    const cloud::RemoteGame* r = snap.find(task.key);
    const bool driveHas = r && r->hasSave;
    out.localKnown = describe(task.loc, out.local, out.localError);
    if (out.local.busy) {
        out.message = busyText();
        return;
    }
    if (!out.localKnown) {
        out.message = trf("Switch: {0}", out.localError);
        return;
    }
    const Verdict v =
        cloud::verdict(out.local.exists, out.local.hashHex, driveHas, driveHas ? r->save.hash : "", task.reference);
    bool nothingOk = false;
    std::string why;
    const cloud::Action action = cloud::decide(mode, v, out.local.exists, driveHas, true, nothingOk, why);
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

bool DriveModel::pushOne(const GameTask& task, cloud::Snapshot& snap, Outcome& out, std::string& err) {
    const TempFile temp{tempFile("mistyfile-up-")};
    if (temp.path.empty()) {
        err = tr("No folder for temporary files on the SD card");
        return false;
    }
    std::fstream file(temp.path, std::ios::in | std::ios::out | std::ios::binary | std::ios::trunc);
    if (!file) {
        err = trf("Unable to write: {0}", temp.path);
        return false;
    }

    // 1. La save de la Switch dans un zip (empreinte calculée en même temps).
    uint64_t zipSize = 0;
    Sha256::Digest digest{};
    uint64_t files = 0;
    uint64_t bytes = 0;
    {
        std::lock_guard<std::mutex> lock(backendMutex_);
        if (backend_.isBusy(task.loc)) {
            err = busyText();
            return false;
        }
        bool missing = false;
        auto handle = backend_.openRead(task.loc, missing, err);
        if (!handle) {
            if (missing) err = tr("No save data at this location on the Switch");
            return false;
        }
        if (handle->entries.empty()) {
            err = tr("The Switch's save data is empty");
            return false;
        }
        for (const auto& e : handle->entries) files += e.isDir ? 0 : 1;
        bytes = totalBytes(handle->entries);
        const std::string label = trf("Compressing: {0}", task.name);
        progress(label, 0, bytes);
        const zip::WriteAt write = [&file](uint64_t offset, const void* data, size_t len) {
            file.seekp(static_cast<std::streamoff>(offset));
            file.write(static_cast<const char*>(data), static_cast<std::streamsize>(len));
            return static_cast<bool>(file);
        };
        if (!zip::zipTree(handle->reader(), handle->entries, write, zipSize, digest, err,
                          [&](uint64_t done, uint64_t total) { progress(label, done, total); })) {
            return false;
        }
    }
    file.flush();
    if (!file) {
        err = trf("Unable to write: {0}", temp.path);
        return false;
    }
    const std::string hash = Sha256::toHex(digest);
    out.localKnown = true;  // la save de la Switch telle qu'envoyée
    out.local = agent::SaveInfo();
    out.local.exists = true;
    out.local.hashHex = hash;
    out.local.files = files;
    out.local.bytes = bytes;
    out.localError.clear();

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
    info.date = cloud::nowText();
    info.from = "switch";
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
    out.from = "switch";
    return true;
}

bool DriveModel::pullOne(const GameTask& task, const cloud::SaveFile& save, Outcome& out, std::string& err) {
    if (save.zipSize > kMaxZip) {
        err = tr("Zip content too large");
        return false;
    }

    // 1. Téléchargement du zip dans un fichier de passage.
    const TempFile temp{tempFile("mistyfile-down-")};
    if (temp.path.empty()) {
        err = tr("No folder for temporary files on the SD card");
        return false;
    }
    std::fstream file(temp.path, std::ios::in | std::ios::out | std::ios::binary | std::ios::trunc);
    if (!file) {
        err = trf("Unable to write: {0}", temp.path);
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

    // 2. Décompression vers l'emplacement temporaire du backend (la save n'est pas touchée),
    //    vérification, puis copie de sécurité et remplacement par le backend.
    std::string note;
    {
        std::lock_guard<std::mutex> lock(backendMutex_);
        if (backend_.isBusy(task.loc)) {
            err = busyText();
            return false;
        }
        auto handle = backend_.openWrite(task.loc, err);
        if (!handle) return false;
        const zip::ReadAt read = [&file](uint64_t offset, void* buf, size_t len) -> size_t {
            file.clear();
            file.seekg(static_cast<std::streamoff>(offset));
            file.read(static_cast<char*>(buf), static_cast<std::streamsize>(len));
            return static_cast<size_t>(file.gcount());
        };
        Sha256::Digest digest{};
        const std::string unpack = trf("Unpacking: {0}", task.name);
        if (!zip::unzipTree(read, written, handle->writer(), digest, err,
                            [&](uint64_t done, uint64_t total) { progress(unpack, done, total); })) {
            return false;
        }
        if (Sha256::toHex(digest) != save.hash) {
            err = tr("The save data received does not match the one sent to Google Drive: nothing was changed");
            return false;
        }
        if (agent::isEmptyTreeDigest(digest)) {
            err = tr("Google Drive's save data is empty: refused");
            return false;
        }
        if (!handle->install(digest, progressFor(trf("Installing: {0}", task.name)), note, err)) return false;
    }
    file.close();
    std::string ignored;
    out.localKnown = describe(task.loc, out.local, ignored);
    out.ok = true;
    out.message = tr("Received from Google Drive.");
    if (!note.empty()) out.message += " " + note;
    out.hash = save.hash;
    out.from = "drive";
    return true;
}

void DriveModel::runTrash(const Job& job) {
    progress(tr("Moving to the Google Drive trash"), 0, 0);
    auto snap = std::make_shared<cloud::Snapshot>();
    std::string err;
    const bool ok = store_->scan(*snap, err) && store_->trashGame(*snap, job.key, err);
    post([this, ok, err, id = job.id, key = job.key, snap = std::shared_ptr<const cloud::Snapshot>(snap)] {
        if (ok) {
            applyScan(true, snap, "");
            driveIds_.erase(key);
            addLog("Google Drive · " + std::string(tr("Game moved to the Google Drive trash.")));
        }
        if (!ok) addLog("Google Drive · " + err);
        finishGame(id, ok, ok ? std::string() : trf("Google Drive: {0}", err));
        transfers_--;
    });
}

void DriveModel::runKeep(const Job& job) {
    progress(tr("Saving the setting on Google Drive"), 0, 0);
    auto snap = std::make_shared<cloud::Snapshot>();
    std::string err;
    const bool scanned = store_->scan(*snap, err);
    const bool ok = scanned && store_->setKeep(*snap, job.key, job.keep, err);
    if (drive_->cancelled()) err.clear();
    post([this, scanned, ok, err, id = job.id, snap = std::shared_ptr<const cloud::Snapshot>(snap)] {
        // Relue : montre ce qui est vraiment enregistré (l'ancienne valeur si cela a échoué).
        applyScan(scanned, scanned ? snap : nullptr, scanned ? std::string() : err);
        if (!ok && !err.empty()) addLog("Google Drive · " + err);
        if (!id.empty()) finishGame(id, ok, ok || err.empty() ? std::string() : trf("Google Drive: {0}", err));
    });
}

}  // namespace sb::remote
