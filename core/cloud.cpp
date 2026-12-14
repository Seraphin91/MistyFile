#include "cloud.hpp"

#include <algorithm>
#include <cstring>
#include <set>

#include "i18n.hpp"
#include "sha256.hpp"

namespace sb::cloud {
namespace {

constexpr const char* kProp = "mf";  // type d'élément : root, game, save, old, icon
constexpr const char* kIconName = "icon.png";
constexpr const char* kRootName = "MistyFile";
constexpr size_t kMaxName = 200;

// Texte venu du Drive : sans caractères de contrôle, au plus max octets (coupé entre deux lettres).
std::string cleanText(const std::string& text, size_t max) {
    size_t cut = text.size();
    if (cut > max) {
        cut = max;
        while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80) --cut;
    }
    std::string out = text.substr(0, cut);
    for (auto& c : out) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u < 0x20 || u == 0x7F) c = ' ';
    }
    return out;
}

bool toNumber(const std::string& text, uint64_t& out) {
    if (text.empty() || text.size() > 19) return false;
    uint64_t n = 0;
    for (char c : text) {
        if (c < '0' || c > '9') return false;
        n = n * 10 + static_cast<uint64_t>(c - '0');
    }
    out = n;
    return true;
}

std::string lower(std::string text) {
    for (auto& c : text) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return text;
}

std::string prop(const google::File& f, const char* key) {
    auto it = f.props.find(key);
    return it == f.props.end() ? std::string() : it->second;
}

// Nombre de copies venu du Drive : 0 à kMaxDriveKeep, sinon -1 (pas choisi, ou illisible).
int keepProp(const google::File& f) {
    uint64_t n = 0;
    return toNumber(prop(f, "keep"), n) && n <= static_cast<uint64_t>(kMaxDriveKeep) ? static_cast<int>(n) : -1;
}

bool parseSave(const google::File& f, SaveFile& out) {
    SaveFile s;
    s.id = f.id;
    s.parent = f.parent;
    s.old = prop(f, kProp) == "old";
    s.hash = lower(prop(f, "hash"));
    if (!agent::isHex(s.hash, 64) || f.size == 0) return false;
    if (!toNumber(prop(f, "files"), s.files) || !toNumber(prop(f, "bytes"), s.bytes)) return false;
    s.zipSize = f.size;
    s.date = cleanText(prop(f, "date"), 32);
    s.from = prop(f, "from");
    if (s.from != "switch" && s.from != "3ds") s.from = "pc";
    s.device = cleanText(prop(f, "dev"), 60);
    s.created = f.created;
    out = std::move(s);
    return true;
}

// Ancienne version : "jj/mm/aaaa hh:mm" -> "aaaa-mm-jj hh.mm" (triable, permis dans un nom de fichier).
std::string nameDate(const SaveFile& s) {
    const std::string& d = s.date;
    if (d.size() == 16 && d[2] == '/' && d[5] == '/' && d[10] == ' ' && d[13] == ':') {
        return d.substr(6, 4) + "-" + d.substr(3, 2) + "-" + d.substr(0, 2) + " " + d.substr(11, 2) + "." +
               d.substr(14, 2);
    }
    if (s.created.size() >= 16) {
        std::string c = s.created.substr(0, 16);
        c[10] = ' ';
        c[13] = '.';
        return c + " UTC";
    }
    return "old";
}

// Devant la clé d'un jeu : rien pour la Switch (clés des versions 1.0).
std::string keyPrefix(Platform p) { return p == Platform::Switch ? std::string() : platformKey(p) + std::string("-"); }

}  // namespace

std::string gameKey(const agent::Location& loc) {
    // Identifiants en minuscules, chemin de la carte SD sans différence de casse (FAT, exFAT).
    using Kind = agent::Location::Kind;
    std::string id;
    switch (loc.kind) {
        case Kind::Official: id = "official/" + lower(loc.titleId) + "/" + lower(loc.userId); break;
        case Kind::Ctr: id = "title/" + lower(loc.titleId) + (loc.card ? "/card" : ""); break;
        case Kind::Sd:
        case Kind::Nds: id = "sd/" + lower(agent::normalizeSdPath(loc.path)); break;
    }
    Sha256 sha;
    sha.update(id.data(), id.size());
    return keyPrefix(loc.platform()) + Sha256::toHex(sha.finish());
}

