#include "remote_model.hpp"

#include <algorithm>
#include <cstdlib>
#include <sstream>
#include <thread>

#include "i18n.hpp"

namespace sb::remote {
namespace {

using proto::Op;
using proto::Response;

constexpr int kReplyTimeoutMs = 10000;
constexpr auto kPollEvery = std::chrono::milliseconds(400);
constexpr int kIconMax = 128;  // côté de l'image gardée (en mémoire et sur la carte SD)
const char* const kCacheHeader = "MistyFile offline 1";

// Champs séparés par des tabulations ; \ \t \n \r échappés.
std::string escapeField(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (char c : text) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '\t': out += "\\t"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            default: out += c;
        }
    }
    return out;
}

std::vector<std::string> splitFields(const std::string& line) {
    std::vector<std::string> out(1);
    for (size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (c == '\t') {
            out.emplace_back();
        } else if (c == '\\' && i + 1 < line.size()) {
            const char n = line[++i];
            out.back() += n == 't' ? '\t' : n == 'n' ? '\n' : n == 'r' ? '\r' : n;
        } else {
            out.back() += c;
        }
    }
    return out;
}

std::string cacheLine(const char* kind, const proto::Row& row) {
    std::string out = kind;
    for (const auto& field : row) out += "\t" + escapeField(field);
    return out + "\n";
}

// Ce qui ne vaut que pendant la connexion (transfert en cours, jeu ouvert) n'est pas gardé.
model::GameInfo settled(model::GameInfo g) {
    g.pending = 0;
    if (g.verdict == model::Verdict::Busy) g.verdict = model::Verdict::Unknown;
    return g;
}

// Réduit l'image (moyenne de blocs, pondérée par l'opacité : pas de bord sombre).
void shrinkIcon(ui::IconImage& image) {
    const int f = std::max((image.width + kIconMax - 1) / kIconMax, (image.height + kIconMax - 1) / kIconMax);
    if (f <= 1) return;
    const int w = image.width / f, h = image.height / f;
    std::vector<uint8_t> out(static_cast<size_t>(w) * h * 4);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            uint64_t r = 0, g = 0, b = 0, a = 0;
            for (int dy = 0; dy < f; ++dy) {
                const uint8_t* p = &image.rgba[(static_cast<size_t>(y * f + dy) * image.width + x * f) * 4];
                for (int dx = 0; dx < f; ++dx, p += 4) {
                    r += uint64_t(p[0]) * p[3];
                    g += uint64_t(p[1]) * p[3];
                    b += uint64_t(p[2]) * p[3];
                    a += p[3];
                }
            }
            uint8_t* o = &out[(static_cast<size_t>(y) * w + x) * 4];
            o[0] = a ? static_cast<uint8_t>(r / a) : 0;
            o[1] = a ? static_cast<uint8_t>(g / a) : 0;
            o[2] = a ? static_cast<uint8_t>(b / a) : 0;
            o[3] = static_cast<uint8_t>(a / (static_cast<uint64_t>(f) * f));
        }
    }
    image.width = w;
    image.height = h;
    image.rgba = std::move(out);
}

}  // namespace

void RemoteModel::attach(std::unique_ptr<net::TcpStream> control) {
    conn_ = std::move(control);
    haveState_ = false;
    lost_ = false;
    status_ = model::Status();
    iconTried_.clear();  // les images gardées restent : seules celles qui ont changé sont redemandées
    nextPoll_ = Clock::time_point{};
    pollState();
}

void RemoteModel::detach() {
    conn_.reset();
    haveState_ = false;
    status_ = model::Status();
    games_ = known_;  // dernier état connu, affiché hors ligne
    updateShown();
}

void RemoteModel::fail(const std::string& why) {
    if (!conn_) return;
    conn_.reset();
    haveState_ = false;
    lost_ = true;
    status_ = model::Status();
    games_ = known_;
    updateShown();
    log(why);
}

bool RemoteModel::call(Op op, const std::vector<std::string>& args, Response& r, std::string& err, std::string* blob) {
    if (!conn_) {
        err = tr("Not connected to the PC");
        return false;
    }
    proto::Request req;
    req.op = op;
    req.args = args;
    if (!proto::sendRequest(*conn_, req)) {
        err = tr("Connection to the PC lost");
        fail(err);
        return false;
    }
    if (!conn_->waitReadable(kReplyTimeoutMs) || !proto::recvResponse(*conn_, r)) {
        err = tr("The PC is not responding anymore");
        fail(err);
        return false;
    }
    if (blob && r.ok() && !proto::recvBlob(*conn_, *blob)) {
        err = tr("Connection to the PC lost");
        fail(err);
        return false;
    }
    return true;
}

