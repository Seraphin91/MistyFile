#include "drive_list.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <ctime>
#include <set>

#include "cloud.hpp"
#include "crypto.hpp"
#include "i18n.hpp"
#include "json.hpp"

namespace sb::cloud {

namespace {

constexpr size_t kMaxName = 200;
constexpr size_t kMaxPcDir = 4096;

std::string trim(const std::string& text) {
    const size_t a = text.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    const size_t b = text.find_last_not_of(" \t\r\n");
    return text.substr(a, b - a + 1);
}

// Texte affiché ou écrit sur une ligne : sans caractère de contrôle, longueur bornée.
std::string clean(const std::string& text, size_t max) {
    std::string out;
    out.reserve(std::min(text.size(), max));
    for (char c : text) {
        if (out.size() >= max) break;
        out += static_cast<unsigned char>(c) < 0x20 ? ' ' : c;
    }
    return out;
}

bool validFrom(const std::string& from) { return from == "pc" || from == "switch" || from == "drive"; }

json::Value toJson(const ListGame& g) {
    json::Value v = json::Value::object();
    v.set("id", g.id);
    v.set("name", g.name);
    if (g.loc.kind == agent::Location::Kind::Official) {
        v.set("kind", "official");
        v.set("titleId", g.loc.titleId);
        v.set("userId", g.loc.userId);
        v.set("titleName", g.titleName);
        v.set("userName", g.userName);
    } else {
        v.set("kind", "sd");
        v.set("path", g.loc.path);
    }
    if (!g.pcDir.empty()) v.set("pcDir", g.pcDir);
    v.set("hash", g.hash);
    v.set("sync", g.sync);
    v.set("from", g.from);
    v.set("backups", g.backupsKeep);
    if (!g.icon.empty()) v.set("icon", g.icon);
    if (!g.iconSource.empty()) v.set("iconSource", g.iconSource);
    if (g.iconSend) v.set("iconSend", true);
    return v;
}

bool fromJson(const json::Value& v, ListGame& g) {
    g = ListGame();
    if (!v.isObject()) return false;
    g.id = v["id"].str();
    g.name = clean(trim(v["name"].str()), kMaxName);
    if (!validListId(g.id) || g.name.empty()) return false;
    std::string err;
    const std::string kind = v["kind"].str();
    if (kind == "official") {
        g.loc.kind = agent::Location::Kind::Official;
        g.loc.titleId = v["titleId"].str();
        g.loc.userId = v["userId"].str();
        if (!agent::isHex(g.loc.titleId, 16) || !agent::isHex(g.loc.userId, 32)) return false;
        g.titleName = clean(v["titleName"].str(), kMaxName);
        g.userName = clean(v["userName"].str(), kMaxName);
    } else if (kind == "sd") {
        g.loc.kind = agent::Location::Kind::Sd;
        g.loc.path = agent::normalizeSdPath(v["path"].str());
        if (!agent::checkSdPath(g.loc.path, true, err)) return false;
    } else {
        return false;
    }
    g.pcDir = v["pcDir"].str();
    if (g.pcDir.size() > kMaxPcDir || clean(g.pcDir, kMaxPcDir) != g.pcDir) g.pcDir.clear();
    g.hash = v["hash"].str();
    if (!agent::isHex(g.hash, 64)) g.hash.clear();
    g.sync = clean(v["sync"].str(), 32);
    g.from = v["from"].str();
    if (!validFrom(g.from)) g.from.clear();
    g.backupsKeep = static_cast<int>(std::clamp<long long>(v["backups"].integer(-1), -1, 100));
    g.icon = v["icon"].str();
    if (!agent::isHex(g.icon, 8)) g.icon.clear();
    g.iconSource = v["iconSource"].str();
    if (!validIconSource(g.iconSource)) g.iconSource.clear();
    g.iconSend = v["iconSend"].boolean(false);
    return true;
}

// Nom d'un jeu ajouté sans nom : celui du jeu, ou le dossier de la save.
std::string autoName(const model::NewGame& ng) {
    if (ng.official) return !ng.titleName.empty() ? ng.titleName : ng.titleId;
    const std::string path = agent::normalizeSdPath(ng.sdPath);
    std::vector<std::string> parts;
    for (size_t start = path.find(":/") == std::string::npos ? 0 : path.find(":/") + 2, end; start < path.size();
         start = end + 1) {
        end = path.find('/', start);
        if (end == std::string::npos) end = path.size();
        if (end > start) parts.push_back(path.substr(start, end - start));
    }
    if (parts.empty()) return tr("New game");
    std::string last = parts.back();
    std::string lower = last;
    for (auto& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if ((lower == "save" || lower == "saves" || lower == "savedata" || lower == "save_data") && parts.size() > 1) {
        last = parts[parts.size() - 2];
    }
    return last;
}

}  // namespace

ListGame* GameList::find(const std::string& id) {
    for (auto& g : games) {
        if (g.id == id) return &g;
    }
    return nullptr;
}

const ListGame* GameList::find(const std::string& id) const { return const_cast<GameList*>(this)->find(id); }

const ListGame* GameList::findKey(const std::string& key) const {
    for (const auto& g : games) {
        if (gameKey(g.loc) == key) return &g;
    }
    return nullptr;
}

bool listFromJson(const std::string& text, GameList& out) {
    GameList list;
    json::Value root;
    std::string err;
    if (text.empty()) {
        out = std::move(list);
        return true;
    }
    if (!json::parse(text, root, err) || !root.isObject() || !root["games"].isArray()) return false;
    list.confirmOverwrite = root["confirmOverwrite"].boolean(true);
    list.autoCheck = root["autoCheck"].boolean(true);
    std::set<std::string> ids, keys;
    for (const auto& item : root["games"].items()) {
        if (list.games.size() >= kMaxListGames) break;
        ListGame g;
        if (!fromJson(item, g)) continue;
        if (!ids.insert(g.id).second || !keys.insert(gameKey(g.loc)).second) continue;  // doublon
        list.games.push_back(std::move(g));
    }
    out = std::move(list);
    return true;
}

std::string listToJson(const GameList& list) {
    json::Value root = json::Value::object();
    root.set("mistyfile", 1);
    root.set("confirmOverwrite", list.confirmOverwrite);
    root.set("autoCheck", list.autoCheck);
    json::Value games = json::Value::array();
    for (const auto& g : list.games) games.push(toJson(g));
    root.set("games", std::move(games));
    return root.dump(true) + "\n";
}

bool validListId(const std::string& id) { return agent::isHex(id, 16); }

std::string newListId(const GameList& list, const std::function<bool(const std::string&)>& taken) {
    for (int attempt = 0; attempt < 100; ++attempt) {
        uint8_t random[8] = {};
        if (!crypto::randomBytes(random, sizeof(random))) return "";
        const std::string id = crypto::toHex(random, sizeof(random));
        if (!list.find(id) && !(taken && taken(id))) return id;
    }
    return "";
}

bool makeGame(const GameList& list, const model::NewGame& ng, ListGame& out, std::string& err) {
    ListGame g;
    if (ng.official) {
        if (!agent::isHex(ng.titleId, 16) || !agent::isHex(ng.userId, 32)) {
            err = tr("Choose the game and user on the Switch.");
            return false;
        }
        g.loc.kind = agent::Location::Kind::Official;
        g.loc.titleId = ng.titleId;
        g.loc.userId = ng.userId;
        g.titleName = clean(ng.titleName, kMaxName);
        g.userName = clean(ng.userName, kMaxName);
    } else {
        g.loc.kind = agent::Location::Kind::Sd;
        g.loc.path = agent::normalizeSdPath(trim(ng.sdPath));
        if (!agent::checkSdPath(g.loc.path, true, err)) return false;
    }
    if (list.games.size() >= kMaxListGames) {
        err = tr("Too many games");
        return false;
    }
    if (const ListGame* other = list.findKey(gameKey(g.loc))) {
        err = trf("This save location is already used by \"{0}\"", other->name);
        return false;
    }
    g.name = clean(trim(ng.name), kMaxName);
    if (g.name.empty()) g.name = clean(trim(autoName(ng)), kMaxName);
    if (g.name.empty()) g.name = tr("New game");
    g.pcDir = ng.pcDir;
    out = std::move(g);
    return true;
}

std::string gameName(const std::string& text) { return clean(trim(text), kMaxName); }

bool backupsValue(const std::string& text, int& out) {
    if (text.empty() || text.size() > 3) return false;
    if (text != "-1" && !std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; })) return false;
    const int n = std::atoi(text.c_str());
    if (n < -1 || n > 100) return false;
    out = n;
    return true;
}

bool validIconSource(const std::string& source) {
    if (source.empty() || source == "auto-none") return true;
    if (source.rfind("title:", 0) == 0) return agent::isHex(source.substr(6), 16);
    if (source.rfind("nro:", 0) != 0) return false;
    const std::string path = source.substr(4);
    std::string err;
    if (path.size() < 5 || agent::normalizeSdPath(path) != path || !agent::checkSdPath(path, false, err)) return false;
    std::string ext = path.substr(path.size() - 4);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext == ".nro";
}

bool recordCopy(ListGame& g, const std::string& hash, const std::string& from) {
    if (g.hash == hash && from.empty()) return false;
    g.hash = hash;
    if (!from.empty()) {  // vide : déjà identiques des deux côtés, seule la référence change
        g.sync = nowText();
        g.from = from;
    }
    return true;
}

bool clearReferences(GameList& list) {
    bool changed = false;
    for (auto& g : list.games) {
        changed = changed || !g.hash.empty() || !g.icon.empty();
        g.hash.clear();
        g.icon.clear();
    }
    return changed;
}

std::string nowText() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "%d/%m/%Y %H:%M", &local);
    return buf;
}

}  // namespace sb::cloud
