#include "backend.hpp"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <map>
#include <memory>

#include "i18n.hpp"
#include "nro.hpp"
#include "nx_fs.hpp"

namespace nx {

const std::string kAppDir = "sdmc:/config/MistyFile";
const std::string kBackupDir = kAppDir + "/backups";
const std::string kTmpDir = kAppDir + "/tmp";

namespace {
size_t g_backupsToKeep = 5;
std::map<std::string, size_t> g_gameBackups;  // emplacement (Location::key()) -> nombre propre au jeu
bool g_keepOne = false;                        // restauration : la save actuelle est toujours gardée
}  // namespace
void setBackupsToKeep(size_t n) { g_backupsToKeep = n; }
size_t backupsToKeep() { return g_backupsToKeep; }
void setGameBackups(std::map<std::string, size_t> byLocation) { g_gameBackups = std::move(byLocation); }

using sb::agent::Location;
using sb::proto::Response;

namespace {
// Copies gardées pour cet emplacement : nombre propre au jeu, sinon réglage de la Switch.
size_t keepFor(const Location& loc) {
    const auto it = g_gameBackups.find(loc.key());
    const size_t n = it != g_gameBackups.end() ? it->second : g_backupsToKeep;
    return g_keepOne ? std::max<size_t>(n, 1) : n;
}
}  // namespace

namespace {
std::function<sb::Progress(const std::string&)> g_progressHook;
}  // namespace

void setProgressHook(std::function<sb::Progress(const std::string&)> hook) { g_progressHook = std::move(hook); }

namespace {

const char* const kGameRunning = sb::N_("The game is running on the Switch: close it (HOME, then X).");

sb::Progress progressFor(const std::string& label) { return g_progressHook ? g_progressHook(label) : sb::Progress(); }

bool parseOfficial(const Location& loc, u64& appId, AccountUid& uid, std::string& err) {
    if (!u64FromHex(loc.titleId, appId) || !uidFromHex(loc.userId, uid)) {
        err = sb::tr("Invalid game or user ID");
        return false;
    }
    return true;
}

std::string parentOf(const std::string& path) {
    const size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(0, slash);
}

bool hashDir(const std::string& dir, std::vector<sb::Entry>& entries, sb::Sha256::Digest& digest,
             std::string& err) {
    PosixTreeReader reader(dir);
    return reader.list(entries, err) && sb::hashTree(reader, entries, digest, err);
}

// Dossier des copies d'un emplacement, avec le fichier qui permet de le retrouver.
std::string prepareBackupDir(const Location& loc) {
    const std::string dir = kBackupDir + "/" + loc.key();
    mkdirs(dir);
    std::string text;
    for (const auto& arg : loc.toArgs()) text += arg + "\n";
    writeTextFile(dir + "/location.txt", text);
    return dir;
}

std::string newCopyName(const std::string& keyDir) {
    std::string name = timestamp();
    for (int i = 2; pathExists(keyDir + "/" + name); ++i) name = timestamp() + "_" + std::to_string(i);
    return name;
}

// Remplace le contenu de la save montée par celui de srcDir, puis relit pour vérifier.
bool replaceSaveContent(const std::string& srcDir, int64_t journalSize, std::string& err) {
    PosixTreeReader source(srcDir);
    std::vector<sb::Entry> entries;
    sb::Sha256::Digest expected{};
    if (!source.list(entries, err) || !sb::hashTree(source, entries, expected, err)) return false;

    if (!removeContents(kSaveRoot, err)) return false;
    if (!commitSave()) {
        err = sb::tr("Unable to commit the save data");
        return false;
    }
    SaveTreeWriter writer(journalSize);
    if (!sb::copyTree(source, entries, writer, err, progressFor(sb::tr("Writing the save data")))) return false;

    std::vector<sb::Entry> written;
    sb::Sha256::Digest got{};
    if (!hashDir(kSaveRoot, written, got, err)) return false;
    if (got != expected) {
        err = sb::tr("The save data read back does not match what was written");
        return false;
    }
    return true;
}

bool installSd(const Location& loc, const std::string& srcDir, std::string& note, std::string& err) {
    const std::string& target = loc.path;
    const bool had = pathExists(target);
    if (had && !isDirectory(target)) {
        err = sb::trf("A file already has this name: {0}", target);
        return false;
    }
    std::string keyDir;
    std::string backup;
    if (had) {
        keyDir = prepareBackupDir(loc);
        backup = keyDir + "/" + newCopyName(keyDir);
        // Même carte SD : l'ancien dossier est simplement déplacé dans les copies.
        if (!movePath(target, backup)) {
            err = sb::trf("Unable to move the old save data ({0})", target);
            return false;
        }
    } else if (!mkdirs(parentOf(target))) {
        err = sb::trf("Unable to create the folder: {0}", parentOf(target));
        return false;
    }
    if (!movePath(srcDir, target)) {
        err = sb::trf("Unable to install the new save data in {0}", target);
        if (had) movePath(backup, target);
        return false;
    }
    if (had) {
        pruneSubdirs(keyDir, keepFor(loc));
        note = keepFor(loc) > 0 ? sb::trf("Old save data kept in {0}", backup)
                                   : std::string(sb::tr("Backups are off: the old save data was not kept."));
    } else {
        note.clear();  // pas de save avant
    }
    return true;
}

bool installOfficial(const Location& loc, const std::string& srcDir, std::string& note, std::string& err) {
    u64 appId = 0;
    AccountUid uid{};
    if (!parseOfficial(loc, appId, uid, err)) return false;
    if (isGameRunning(appId)) {
        err = sb::tr(kGameRunning);
        return false;
    }
    GameInfo game;
    lookupGame(appId, game);

    MountedSave save;
    if (!save.mount(appId, uid, err)) return false;

    PosixTreeReader incomingReader(srcDir);
    std::vector<sb::Entry> incoming;
    int64_t capacity = 0;
    if (incomingReader.list(incoming, err) && save.totalSpace(capacity) &&
        static_cast<int64_t>(sb::totalBytes(incoming)) > capacity) {
        err = sb::trf("Save data too large ({0}) for the Switch save ({1})", sb::humanSize(sb::totalBytes(incoming)),
                      sb::humanSize(static_cast<uint64_t>(capacity)));
        return false;
    }

    // Copie de sécurité sur la SD.
    const std::string keyDir = prepareBackupDir(loc);
    const std::string backup = keyDir + "/" + newCopyName(keyDir);
    {
        if (!mkdirs(backup)) {
            err = sb::trf("Unable to create the folder: {0}", backup);
            return false;
        }
        PosixTreeReader reader(kSaveRoot);
        PosixTreeWriter writer(backup);
        std::vector<sb::Entry> entries;
        if (!reader.list(entries, err) ||
            !sb::copyTree(reader, entries, writer, err, progressFor(sb::tr("Backing up")))) {
            err = sb::trf("Unable to make a backup: {0}", err);
            removeTree(backup);
            return false;
        }
    }

    appletBeginBlockingHomeButton(0);
    bool ok = replaceSaveContent(srcDir, game.journalSize, err);
    if (!ok) {
        std::string restoreErr;
        if (replaceSaveContent(backup, game.journalSize, restoreErr)) {
            err += std::string(" ") + sb::tr("(original save data restored)");
        } else {
            err += "; " + sb::trf("UNABLE TO RESTORE THE ORIGINAL ({0}), copy on the SD card: {1}", restoreErr, backup);
        }
    }
    appletEndBlockingHomeButton();
    if (ok) {
        // Jamais en cas d'échec : la copie peut être la seule save restante.
        pruneSubdirs(keyDir, keepFor(loc));
        note = keepFor(loc) > 0 ? sb::trf("Old save data kept in {0}", backup)
                                   : std::string(sb::tr("Backups are off: the old save data was not kept."));
    }
    return ok;
}

class SdRead : public sb::agent::ReadHandle {
public:
    explicit SdRead(const std::string& dir) : reader_(dir) {}
    sb::TreeReader& reader() override { return reader_; }

private:
    PosixTreeReader reader_;
};

class OfficialRead : public sb::agent::ReadHandle {
public:
    sb::TreeReader& reader() override { return reader_; }
    MountedSave save;  // détruit après reader_ : le fichier ouvert est fermé avant le démontage

private:
    PosixTreeReader reader_{kSaveRoot};
};

class Write : public sb::agent::WriteHandle {
public:
    Write(Location loc, std::string tmp) : loc_(std::move(loc)), tmp_(std::move(tmp)) {}
    ~Write() override {
        writer_.reset();
        removeTree(tmp_);
    }
    sb::TreeWriter& writer() override { return *writer_; }