void RemoteModel::simple(Op op, const std::vector<std::string>& args) {
    Response r;
    std::string err;
    if (call(op, args, r, err) && !r.ok()) log(r.message);
    pollState();
}

bool RemoteModel::checkAlive(int timeoutMs) {
    if (!conn_) return false;
    proto::Request req;
    req.op = Op::CtlState;
    req.args = {std::to_string(haveState_ ? status_.revision : 0)};
    proto::Response r;
    if (!proto::sendRequest(*conn_, req) || !conn_->waitReadable(timeoutMs) || !proto::recvResponse(*conn_, r)) {
        fail(tr("The PC is not responding anymore"));
        return false;
    }
    nextPoll_ = Clock::now();  // l'état complet sera relu tout de suite
    return true;
}

bool RemoteModel::pollState() {
    nextPoll_ = Clock::now() + kPollEvery;
    Response r;
    std::string err;
    if (!call(Op::CtlState, {std::to_string(haveState_ ? status_.revision : 0)}, r, err)) return false;
    if (!r.ok()) {
        log(trf("PC: {0}", r.message));
        return false;
    }
    if (r.message == "same" && haveState_) {
        if (status_.switchConnected) lastContact_ = std::time(nullptr);
        return true;
    }
    if (r.rows.size() < 2) return false;
    model::Status st;
    model::Settings set;
    if (!model::fromRow(r.rows[0], st) || !model::fromRow(r.rows[1], set)) return false;
    std::vector<model::GameInfo> games;
    for (size_t i = 2; i < r.rows.size(); ++i) {
        model::GameInfo g;
        if (model::fromRow(r.rows[i], g)) games.push_back(std::move(g));
    }
    status_ = st;
    settings_ = set;
    remember(games);
    games_ = std::move(games);
    haveState_ = true;
    if (st.switchConnected || lastContact_ == 0) lastContact_ = std::time(nullptr);
    ++stateVersion_;
    updateShown();
    return true;
}

void RemoteModel::remember(const std::vector<model::GameInfo>& games) {
    std::vector<model::GameInfo> next;
    next.reserve(games.size());
    for (const auto& g : games) {
        model::GameInfo k = settled(g);
        auto old = std::find_if(known_.begin(), known_.end(), [&](const model::GameInfo& o) { return o.id == g.id; });
        if (old != known_.end()) {
            if (k.verdict == model::Verdict::Unknown) {
                k.verdict = old->verdict;
                k.errorText = old->errorText;
            }
            if (!k.swKnown && old->swKnown) {
                k.swKnown = true;
                k.swExists = old->swExists;
                k.swFiles = old->swFiles;
                k.swBytes = old->swBytes;
                k.swHash = old->swHash;
            }
            if (!k.pcKnown && old->pcKnown) {
                k.pcKnown = true;
                k.pcExists = old->pcExists;
                k.pcFiles = old->pcFiles;
                k.pcBytes = old->pcBytes;
                k.pcHash = old->pcHash;
            }
        }
        next.push_back(std::move(k));
    }
    known_ = std::move(next);
}

void RemoteModel::setLocalActivity(bool busy, const std::string& text, uint64_t done, uint64_t total) {
    localBusy_ = busy;
    localText_ = text;
    localDone_ = done;
    localTotal_ = total;
    updateShown();
}

void RemoteModel::updateShown() {
    shown_ = status_;
    if (localBusy_) {
        shown_.busy = true;
        shown_.activity = localText_;
        shown_.done = localDone_;
        shown_.total = localTotal_;
    }
}

