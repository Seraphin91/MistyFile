#include "cloud.hpp"

#include <algorithm>
#include <cstring>
#include <set>

#include "i18n.hpp"
#include "json.hpp"
#include "sha256.hpp"

namespace sb::cloud {
namespace {

constexpr const char* kProp = "mf";  // type d'élément : root, game, save, old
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
    s.from = prop(f, "from") == "switch" ? "switch" : "pc";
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

}  // namespace

std::string gameKey(const agent::Location& loc) {
    // Identifiants en minuscules, chemin de la carte SD sans différence de casse (FAT, exFAT).
    const std::string id = loc.kind == agent::Location::Kind::Official
                               ? "official/" + lower(loc.titleId) + "/" + lower(loc.userId)
                               : "sd/" + lower(agent::normalizeSdPath(loc.path));
    Sha256 sha;
    sha.update(id.data(), id.size());
    return Sha256::toHex(sha.finish());
}

bool validKey(const std::string& key) {
    if (key.size() != 64) return false;
    return std::all_of(key.begin(), key.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

std::string metaToJson(const GameMeta& meta) {
    json::Value v = json::Value::object();
    v.set("mistyfile", 1);
    v.set("name", meta.name);
    if (meta.loc.kind == agent::Location::Kind::Official) {
        v.set("kind", "official");
        v.set("titleId", meta.loc.titleId);
        v.set("userId", meta.loc.userId);
        v.set("titleName", meta.titleName);
        v.set("userName", meta.userName);
    } else {
        v.set("kind", "sd");
        v.set("path", meta.loc.path);
    }
    return v.dump();
}

bool metaFromJson(const std::string& text, GameMeta& out) {
    if (text.empty() || text.size() > 8192) return false;
    json::Value v;
    std::string err;
    if (!json::parse(text, v, err) || !v.isObject() || v["mistyfile"].integer(0) != 1) return false;
    GameMeta m;
    m.name = cleanText(v["name"].str(), kMaxName);
    const std::string kind = v["kind"].str();
    if (kind == "official") {
        m.loc.kind = agent::Location::Kind::Official;
        m.loc.titleId = v["titleId"].str();
        m.loc.userId = v["userId"].str();
        if (!agent::isHex(m.loc.titleId, 16) || !agent::isHex(m.loc.userId, 32)) return false;
        m.titleName = cleanText(v["titleName"].str(), kMaxName);
        m.userName = cleanText(v["userName"].str(), kMaxName);
    } else if (kind == "sd") {
        m.loc.kind = agent::Location::Kind::Sd;
        m.loc.path = agent::normalizeSdPath(v["path"].str());
        if (m.loc.path.size() > 1024 || !agent::checkSdPath(m.loc.path, true, err)) return false;
    } else {
        return false;
    }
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

const RemoteGame* Snapshot::find(const std::string& key) const {
    auto it = games.find(key);
    return it == games.end() ? nullptr : &it->second;
}

namespace {

// Range les fichiers marqués par MistyFile : dossier racine, dossier de chaque jeu, saves.
void collect(const std::vector<google::File>& files, Snapshot& snap) {
    std::string rootCreated;
    std::map<std::string, std::string> folderCreated;
    std::map<std::string, std::vector<SaveFile>> saves;
    for (const auto& f : files) {
        const std::string type = prop(f, kProp);
        if (type.empty()) continue;
        // Deux dossiers créés en même temps par deux appareils : le plus ancien compte.
        if (type == "root" && f.folder) {
            if (snap.rootId.empty() || f.created < rootCreated) {
                snap.rootId = f.id;
                rootCreated = f.created;
            }
            continue;
        }
        const std::string key = prop(f, "key");
        if (!validKey(key)) continue;
        if (type == "game" && f.folder) {
            auto known = folderCreated.find(key);
            if (known != folderCreated.end() && known->second <= f.created) continue;
            folderCreated[key] = f.created;
            RemoteGame& g = snap.games[key];
            g.key = key;
            g.folderId = f.id;
            g.folderName = f.name;
            g.description = f.description;
            g.hasMeta = metaFromJson(f.description, g.meta);
        } else if ((type == "save" || type == "old") && !f.folder) {
            SaveFile s;
            if (parseSave(f, s)) saves[key].push_back(std::move(s));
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

// Tout ce qui porte la clé d'un jeu (clé vérifiée : 64 caractères hexadécimaux).
std::string keyQuery(const std::string& key) { return "appProperties has { key='key' and value='" + key + "' }"; }

}  // namespace

bool Store::scan(Snapshot& out, std::string& err) {
    std::vector<google::File> files;
    if (!drive_.list("", files, err)) return false;
    Snapshot snap;
    collect(files, snap);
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

bool Store::ensureFolder(Snapshot& snap, RemoteGame& game, const GameMeta& meta, std::string& err) {
    const std::string name = fileName(meta.name);
    const std::string description = metaToJson(meta);
    if (game.folderId.empty()) {
        if (!ensureRoot(snap, err)) return false;
        google::File folder;
        if (!drive_.createFolder(name, snap.rootId, description, {{kProp, "game"}, {"key", game.key}}, folder, err)) {
            return false;
        }
        game.folderId = folder.id;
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
                    const google::Drive::ReadAt& read, int keep, std::string& err, const Progress& progress) {
    if (!validKey(key)) {
        err = tr("Unknown game");
        return false;
    }
    RemoteGame& game = snap.games[key];
    game.key = key;

    // Un autre appareil a pu envoyer depuis la lecture du Drive (pendant la compression, par
    // exemple) : ce jeu est relu juste avant. Si sa save a changé, rien n'est envoyé, et snap
    // montre le nouvel état (souvent un conflit) au lieu de passer devant sans prévenir.
    std::vector<google::File> files;
    if (!drive_.list(keyQuery(key), files, err)) return false;
    Snapshot fresh;
    collect(files, fresh);
    const RemoteGame* now = fresh.find(key);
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
    const size_t limit = static_cast<size_t>(std::max(0, keep));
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