    bool install(const sb::Sha256::Digest& expected, const sb::Progress& /*progress*/, std::string& note,
                 std::string& err) override {
        writer_.reset();
        // Relit ce qui a été écrit sur la SD avant de toucher à la save.
        std::vector<sb::Entry> entries;
        sb::Sha256::Digest got{};
        if (!hashDir(tmp_, entries, got, err)) return false;
        if (got != expected) {
            err = sb::tr("Data corrupted while writing to the SD card");
            return false;
        }
        return installTree(loc_, tmp_, expected, note, err);
    }

private:
    Location loc_;
    std::string tmp_;
    std::unique_ptr<PosixTreeWriter> writer_{new PosixTreeWriter(tmp_)};
};

}  // namespace

std::string timestamp() {
    const time_t now = time(nullptr);
    struct tm local {};
    localtime_r(&now, &local);
    char buf[32];
    strftime(buf, sizeof(buf), "%Y-%m-%d_%H-%M-%S", &local);
    return buf;
}

// ---------------------------------------------------------------- Backend

Response SwitchBackend::listProfiles() {
    Response r = Response::success();
    for (const auto& user : users_) r.rows.push_back({uidToHex(user.uid), user.name});
    return r;
}

Response SwitchBackend::listTitles(const std::string& userId) {
    AccountUid uid{};
    if (!uidFromHex(userId, uid)) return Response::failure(sb::tr("Invalid user"));
    Response r = Response::success();
    for (const auto& game : listGamesWithSave(uid)) r.rows.push_back({game.idHex, game.name});
    return r;
}

Response SwitchBackend::listDir(const std::string& sdPath) {
    std::vector<DirItem> items;
    if (!nx::listDir(sdPath, items)) return Response::failure(sb::trf("Folder not found: {0}", sdPath));
    Response r = Response::success();
    for (const auto& item : items) r.rows.push_back({item.name, item.isDir ? "d" : "f", std::to_string(item.size)});
    return r;
}

Response SwitchBackend::listApps() {
    Response r = Response::success();
    std::vector<GameInfo> games;
    NsApplicationRecord records[64];
    s32 offset = 0;
    while (true) {
        s32 count = 0;
        if (R_FAILED(nsListApplicationRecord(records, 64, offset, &count)) || count <= 0) break;
        for (s32 i = 0; i < count; ++i) {
            GameInfo game;
            lookupGame(records[i].application_id, game);
            games.push_back(game);
        }
        offset += count;
        if (count < 64) break;
    }
    std::sort(games.begin(), games.end(), [](const GameInfo& a, const GameInfo& b) { return a.name < b.name; });
    for (const auto& game : games) r.rows.push_back({game.idHex, game.name});
    return r;
}

bool SwitchBackend::readIcon(const std::string& kind, const std::string& arg, std::string& jpeg, std::string& err) {
    if (kind == "title") {
        u64 appId = 0;
        if (!u64FromHex(arg, appId)) {
            err = sb::tr("Invalid game ID");
            return false;
        }
        auto data = std::make_unique<NsApplicationControlData>();
        u64 actual = 0;
        const Result rc = nsGetApplicationControlData(NsApplicationControlSource_Storage, appId, data.get(),
                                                      sizeof(NsApplicationControlData), &actual);
        if (R_FAILED(rc) || actual <= sizeof(data->nacp)) {
            err = sb::tr("No icon for this game");
            return false;
        }
        const size_t size = std::min<size_t>(actual - sizeof(data->nacp), sizeof(data->icon));
        jpeg.assign(reinterpret_cast<const char*>(data->icon), size);
        return true;
    }
    // Homebrew .nro : image lue dans le fichier.
    FILE* f = std::fopen(arg.c_str(), "rb");
    if (!f) {
        err = sb::trf("File not found: {0}", arg);
        return false;
    }
    std::setvbuf(f, nullptr, _IONBF, 0);  // chaque lecture d'un seul appel (stdio lit par 1 Ko sinon)
    std::fseek(f, 0, SEEK_END);
    const long size = std::ftell(f);
    auto readAt = [f](uint64_t offset, size_t n, void* out) {
        return std::fseek(f, static_cast<long>(offset), SEEK_SET) == 0 && std::fread(out, 1, n, f) == n;
    };
    const bool ok = size > 0 && sb::nro::extractIcon(readAt, static_cast<uint64_t>(size), jpeg, err);
    if (size <= 0) err = sb::trf("Empty file: {0}", arg);
    std::fclose(f);
    return ok;
}

std::unique_ptr<sb::agent::ReadHandle> SwitchBackend::openRead(const Location& loc, bool& missing,
                                                               std::string& err) {
    missing = false;
    if (loc.kind == Location::Kind::Sd) {
        if (!isDirectory(loc.path)) {
            missing = !pathExists(loc.path);
            if (!missing) err = sb::trf("This is a file, not a folder: {0}", loc.path);
            return nullptr;
        }
        auto handle = std::make_unique<SdRead>(loc.path);
        if (!handle->reader().list(handle->entries, err)) return nullptr;
        return handle;
    }

    u64 appId = 0;
    AccountUid uid{};
    if (!parseOfficial(loc, appId, uid, err)) return nullptr;
    auto handle = std::make_unique<OfficialRead>();
    if (!handle->save.mount(appId, uid, err)) {
        missing = handle->save.notFound();
        return nullptr;
    }
    if (!handle->reader().list(handle->entries, err)) return nullptr;
    return handle;
}

std::unique_ptr<sb::agent::WriteHandle> SwitchBackend::openWrite(const Location& loc, std::string& err) {
    if (loc.kind == Location::Kind::Sd) {
        if (pathExists(loc.path) && !isDirectory(loc.path)) {
            err = sb::trf("A file already has this name: {0}", loc.path);
            return nullptr;
        }
    } else {
        // Vérifie tout de suite que la save existe : on ne sait pas encore la créer.
        u64 appId = 0;
        AccountUid uid{};
        if (!parseOfficial(loc, appId, uid, err)) return nullptr;
        MountedSave probe;
        if (!probe.mount(appId, uid, err)) {
            if (probe.notFound()) {
                err = sb::tr("No save data yet for this game and user: start the game once on the Switch");
            }
            return nullptr;
        }
    }
    const std::string tmp = kTmpDir + "/incoming";
    removeTree(tmp);
    if (!mkdirs(tmp)) {
        err = sb::tr("Unable to create the temporary folder on the SD card");
        return nullptr;
    }
    return std::make_unique<Write>(loc, tmp);
}

bool SwitchBackend::isBusy(const Location& loc) {
    if (loc.kind != Location::Kind::Official) return false;
    u64 appId = 0;
    return u64FromHex(loc.titleId, appId) && isGameRunning(appId);
}

// ---------------------------------------------------------------- Installation et restauration

bool installTree(const Location& loc, const std::string& srcDir, const sb::Sha256::Digest& /*expected*/,
                 std::string& backupNote, std::string& err) {
    if (loc.kind == Location::Kind::Sd) return installSd(loc, srcDir, backupNote, err);
    return installOfficial(loc, srcDir, backupNote, err);
}

std::vector<BackupSet> listBackups(const std::vector<UserInfo>& users) {
    std::vector<BackupSet> out;
    for (const auto& key : listSubdirs(kBackupDir)) {
        BackupSet set;
        set.dir = kBackupDir + "/" + key;
        const std::string text = readTextFile(set.dir + "/location.txt");
        std::vector<std::string> args;
        size_t start = 0;
        while (start < text.size()) {
            const size_t nl = text.find('\n', start);
            args.push_back(text.substr(start, nl == std::string::npos ? std::string::npos : nl - start));
            if (nl == std::string::npos) break;
            start = nl + 1;
        }
        std::string err;
        if (!Location::fromArgs(args, set.loc, err)) continue;  // ancienne copie (J0) ou fichier abîmé

        const std::vector<std::string> copies = listSubdirs(set.dir);
        set.copies.assign(copies.rbegin(), copies.rend());
        if (set.copies.empty()) continue;

        if (set.loc.kind == Location::Kind::Sd) {
            set.label = set.loc.path;
        } else {
            u64 appId = 0;
            GameInfo game;
            set.label = set.loc.titleId;
            if (u64FromHex(set.loc.titleId, appId) && lookupGame(appId, game)) set.label = game.name;
            for (const auto& user : users) {
                if (uidToHex(user.uid) == set.loc.userId) set.label += " (" + user.name + ")";
            }
        }
        out.push_back(set);
    }
    return out;
}

bool restoreBackup(const BackupSet& set, const std::string& copy, std::string& backupNote, std::string& err) {
    // On travaille sur une copie : la copie choisie reste intacte quoi qu'il arrive.
    const std::string tmp = kTmpDir + "/restore";
    removeTree(tmp);
    if (!mkdirs(tmp)) {
        err = sb::tr("Unable to create the temporary folder");
        return false;
    }
    PosixTreeReader reader(set.dir + "/" + copy);
    PosixTreeWriter writer(tmp);
    std::vector<sb::Entry> entries;
    sb::Sha256::Digest digest{};
    bool ok = reader.list(entries, err) && sb::copyTree(reader, entries, writer, err, progressFor(sb::tr("Preparing"))) &&
              writer.finish();
    if (ok) {
        // La save actuelle est toujours mise de côté, même si les copies sont désactivées.
        g_keepOne = true;
        std::vector<sb::Entry> copied;
        ok = hashDir(tmp, copied, digest, err) && installTree(set.loc, tmp, digest, backupNote, err);
        g_keepOne = false;
    }
    removeTree(tmp);
    return ok;
}

}  // namespace nx