void RemoteModel::service() {
    // Rappels des listes (jamais pendant l'appel qui les a demandés).
    while (!deferred_.empty()) {
        std::vector<std::function<void()>> run;
        run.swap(deferred_);
        for (auto& fn : run) fn();
    }
    if (!conn_) return;
    if (Clock::now() >= nextPoll_ && !pollState()) return;

    // Une image à la fois, pour ne pas bloquer l'écran.
    for (const auto& g : games_) {
        if (g.iconVersion == 0 || !wanted_.count(g.id)) continue;
        auto have = icons_.find(g.id);
        if (have != icons_.end() && have->second.version == g.iconVersion) continue;
        auto tried = iconTried_.find(g.id);
        if (tried != iconTried_.end() && tried->second == g.iconVersion) continue;
        iconTried_[g.id] = g.iconVersion;
        Response r;
        std::string err, blob;
        if (!call(Op::CtlGetIcon, {g.id}, r, err, &blob)) return;
        if (!r.ok() || r.rows.empty() || r.rows[0].size() < 3) break;
        ui::IconImage image;
        image.width = std::atoi(r.rows[0][0].c_str());
        image.height = std::atoi(r.rows[0][1].c_str());
        image.version = static_cast<uint32_t>(std::strtoul(r.rows[0][2].c_str(), nullptr, 10));
        if (image.width <= 0 || image.height <= 0 || image.width > 1024 || image.height > 1024 ||
            blob.size() != static_cast<size_t>(image.width) * image.height * 4) {
            break;
        }
        image.rgba.assign(blob.begin(), blob.end());
        shrinkIcon(image);
        if (saveIcon) saveIcon(g.id, image);
        icons_[g.id] = std::move(image);
        break;
    }
    wanted_.clear();
}

// ================================================================= Actions (faites par le PC)

void RemoteModel::sync(const std::string& id, model::SyncMode mode) { simple(Op::CtlSync, {id, model::modeName(mode)}); }
void RemoteModel::syncAll(model::SyncMode mode) { simple(Op::CtlSyncAll, {model::modeName(mode)}); }
void RemoteModel::check(const std::string& id) { simple(Op::CtlCheck, {id}); }
void RemoteModel::checkAll() { simple(Op::CtlCheckAll, {}); }
void RemoteModel::removeGame(const std::string& id) { simple(Op::CtlRemoveGame, {id}); }
void RemoteModel::setIcon(const std::string& id, const std::string& source, const std::string& value) {
    simple(Op::CtlSetIcon, {id, source, value});
}

std::string RemoteModel::addGame(const model::NewGame& game, std::string& err) {
    Response r;
    if (!call(Op::CtlAddGame, model::toArgs(game), r, err)) return "";
    if (!r.ok()) {
        err = r.message;
        return "";
    }
    pollState();
    // Le PC publie son état à chaque image : on attend un peu que le nouveau jeu y soit.
    for (int i = 0; i < 15 && conn_ && !r.message.empty() && !find(r.message); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        pollState();
    }
    return r.message;
}

bool RemoteModel::updateGame(const std::string& id, const std::string& key, const std::vector<std::string>& values,
                             std::string& err) {
    std::vector<std::string> args = {id, key};
    args.insert(args.end(), values.begin(), values.end());
    Response r;
    if (!call(Op::CtlUpdateGame, args, r, err)) return false;
    if (!r.ok()) {
        err = r.message;
        return false;
    }
    pollState();
    return true;
}

bool RemoteModel::setSettings(const model::Settings& s, std::string& err) {
    Response r;
    if (!call(Op::CtlSetSettings, model::toRow(s), r, err)) return false;
    if (!r.ok()) {
        err = r.message;
        return false;
    }
    pollState();
    return true;
}

const ui::IconImage* RemoteModel::icon(const std::string& id) {
    wanted_.insert(id);
    auto it = icons_.find(id);
    if (it == icons_.end() && loadIcon && iconLoaded_.insert(id).second) {
        ui::IconImage image;
        if (loadIcon(id, image)) it = icons_.emplace(id, std::move(image)).first;
    }
    return it == icons_.end() ? nullptr : &it->second;
}

// ================================================================= Hors ligne

std::string RemoteModel::exportCache(bool contentOnly) const {
    std::string out;
    if (!contentOnly) {
        out += kCacheHeader;
        out += "\nsaved\t" + std::to_string(static_cast<long long>(lastContact_)) + "\n";
    }
    out += cacheLine("settings", model::toRow(settings_));
    for (const auto& g : known_) out += cacheLine("game", model::toRow(g));
    return out;
}

