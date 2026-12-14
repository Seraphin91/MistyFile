#include "sync.hpp"

#include <algorithm>
#include <cctype>
#include <vector>

#include "fs_tree.hpp"
#include "i18n.hpp"
#include "pc_util.hpp"

namespace sb::pc {
namespace {

void removeQuietly(const fs::path& dir) {
    std::error_code ec;
    fs::remove_all(dir, ec);
}

}  // namespace

Verdict verdictOf(const GameConfig& game, const GameState& st) {
    if (!game.switchConfigured() || !game.pcConfigured()) return Verdict::NotConfigured;
    if (!st.pcError.empty()) return Verdict::Error;
    if (st.swBusy) return Verdict::Busy;
    if (!st.swError.empty()) return Verdict::Error;
    if (!st.pcKnown || !st.swKnown) return Verdict::Unknown;

    const std::string s = st.sw.exists ? st.sw.hashHex : "";
    const std::string p = st.pc.exists ? st.pc.hashHex : "";
    const std::string& r = game.lastHash;
    if (s.empty() && p.empty()) return Verdict::NoSave;
    if (s == p) return Verdict::UpToDate;
    if (s.empty()) return Verdict::OnlyPc;
    if (p.empty()) return Verdict::OnlySwitch;
    if (s == r) return Verdict::PcNewer;
    if (p == r) return Verdict::SwitchNewer;
    return Verdict::Conflict;
}

SyncAction decideSync(SyncMode mode, Verdict v, bool pcExists, bool switchExists, bool& ok, std::string& message) {
    ok = false;
    message.clear();
    switch (mode) {
        case SyncMode::Smart:
            if (v == Verdict::PcNewer || v == Verdict::OnlyPc) return SyncAction::Push;
            if (v == Verdict::SwitchNewer || v == Verdict::OnlySwitch) return SyncAction::Pull;
            if (v == Verdict::UpToDate) {
                ok = true;
                message = tr("Already up to date");
            } else if (v == Verdict::Conflict) {
                message = tr("Conflict: both saves have changed. Choose the one to keep (send or receive).");
            } else if (v == Verdict::NoSave) {
                message = tr("No save data on the Switch or on the PC");
            } else if (v == Verdict::Busy) {
                message = tr("The game is running on the Switch: close it (HOME, then X).");
            } else {
                message = tr("Unable to compare the saves");
            }
            return SyncAction::Nothing;
        case SyncMode::Push:
            if (v == Verdict::Busy) {
                message = tr("The game is running on the Switch: close it (HOME, then X).");
                return SyncAction::Nothing;
            }
            if (!pcExists) {
                message = tr("No save data on the PC to copy");
                return SyncAction::Nothing;
            }
            if (v == Verdict::UpToDate) {
                ok = true;
                message = tr("Already the same on the Switch");
                return SyncAction::Nothing;
            }
            return SyncAction::Push;
        case SyncMode::Pull:
            if (!switchExists) {
                message = tr("No save data on the Switch to copy");
                return SyncAction::Nothing;
            }
            if (v == Verdict::UpToDate) {
                ok = true;
                message = tr("Already the same on the PC");
                return SyncAction::Nothing;
            }
            return SyncAction::Pull;
    }
    return SyncAction::Nothing;
}

namespace {

#ifdef _WIN32
fs::path envDir(const wchar_t* name) {
    const wchar_t* v = _wgetenv(name);
    return v ? fs::path(v) : fs::path();
}
#endif

std::string pathKey(const fs::path& p) {
    std::string s = normalizeDir(p).generic_u8string();
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// Chemin écrit et chemin réel : une jonction, un lien ou un nom court (PROGRA~1) ne contourne pas
// les garde-fous.
std::vector<std::string> pathKeys(const fs::path& p) {
    std::vector<std::string> keys = {pathKey(p)};
    if (const std::string real = pathKey(realPath(p)); real != keys[0]) keys.push_back(real);
    return keys;
}

// Dossiers où des fichiers reçus pourraient se lancer tout seuls ou modifier le système : refusés,
// sous-dossiers compris (même si la demande vient d'une console associée).
bool inForbiddenTree(const std::vector<std::string>& mine) {
    std::vector<fs::path> trees = {appDataDir()};
#ifdef _WIN32
    for (const wchar_t* name : {L"SystemRoot", L"windir", L"ProgramFiles", L"ProgramFiles(x86)", L"ProgramW6432"}) {
        trees.push_back(envDir(name));
    }
    // Démarrage automatique, compléments Office, dossiers de Windows et de OneDrive.
    for (const wchar_t* name : {L"APPDATA", L"LOCALAPPDATA", L"ProgramData"}) {
        if (const fs::path base = envDir(name); !base.empty()) trees.push_back(base / "Microsoft");
    }
    // Profils PowerShell (lancés à l'ouverture de PowerShell) et clés SSH.
    const fs::path home = envDir(L"USERPROFILE");
    for (const fs::path& docs : {home.empty() ? fs::path() : home / "Documents", knownFolder(KnownFolder::Documents)}) {
        if (docs.empty()) continue;
        trees.push_back(docs / "WindowsPowerShell");
        trees.push_back(docs / "PowerShell");
    }
    if (!home.empty()) trees.push_back(home / ".ssh");
#endif
    for (const auto& p : trees) {
        if (p.empty()) continue;
        for (const std::string& other : pathKeys(p)) {
            for (const std::string& m : mine) {
                if (m.size() >= other.size() && m.compare(0, other.size(), other) == 0 &&
                    (m.size() == other.size() || m[other.size()] == '/' || other.back() == '/')) {
                    return true;
                }
            }
        }
    }
    return false;
}

// Dans la carte SD d'un émulateur 3DS, les saves sont au milieu des jeux installés : un dossier trop
// haut effacerait tout le reste. Seul .../title/<haut>/<bas>/data/00000001 est accepté là.
bool emulatorPathOk(const fs::path& dir) {
    std::error_code ec;
    if (fs::exists(dir / "Nintendo 3DS", ec) || fs::exists(dir / "sdmc" / "Nintendo 3DS", ec)) return false;
    const std::string tail = "/data/00000001";
    for (const std::string& path : pathKeys(dir)) {
        const size_t sd = path.find("/nintendo 3ds");
        if (sd == std::string::npos) continue;
        const size_t title = path.find("/title/", sd);
        if (title == std::string::npos) return false;
        const std::string rest = path.substr(title + 7);  // "<haut>/<bas>/data/00000001"
        if (rest.size() != 17 + tail.size() || !agent::isHex(rest.substr(0, 8), 8) || rest[8] != '/' ||
            !agent::isHex(rest.substr(9, 8), 8) || rest.compare(17, tail.size(), tail) != 0) {
            return false;
        }
    }
    return true;
}

}  // namespace

bool checkPcDir(const std::string& utf8, fs::path& out, std::string& err) {
    if (utf8.empty()) {
        err = tr("No PC folder chosen");
        return false;
    }
    out = normalizeDir(pathFromUtf8(utf8));
    if (!out.is_absolute() || out == out.root_path()) {
        err = tr("Choose the save folder, not a whole drive");
        return false;
    }
    // Le dossier est remplacé en entier : on refuse les dossiers importants
    // (et leurs parents), ainsi que le dossier de MistyFile.
    const std::vector<std::string> mine = pathKeys(out);
    std::vector<fs::path> protectedDirs = {appDataDir()};
#ifdef _WIN32
    const fs::path home = envDir(L"USERPROFILE");
    for (const wchar_t* name : {L"APPDATA", L"LOCALAPPDATA", L"SystemRoot", L"ProgramFiles", L"ProgramFiles(x86)",
                                L"ProgramData"}) {
        protectedDirs.push_back(envDir(name));
    }
    if (!home.empty()) {
        for (const char* sub : {"Desktop", "Documents", "Downloads", "Saved Games", "Pictures", "Videos", "Music",
                                "OneDrive"}) {
            protectedDirs.push_back(home / sub);
        }
    }
    for (KnownFolder f : {KnownFolder::Desktop, KnownFolder::Documents, KnownFolder::Downloads,
                          KnownFolder::SavedGames, KnownFolder::Pictures}) {
        protectedDirs.push_back(knownFolder(f));
    }
#endif
    auto refused = [&] {
        err = tr("PC folder refused (whole system or personal folder): choose the game's save folder");
        return false;
    };
    // Chaque dossier de référence est comparé tel qu'écrit et tel qu'il est réellement.
    for (const auto& p : protectedDirs) {
        if (p.empty()) continue;
        for (const std::string& other : pathKeys(p)) {
            for (const std::string& m : mine) {
                const bool same = other == m;
                const bool parentOfProtected = other.size() > m.size() && other.compare(0, m.size(), m) == 0 &&
                                               (other[m.size()] == '/' || m.back() == '/');
                if (same || parentOfProtected) return refused();
            }
        }
    }
    if (inForbiddenTree(mine)) return refused();
    return true;
}

// ---------------------------------------------------------------- Dossier ou fichier

bool PcPlace::empty() const {
    if (!file) return isEmptyOrMissing(path);
    std::error_code ec;
    return !fs::exists(path, ec) || (fs::is_regular_file(path, ec) && fs::file_size(path, ec) == 0);
}

std::unique_ptr<TreeReader> PcPlace::reader() const {
    if (file) return std::make_unique<SingleFileReader>(path);
    return std::make_unique<DirReader>(path);
}

fs::path PcPlace::incoming(const char* suffix) const {
    fs::path out = path;
    out += suffix;
    return out;
}

bool checkPcPlace(const std::string& utf8, const agent::Location& loc, PcPlace& out, std::string& err) {
    out.file = loc.singleFile();
    if (!out.file) {
        if (!checkPcDir(utf8, out.path, err)) return false;
        if (loc.kind != agent::Location::Kind::Ctr || emulatorPathOk(out.path)) return true;
        err = tr("This folder belongs to a 3DS emulator and holds more than one save: choose the game's folder, title\\...\\...\\data\\00000001");
        return false;
    }
    if (utf8.empty()) {
        err = tr("No save file chosen on the PC");
        return false;
    }
    out.path = normalizeDir(pathFromUtf8(utf8));
    if (!out.path.is_absolute() || !agent::isNdsSaveName(pathToUtf8(out.path.filename()))) {
        err = tr("Choose a DS save file (.sav)");
        return false;
    }
    if (inForbiddenTree(pathKeys(out.path))) {
        err = tr("PC folder refused (system folder): choose the folder of your DS saves");
        return false;
    }
    return true;
}

std::mutex& pcSaveMutex() {
    static std::mutex mutex;
    return mutex;
}

bool describePc(const std::string& pcDir, const agent::Location& loc, LocalInfo& out, std::string& err) {
    out = LocalInfo();
    PcPlace place;
    if (!checkPcPlace(pcDir, loc, place, err)) return false;
    std::lock_guard<std::mutex> lock(pcSaveMutex());
    std::error_code ec;
    if (!fs::exists(place.path, ec)) return true;  // pas encore de save sur le PC
    if (!place.file && !fs::is_directory(place.path, ec)) {
        err = trf("This is not a folder: {0}", pcDir);
        return false;
    }
    Sha256::Digest digest{};
    std::vector<Entry> entries;
    const auto reader = place.reader();
    if (!reader->list(entries, err) || !hashTree(*reader, entries, digest, err)) return false;
    out.exists = !entries.empty();
    out.hashHex = Sha256::toHex(digest);
    for (const auto& e : entries) {
        if (!e.isDir) ++out.files;
    }
    out.bytes = totalBytes(entries);
    return true;
}

bool describeSwitch(JobContext& ctx, const agent::Location& loc, agent::SaveInfo& out, bool& busy,
                    std::string& err) {
    busy = false;
    proto::Response r;
    if (!ctx.call(proto::Op::Describe, loc.toArgs(), r, err)) return false;
    if (!r.ok()) {
        err = r.message;
        busy = r.status == proto::Status::Busy;
        return false;
    }
    if (r.rows.empty() || !agent::infoFromRow(r.rows[0], out)) {
        err = tr("Incomplete answer from the Switch");
        return false;
    }
    busy = out.busy;
    return true;
}

void pruneBackups(const fs::path& dir, int keep) {
    std::error_code ec;
    std::vector<fs::path> copies;
    for (const auto& item : fs::directory_iterator(dir, ec)) {
        if (item.is_directory(ec)) copies.push_back(item.path());
    }
    std::sort(copies.begin(), copies.end());  // noms = dates triables
    for (size_t i = 0; i + static_cast<size_t>(keep) < copies.size(); ++i) fs::remove_all(copies[i], ec);
}

bool pullToPc(JobContext& ctx, const GameConfig& game, const fs::path& backupDir, int keep, std::string& hashOut,
              std::string& note, std::string& err) {
    PcPlace place;
    if (!checkPcPlace(game.pcDir, game.loc, place, err)) return false;
    if (!ctx.connected()) {
        err = tr("Switch not connected");
        return false;
    }
    std::error_code ec;
    if (!place.file && fs::exists(place.path, ec) && !fs::is_directory(place.path, ec)) {
        err = trf("A file has the same name as the PC folder: {0}", game.pcDir);
        return false;
    }

    // 1. Réception à côté de la save : elle n'est pas touchée pendant le transfert.
    const fs::path incoming = place.incoming(".mistyfile-incoming");
    removeQuietly(incoming);
    fs::create_directories(incoming, ec);
    if (ec) {
        err = trf("Unable to create the folder: {0}", pathToUtf8(incoming) + " (" + ec.message() + ")");
        return false;
    }

    proto::Response r;
    if (!ctx.call(proto::Op::Read, game.loc.toArgs(), r, err)) {
        removeQuietly(incoming);
        return false;
    }
    if (!r.ok()) {
        err = r.message;
        removeQuietly(incoming);
        return false;
    }
    Sha256::Digest digest{};
    bool inSync = true;
    {
        DirWriter writer(incoming, true);
        if (!proto::recvTree(*ctx.stream(), writer, digest, err, ctx.progress(tr("Copying to the PC")), &inSync)) {
            if (!inSync) ctx.markLost();
            if (!writer.refused().empty()) {
                err = trf("Program or script refused for safety: {0}. A save never contains one.", writer.refused());
            }
            removeQuietly(incoming);
            return false;
        }
    }
    if (agent::isEmptyTreeDigest(digest)) {
        err = tr("The Switch's save data is empty: refused");
        removeQuietly(incoming);
        return false;
    }
    if (!installIncoming(place, incoming, digest, backupDir, keep, note, err)) return false;
    hashOut = Sha256::toHex(digest);
    return true;
}

bool installIncoming(const PcPlace& place, const fs::path& incoming, const Sha256::Digest& digest,
                     const fs::path& backupDir, int keep, std::string& note, std::string& err) {
    std::lock_guard<std::mutex> lock(pcSaveMutex());
    const fs::path& dir = place.path;
    std::error_code ec;
    if (fs::exists(dir, ec) && (place.file ? !fs::is_regular_file(dir, ec) : !fs::is_directory(dir, ec))) {
        err = place.file ? trf("This is not a file: {0}", pathToUtf8(dir))
                         : trf("A file has the same name as the PC folder: {0}", pathToUtf8(dir));
        removeQuietly(incoming);
        return false;
    }

    // 1. Relecture du disque.
    Sha256::Digest check{};
    std::vector<Entry> entries;
    if (!hashDir(incoming, check, entries, err) || check != digest) {
        if (err.empty()) err = tr("Data corrupted while writing to the disk");
        removeQuietly(incoming);
        return false;
    }
    if (place.file && !agent::checkSingleFileTree(entries, err)) {
        removeQuietly(incoming);
        return false;
    }

    // 2. Copie de sécurité de la save actuelle du PC.
    note.clear();  // pas de save avant : rien à garder
    if (keep <= 0) {
        if (!place.empty()) note = tr("Backups are off: the old save data was not kept.");
    } else if (!place.empty()) {
        fs::path backup = backupDir / timestamp();
        for (int i = 2; fs::exists(backup, ec); ++i) backup = backupDir / (timestamp() + "_" + std::to_string(i));
        bool copied = false;
        if (place.file) {  // sous son nom : on la retrouve facilement à la main
            fs::create_directories(backup, ec);
            copied = fs::copy_file(dir, backup / dir.filename(), ec);
            if (!copied) err = ec.message();
        } else {
            copied = copyDir(dir, backup, err);
        }
        if (!copied) {
            err = trf("Unable to make a backup: {0}", err);
            removeQuietly(backup);
            removeQuietly(incoming);
            return false;
        }
        pruneBackups(backupDir, keep);
        note = trf("Old save data kept in {0}", pathToUtf8(backup));
    }

    // 3. Remplacement d'un coup.
    fs::create_directories(dir.parent_path(), ec);
    const bool replaced = place.file ? replaceFile(dir, incoming / agent::kSingleFile, err) : swapDirectories(dir, incoming, err);
    if (!replaced || place.file) removeQuietly(incoming);
    if (!replaced) return false;
    if (keep <= 0) pruneBackups(backupDir, 0);  // copies désactivées : on ne garde pas les anciennes
    return true;
}

bool pushToSwitch(JobContext& ctx, const GameConfig& game, std::string& hashOut, std::string& note,
                  std::string& err) {
    PcPlace place;
    if (!checkPcPlace(game.pcDir, game.loc, place, err)) return false;
    if (!ctx.connected()) {
        err = tr("Switch not connected");
        return false;
    }
    std::lock_guard<std::mutex> lock(pcSaveMutex());
    if (place.empty()) {
        err = tr("No save data in the PC folder");
        return false;
    }
    const auto reader = place.reader();
    std::vector<Entry> entries;
    if (!reader->list(entries, err)) return false;

    proto::Response r;
    if (!ctx.call(proto::Op::Write, game.loc.toArgs(), r, err)) return false;
    if (!r.ok()) {
        err = r.message;
        return false;
    }
    Sha256::Digest digest{};
    bool inSync = true;
    const bool sent =
        proto::sendTree(*ctx.stream(), *reader, entries, digest, err, ctx.progress(tr("Copying to the Switch")), &inSync);
    if (!inSync) {
        ctx.markLost();
        return false;
    }
    // La Switch répond toujours, même si l'envoi a échoué de notre côté.
    proto::Response done;
    if (!proto::recvResponse(*ctx.stream(), done)) {
        ctx.markLost();
        err = tr("No confirmation from the Switch (connection lost)");
        return false;
    }
    if (!sent) return false;
    if (!done.ok()) {
        err = done.message;
        return false;
    }
    note = done.message;
    hashOut = Sha256::toHex(digest);
    return true;
}

}  // namespace sb::pc