bool validKey(const std::string& key) {
    const size_t start = keyPrefix(platformOfKey(key)).size();
    if (key.size() != start + 64) return false;
    return std::all_of(key.begin() + static_cast<std::ptrdiff_t>(start), key.end(),
                       [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

Platform platformOfKey(const std::string& key) {
    for (Platform p : {Platform::Ctr, Platform::Nds}) {
        const std::string prefix = keyPrefix(p);
        if (key.compare(0, prefix.size(), prefix) == 0) return p;
    }
    return Platform::Switch;
}

void locationToJson(json::Value& v, const agent::Location& loc, const std::string& titleName,
                    const std::string& userName) {
    using Kind = agent::Location::Kind;
    switch (loc.kind) {
        case Kind::Official:
            v.set("kind", "official");
            v.set("titleId", loc.titleId);
            v.set("userId", loc.userId);
            v.set("titleName", titleName);
            v.set("userName", userName);
            break;
        case Kind::Ctr:
            v.set("kind", "3ds");
            v.set("titleId", loc.titleId);
            if (loc.card) v.set("card", true);
            v.set("titleName", titleName);
            break;
        case Kind::Sd:
        case Kind::Nds:
            v.set("kind", loc.kind == Kind::Nds ? "nds" : "sd");
            v.set("path", loc.path);
            break;
    }
}

bool locationFromJson(const json::Value& v, agent::Location& loc, std::string& titleName, std::string& userName) {
    const std::string kind = v["kind"].str();
    std::vector<std::string> args = {kind};
    if (kind == "official" || kind == "3ds") args.push_back(v["titleId"].str());
    if (kind == "official") args.push_back(v["userId"].str());
    if (kind == "sd" || kind == "nds") args.push_back(v["path"].str());
    if (kind == "3ds" && v["card"].boolean(false)) args.push_back("card");
    std::string err;
    agent::Location l;
    if (!agent::Location::fromArgs(args, l, err) || l.path.size() > 1024) return false;
    loc = std::move(l);
    titleName = cleanText(v["titleName"].str(), kMaxName);
    userName = cleanText(v["userName"].str(), kMaxName);
    return true;
}

std::string metaToJson(const GameMeta& meta) {
    json::Value v = json::Value::object();
    v.set("mistyfile", 1);
    v.set("name", meta.name);
    locationToJson(v, meta.loc, meta.titleName, meta.userName);
    return v.dump();
}

bool metaFromJson(const std::string& text, GameMeta& out) {
    if (text.empty() || text.size() > 8192) return false;
    json::Value v;
    std::string err;
    if (!json::parse(text, v, err) || !v.isObject() || v["mistyfile"].integer(0) != 1) return false;
    GameMeta m;
    m.name = cleanText(v["name"].str(), kMaxName);
    if (!locationFromJson(v, m.loc, m.titleName, m.userName)) return false;
    out = std::move(m);
    return true;
}

std::string fileName(const std::string& name) {
    std::string out;
    out.reserve(name.size());
    for (unsigned char c : name) {
        const bool bad = c < 0x20 || c == 0x7F || std::strchr("/\\:*?\"<>|", static_cast<char>(c)) != nullptr;
        out += bad ? '_' : static_cast<char>(c);
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
    size_t start = 0;
    while (start < out.size() && out[start] == ' ') ++start;
    out = cleanText(out.substr(start), 100);
    return out.empty() ? std::string("Game") : out;
}

uint32_t iconVersion(const std::string& hash) {
    uint32_t v = 0;
    for (size_t i = 0; i < 8 && i < hash.size(); ++i) {
        const char c = hash[i];
        const uint32_t d = c >= '0' && c <= '9' ? static_cast<uint32_t>(c - '0')
                           : c >= 'a' && c <= 'f' ? static_cast<uint32_t>(c - 'a' + 10)
                                                  : 0;
        v = v << 4 | d;
    }
    return v ? v : 1;  // 0 veut dire « pas d'image »
}

std::string iconHash(const std::string& png) {
    Sha256 sha;
    sha.update(png.data(), png.size());
    return Sha256::toHex(sha.finish());
}

const RemoteGame* Snapshot::find(const std::string& key) const {
    auto it = games.find(key);
    return it == games.end() ? nullptr : &it->second;
}

int Snapshot::keepFor(const std::string& key) const {
    const RemoteGame* g = key.empty() ? nullptr : find(key);
    if (g && g->keep >= 0) return g->keep;
    return keep >= 0 ? keep : kDefaultDriveKeep;
}

namespace {

// Range les fichiers marqués par MistyFile : dossier racine, dossiers des machines, dossier de
// chaque jeu, saves. Les jeux des autres consoles sont laissés de côté.
void collect(const std::vector<google::File>& files, const std::vector<Console>& consoles, Snapshot& snap) {
    std::string rootCreated;
    std::map<Platform, std::string> platformCreated;
    std::map<std::string, std::string> folderCreated;
    std::map<std::string, std::vector<SaveFile>> saves;
    for (const auto& f : files) {
        const std::string type = prop(f, kProp);
        if (type.empty()) continue;
        // Deux dossiers créés en même temps par deux appareils : le plus ancien compte.
        if (type == "root" && f.folder) {
            if (snap.rootId.empty() || f.created < rootCreated) {
                snap.rootId = f.id;
                snap.keep = keepProp(f);
                rootCreated = f.created;
            }
            continue;
        }
        if (type == "platform" && f.folder) {
            Platform platform;
            if (!platformFromKey(prop(f, "platform"), platform)) continue;
            auto known = platformCreated.find(platform);
            if (known != platformCreated.end() && known->second <= f.created) continue;
            platformCreated[platform] = f.created;
            snap.platformIds[platform] = f.id;
            continue;
        }
        const std::string key = prop(f, "key");
        if (!validKey(key)) continue;
        if (std::find(consoles.begin(), consoles.end(), consoleOf(platformOfKey(key))) == consoles.end()) continue;
        if (type == "game" && f.folder) {
            auto known = folderCreated.find(key);
            if (known != folderCreated.end() && known->second <= f.created) continue;
            folderCreated[key] = f.created;
            RemoteGame& g = snap.games[key];
            g.key = key;
            g.folderId = f.id;
            g.folderName = f.name;
            g.folderParent = f.parent;
            g.description = f.description;
            // Une fiche d'une autre machine que celle de la clé est abîmée : on ne s'y fie pas.
            g.hasMeta = metaFromJson(f.description, g.meta) && g.meta.loc.platform() == platformOfKey(key);
            g.keep = keepProp(f);
        } else if ((type == "save" || type == "old") && !f.folder) {
            SaveFile s;
            if (parseSave(f, s)) saves[key].push_back(std::move(s));
        } else if (type == "icon" && !f.folder) {
            // Deux images envoyées en même temps par deux appareils : la plus récente compte.
            const std::string hash = lower(prop(f, "hash"));
            if (!agent::isHex(hash, 64) || f.size == 0 || f.size > kMaxIconFile) continue;
            RemoteGame& g = snap.games[key];
            if (g.hasIcon && g.icon.created >= f.created) continue;
            g.key = key;
            g.hasIcon = true;
            g.icon = IconFile{f.id, hash, f.size, f.created};
        }
    }
    for (auto& [key, list] : saves) {
        RemoteGame& g = snap.games[key];
        g.key = key;
        std::sort(list.begin(), list.end(), [](const SaveFile& a, const SaveFile& b) { return a.created > b.created; });
        // La save actuelle est la plus récente marquée « save » (une autre, plus ancienne, peut
        // rester après une coupure : elle compte comme ancienne version).
        auto current = std::find_if(list.begin(), list.end(), [](const SaveFile& s) { return !s.old; });
        if (current != list.end()) {
            g.hasSave = true;
            g.save = *current;
            list.erase(current);
        }
        g.older = std::move(list);
    }
}

// Tout ce qui porte la clé d'un jeu (clé vérifiée : lettres, chiffres et un tiret).
std::string keyQuery(const std::string& key) { return "appProperties has { key='key' and value='" + key + "' }"; }
// Le même, avec les dossiers MistyFile (réglage général des copies) et ceux des machines.
std::string keyAndRootQuery(const std::string& key) {
    const std::string mf = " or appProperties has { key='" + std::string(kProp) + "' and value='";
    return keyQuery(key) + mf + "root' }" + mf + "platform' }";
}

}  // namespace

bool Store::scan(Snapshot& out, std::string& err) {
    std::vector<google::File> files;
    if (!drive_.list("", files, err)) return false;
    Snapshot snap;
    collect(files, consoles_, snap);
    out = std::move(snap);
    return true;
}

bool Store::ensureRoot(Snapshot& snap, std::string& err) {
    if (!snap.rootId.empty()) return true;
    google::File folder;
    if (!drive_.createFolder(kRootName, "", "", {{kProp, "root"}}, folder, err)) return false;
    snap.rootId = folder.id;
    return true;
}

std::string Store::ensurePlatform(Snapshot& snap, Platform platform, std::string& err) {
    auto known = snap.platformIds.find(platform);
    if (known != snap.platformIds.end()) return known->second;
    if (!ensureRoot(snap, err)) return "";
    const char* name = platformKey(platform);
    google::File folder;
    if (!drive_.createFolder(name, snap.rootId, "", {{kProp, "platform"}, {"platform", name}}, folder, err)) return "";
    snap.platformIds[platform] = folder.id;
    return folder.id;
}

void Store::tidy(Snapshot& snap) {
    for (auto& [key, game] : snap.games) {
        if (game.folderId.empty() || game.folderParent.empty()) continue;
        if (game.folderParent != snap.rootId) continue;  // déjà rangé, ou mis ailleurs à la main : laissé où il est
        std::string err;
        google::File moved;
        const std::string parent = ensurePlatform(snap, platformOfKey(key), err);
        if (parent.empty() || !drive_.update(game.folderId, "", nullptr, {}, moved, err, parent, game.folderParent)) {
            return;
        }
        game.folderParent = parent;
    }
}

bool Store::ensureFolder(Snapshot& snap, RemoteGame& game, const GameMeta& meta, std::string& err) {
    // Le même jeu en cartouche et installé : deux dossiers, à reconnaître aussi sur la page du Drive.
    const std::string name = fileName(meta.loc.card ? meta.name + " (cartridge)" : meta.name);
    const std::string description = metaToJson(meta);
    if (game.folderId.empty()) {
        const std::string parent = ensurePlatform(snap, platformOfKey(game.key), err);
        if (parent.empty()) return false;
        google::File folder;
        if (!drive_.createFolder(name, parent, description, {{kProp, "game"}, {"key", game.key}}, folder, err)) {
            return false;
        }
        game.folderId = folder.id;
        game.folderParent = parent;
    } else if (game.folderName != name || game.description != description) {
        // Nom ou emplacement changé : sans gravité si cela échoue (corrigé à la prochaine fois).
        google::File folder;
        std::string ignored;
        if (!drive_.update(game.folderId, name, &description, {}, folder, ignored)) return true;
    }
    game.folderName = name;
    game.description = description;
    game.meta = meta;
    game.hasMeta = true;
    return true;
}

bool Store::putSave(Snapshot& snap, const std::string& key, const GameMeta& meta, SaveFile info,
                    const google::Drive::ReadAt& read, std::string& err, const Progress& progress) {
    if (!validKey(key)) {
        err = tr("Unknown game");
        return false;
    }
    RemoteGame& game = snap.games[key];
    game.key = key;

    // Un autre appareil a pu envoyer depuis la lecture du Drive (pendant la compression, par
    // exemple) : ce jeu est relu juste avant. Si sa save a changé, rien n'est envoyé, et snap
    // montre le nouvel état (souvent un conflit) au lieu de passer devant sans prévenir.
    // Le réglage des copies est relu en même temps (changé ailleurs entre-temps, peut-être).
    std::vector<google::File> files;
    if (!drive_.list(keyAndRootQuery(key), files, err)) return false;
    Snapshot fresh;
    collect(files, consoles_, fresh);
    if (!fresh.rootId.empty()) snap.keep = fresh.keep;
    // Dossiers créés entre-temps par un autre appareil : repris au lieu d'en créer d'autres.
    if (snap.rootId.empty()) snap.rootId = fresh.rootId;
    snap.platformIds.insert(fresh.platformIds.begin(), fresh.platformIds.end());
    const RemoteGame* now = fresh.find(key);
    game.keep = now ? now->keep : -1;
    const std::string nowId = now && now->hasSave ? now->save.id : std::string();
    if (nowId != (game.hasSave ? game.save.id : std::string())) {
        if (now) {
            game = *now;
        } else {
            snap.games.erase(key);
        }
        err = tr("Google Drive's save data changed in the meantime (another device): nothing was sent.");
        return false;
    }
    if (game.folderId.empty() && now && !now->folderId.empty()) {  // dossier créé entre-temps ailleurs
        game.folderId = now->folderId;
        game.folderName = now->folderName;
        game.description = now->description;
        game.hasMeta = now->hasMeta;
        game.meta = now->meta;
    }
    if (!ensureFolder(snap, game, meta, err)) return false;
    const std::map<std::string, std::string> props = {
        {kProp, "save"},       {"key", key},
        {"hash", info.hash},   {"files", std::to_string(info.files)},
        {"bytes", std::to_string(info.bytes)}, {"date", cleanText(info.date, 32)},
        {"from", info.from},   {"dev", cleanText(info.device, 60)}};
    const std::string base = fileName(meta.name);
    google::File file;
    if (!drive_.upload("", base + ".zip", game.folderId, "application/zip", props, read, info.zipSize, file, err,
                       progress)) {
        return false;
    }
    info.id = file.id;
    info.parent = game.folderId;
    info.old = false;
    info.created = file.created;

    // La save remplacée devient une ancienne version ; au-delà de keep, les plus anciennes partent.
    // Un échec ici ne change rien à l'envoi : c'est refait la prochaine fois.
    std::vector<SaveFile> previous;
    if (game.hasSave) previous.push_back(game.save);
    previous.insert(previous.end(), game.older.begin(), game.older.end());
    game.save = std::move(info);
    game.hasSave = true;
    game.older.clear();
    const size_t limit = static_cast<size_t>(snap.keepFor(key));
    for (size_t i = 0; i < previous.size(); ++i) {
        SaveFile& s = previous[i];
        std::string ignored;
        if (i < limit) {
            google::File renamed;
            if (!s.old && drive_.update(s.id, base + " (" + nameDate(s) + ").zip", nullptr, {{kProp, "old"}}, renamed,
                                        ignored)) {
                s.old = true;
            }
            game.older.push_back(s);
        } else if (!drive_.remove(s.id, ignored)) {
            game.older.push_back(s);
        }
    }
    return true;
}

bool Store::setKeep(Snapshot& snap, const std::string& key, int keep, std::string& err) {
    const bool general = key.empty();
    if (keep < (general ? 0 : -1) || keep > kMaxDriveKeep) {
        err = tr("Invalid number of backups (0 to 100)");
        return false;
    }
    std::string id;
    if (general) {
        if (!ensureRoot(snap, err)) return false;
        id = snap.rootId;
    } else {
        auto it = snap.games.find(key);
        if (!validKey(key) || it == snap.games.end() || it->second.folderId.empty()) {
            err = tr("This game is not on Google Drive yet.");
            return false;
        }
        id = it->second.folderId;
    }
    google::File file;
    if (!drive_.update(id, "", nullptr, {{"keep", std::to_string(keep)}}, file, err)) return false;
    if (general) {
        snap.keep = keep;
    } else {
        snap.games[key].keep = keep;
    }
    return true;
}

bool Store::getSave(const SaveFile& save, const http::Sink& sink, const std::function<bool()>& restart,
                    std::string& err) {
    return drive_.download(save.id, sink, restart, err);
}

bool Store::trashGame(Snapshot& snap, const std::string& key, std::string& err) {
    if (!validKey(key)) {
        err = tr("Unknown game");
        return false;
    }
    // Relu juste avant : tout ce qui porte la clé du jeu part, dossiers en double et saves
    // déplacées ailleurs dans le Drive compris. Un dossier emporte son contenu.
    std::vector<google::File> files;
    if (!drive_.list(keyQuery(key), files, err)) return false;
    std::set<std::string> folders;
    for (const auto& f : files) {
        if (f.folder) folders.insert(f.id);
    }
    for (const auto& f : files) {
        if (f.folder && !drive_.trash(f.id, err)) return false;
    }
    for (const auto& f : files) {
        if (!f.folder && !folders.count(f.parent) && !drive_.trash(f.id, err)) return false;
    }
    snap.games.erase(key);
    return true;
}

bool Store::putIcon(Snapshot& snap, const std::string& key, const GameMeta& meta, const std::string& png,
                    std::string& err) {
    if (!validKey(key)) {
        err = tr("Unknown game");
        return false;
    }
    if (png.empty() || png.size() > kMaxIconFile) {
        err = tr("Image too large");
        return false;
    }
    RemoteGame& game = snap.games[key];
    game.key = key;
    const std::string hash = iconHash(png);
    if (game.hasIcon && game.icon.hash == hash) return true;
    if (!ensureFolder(snap, game, meta, err)) return false;
    const std::map<std::string, std::string> props = {{kProp, "icon"}, {"key", key}, {"hash", hash}};
    auto read = [&png](uint64_t offset, void* buf, size_t len) -> size_t {
        if (offset >= png.size()) return 0;
        const size_t n = std::min<size_t>(len, png.size() - static_cast<size_t>(offset));
        std::memcpy(buf, png.data() + offset, n);
        return n;
    };
    google::File file;
    bool sent = false;
    if (game.hasIcon) {  // nouveau contenu de la même image ; supprimée entre-temps : une nouvelle
        std::string ignored;
        sent = drive_.upload(game.icon.id, kIconName, "", "image/png", props, read, png.size(), file, ignored);
    }
    if (!sent && !drive_.upload("", kIconName, game.folderId, "image/png", props, read, png.size(), file, err)) {
        return false;
    }
    game.hasIcon = true;
    game.icon = IconFile{file.id, hash, png.size(), file.created};
    return true;
}

bool Store::getIcon(const IconFile& icon, std::string& png, std::string& err) {
    std::string data;
    auto sink = [&data](const void* bytes, size_t len) {
        if (data.size() + len > kMaxIconFile) return false;
        data.append(static_cast<const char*>(bytes), len);
        return true;
    };
    auto restart = [&data] {
        data.clear();
        return true;
    };
    if (!drive_.download(icon.id, sink, restart, err)) return false;
    if (data.size() != icon.size || iconHash(data) != icon.hash) {
        err = tr("Damaged image on Google Drive");
        return false;
    }
    png = std::move(data);
    return true;
}

}  // namespace sb::cloud

namespace sb::cloud {

using model::SyncMode;
using model::Verdict;

Verdict verdict(bool localExists, const std::string& localHash, bool driveExists, const std::string& driveHash,
                const std::string& reference) {
    const std::string d = driveExists ? driveHash : "";
    const std::string p = localExists ? localHash : "";
    if (d.empty() && p.empty()) return Verdict::NoSave;
    if (d == p) return Verdict::UpToDate;
    if (d.empty()) return Verdict::OnlyPc;
    if (p.empty()) return Verdict::OnlySwitch;
    if (d == reference) return Verdict::PcNewer;
    if (p == reference) return Verdict::SwitchNewer;
    return Verdict::Conflict;
}

Action decide(SyncMode mode, Verdict v, bool localExists, bool driveExists, bool onSwitch, bool& ok,
              std::string& message) {
    ok = false;
    message.clear();
    switch (mode) {
        case SyncMode::Smart:
            if (v == Verdict::PcNewer || v == Verdict::OnlyPc) return Action::Push;
            if (v == Verdict::SwitchNewer || v == Verdict::OnlySwitch) return Action::Pull;
            if (v == Verdict::UpToDate) {
                ok = true;
                message = tr("Already up to date");
            } else if (v == Verdict::Conflict) {
                message = tr("Conflict: both saves have changed. Choose the one to keep (send or receive).");
            } else if (v == Verdict::NoSave) {
                message = onSwitch ? tr("No save data on Google Drive or on this Switch")
                                   : tr("No save data on Google Drive or on the PC");
            } else {
                message = tr("Unable to compare the saves");
            }
            return Action::Nothing;
        case SyncMode::Push:
            if (!localExists) {
                message = onSwitch ? tr("No save data on this Switch to copy") : tr("No save data on the PC to copy");
                return Action::Nothing;
            }
            if (v == Verdict::UpToDate) {
                ok = true;
                message = tr("Already the same on Google Drive");
                return Action::Nothing;
            }
            return Action::Push;
        case SyncMode::Pull:
            if (!driveExists) {
                message = tr("No save data on Google Drive to copy");
                return Action::Nothing;
            }
            if (v == Verdict::UpToDate) {
                ok = true;
                message = onSwitch ? tr("Already the same on this Switch") : tr("Already the same on the PC");
                return Action::Nothing;
            }
            return Action::Pull;
    }
    return Action::Nothing;
}

}  // namespace sb::cloud