bool RemoteModel::importCache(const std::string& text) {
    if (conn_) return false;
    std::istringstream in(text);
    std::string line;
    if (!std::getline(in, line) || line != kCacheHeader) return false;
    std::time_t saved = 0;
    model::Settings settings = settings_;
    std::vector<model::GameInfo> games;
    while (std::getline(in, line)) {
        std::vector<std::string> fields = splitFields(line);
        const std::string kind = fields.front();
        fields.erase(fields.begin());
        if (kind == "saved" && !fields.empty()) {
            saved = static_cast<std::time_t>(std::strtoll(fields[0].c_str(), nullptr, 10));
        } else if (kind == "settings") {
            model::fromRow(fields, settings);
        } else if (kind == "game") {
            model::GameInfo g;
            if (model::fromRow(fields, g)) games.push_back(settled(g));
        }
    }
    if (saved == 0) return false;
    lastContact_ = saved;
    settings_ = settings;
    known_ = games;
    games_ = std::move(games);
    updateShown();
    return true;
}

std::string RemoteModel::offlineSince() const {
    if (online() || lastContact_ == 0 || games_.empty()) return "";
    const std::tm* local = std::localtime(&lastContact_);
    char buf[32] = {};
    if (local) std::strftime(buf, sizeof(buf), "%d/%m/%Y %H:%M", local);
    return buf;
}

// "MFI1", largeur et hauteur (16 bits), version (32 bits), puis les pixels RGBA.
std::string RemoteModel::encodeIcon(const ui::IconImage& image) {
    std::string out = "MFI1";
    auto put = [&out](uint32_t v, int bytes) {
        for (int i = 0; i < bytes; ++i) out += static_cast<char>((v >> (8 * i)) & 0xFF);
    };
    put(static_cast<uint32_t>(image.width), 2);
    put(static_cast<uint32_t>(image.height), 2);
    put(image.version, 4);
    out.append(reinterpret_cast<const char*>(image.rgba.data()), image.rgba.size());
    return out;
}

bool RemoteModel::decodeIcon(const std::string& data, ui::IconImage& image) {
    if (data.size() < 12 || data.compare(0, 4, "MFI1") != 0) return false;
    auto get = [&data](size_t at, int bytes) {
        uint32_t v = 0;
        for (int i = 0; i < bytes; ++i) v |= static_cast<uint32_t>(static_cast<uint8_t>(data[at + i])) << (8 * i);
        return v;
    };
    image.width = static_cast<int>(get(4, 2));
    image.height = static_cast<int>(get(6, 2));
    image.version = get(8, 4);
    if (image.width <= 0 || image.height <= 0 || image.width > kIconMax || image.height > kIconMax ||
        data.size() != 12 + static_cast<size_t>(image.width) * image.height * 4) {
        return false;
    }
    image.rgba.assign(data.begin() + 12, data.end());
    return true;
}

// ================================================================= Listes

void RemoteModel::listSd(const std::string& path, ui::RowsCallback cb) {
    std::string err;
    Response r;
    if (agent::checkSdPath(path, false, err)) r = local_.listDir(path);
    else r = Response::failure(err);
    defer([cb, r] { cb(r.ok(), r.message, r.rows); });
}

void RemoteModel::listProfiles(ui::RowsCallback cb) {
    const Response r = local_.listProfiles();
    defer([cb, r] { cb(r.ok(), r.message, r.rows); });
}

void RemoteModel::listTitles(const std::string& userId, ui::RowsCallback cb) {
    const Response r = local_.listTitles(userId);
    defer([cb, r] { cb(r.ok(), r.message, r.rows); });
}

void RemoteModel::listApps(ui::RowsCallback cb) {
    const Response r = local_.listApps();
    defer([cb, r] { cb(r.ok(), r.message, r.rows); });
}

void RemoteModel::listPc(const std::string& path, bool withImages, ui::RowsCallback cb) {
    listPcFiles(path, withImages ? "images" : "", std::move(cb));
}

void RemoteModel::listPcFiles(const std::string& path, const std::string& files, ui::RowsCallback cb) {
    Response r;
    std::string err;
    std::vector<std::string> args = {path};
    if (!files.empty()) args.push_back(files);
    bool ok = call(Op::CtlListPcDir, args, r, err);
    if (ok && !r.ok()) {
        ok = false;
        err = r.message;
    }
    defer([cb, ok, err, r] { cb(ok, err, r.rows); });
}

}  // namespace sb::remote
