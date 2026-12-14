#include "backend.hpp"

#include <algorithm>
#include <cstdio>
#include <ctime>

#include "ctr_fs.hpp"
#include "ds_media.hpp"
#include "i18n.hpp"
#include "png.hpp"

namespace ctr {

const std::string kAppDir = "/3ds/MistyFile";
const std::string kBackupDir = kAppDir + "/backups";
const std::string kTmpDir = kAppDir + "/tmp";

using sb::agent::Location;
using sb::proto::Response;

namespace {

constexpr const char* kLocationFile = "location.txt";
constexpr const char* kNameFile = "name.txt";  // nom du jeu, quand sa cartouche n'est plus là

std::string hexCode(Result rc) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "0x%08lX", static_cast<unsigned long>(rc));
    return buf;
}

std::string timestamp() {
    const time_t now = time(nullptr);
    struct tm local {};
    localtime_r(&now, &local);
    char buf[32];
    strftime(buf, sizeof(buf), "%Y-%m-%d_%H-%M-%S", &local);
    return buf;
}

std::vector<std::string> subdirs(const std::string& dir) {
    std::vector<DirItem> items;
    std::vector<std::string> out;
    card().list(dir, items);
    for (const auto& item : items) {
        if (item.isDir) out.push_back(item.name);
    }
    return out;  // triés : les plus anciens d'abord
}

// Dossier des copies d'un emplacement, avec le fichier qui permet de le retrouver.
std::string prepareBackupDir(const Location& loc) {
    const std::string dir = kBackupDir + "/" + loc.key();
    card().makeDirs(dir);
    std::string text;
    for (const auto& arg : loc.toArgs()) text += arg + "\n";
    const std::string file = dir + "/" + kLocationFile;
    if (readText(file) != text) writeText(file, text);
    return dir;
}

std::string newCopyName(const std::string& keyDir) {
    const std::string base = timestamp();
    std::string name = base;
    for (int i = 2; card().isDir(keyDir + "/" + name); ++i) name = base + "_" + std::to_string(i);
    return name;
}

void prune(const std::string& keyDir, size_t keep) {
    const std::vector<std::string> names = subdirs(keyDir);
    for (size_t i = 0; i + keep < names.size(); ++i) card().removeTree(keyDir + "/" + names[i]);
}

bool hashOf(sb::TreeReader& reader, sb::Sha256::Digest& digest, std::string& err) {
    std::vector<sb::Entry> entries;
    return reader.list(entries, err) && sb::hashTree(reader, entries, digest, err);
}

bool parseId(const Location& loc, u64& id, std::string& err) {
    if (loc.kind == Location::Kind::Ctr && idFromHex(loc.titleId, id)) return true;
    err = sb::tr("Invalid game ID");
    return false;
}

FS_MediaType mediaOf(const Location& loc) { return loc.card ? MEDIATYPE_GAME_CARD : MEDIATYPE_SD; }

class TitleRead : public sb::agent::ReadHandle {
public:
    sb::TreeReader& reader() override { return reader_; }
    Volume save;  // détruit après reader_ : le fichier ouvert est fermé avant la save

private:
    VolumeReader reader_{save, ""};
};

class FileRead : public sb::agent::ReadHandle {
public:
    explicit FileRead(const std::string& path) : reader_(card(), path) {}
    sb::TreeReader& reader() override { return reader_; }

private:
    SingleFileReader reader_;
};

class Write : public sb::agent::WriteHandle {
public:
    Write(CtrBackend& backend, Location loc, std::string tmp)
        : backend_(backend), loc_(std::move(loc)), tmp_(std::move(tmp)), writer_(new VolumeWriter(card(), tmp_)) {}
    ~Write() override {
        writer_.reset();
        card().removeTree(tmp_);
    }
    sb::TreeWriter& writer() override { return *writer_; }

    bool install(const sb::Sha256::Digest& expected, const sb::Progress& /*progress*/, std::string& note,
                 std::string& err) override {
        writer_.reset();
        // Relit ce qui a été écrit sur la carte SD avant de toucher à la save.
        VolumeReader received(card(), tmp_);
        sb::Sha256::Digest got{};
        if (!hashOf(received, got, err)) return false;
        if (got != expected) {
            err = sb::tr("Data corrupted while writing to the SD card");
            return false;
        }
        return backend_.install(loc_, tmp_, expected, note, err);
    }

private:
    CtrBackend& backend_;
    Location loc_;
    std::string tmp_;
    std::unique_ptr<VolumeWriter> writer_;
};

// Pendant qu'une save est réécrite : pas de retour au menu HOME, pas de veille.
class NoInterruption {
public:
    NoInterruption() : home_(aptIsHomeAllowed()), sleep_(aptIsSleepAllowed()) {
        aptSetHomeAllowed(false);
        aptSetSleepAllowed(false);
    }
    ~NoInterruption() {
        aptSetHomeAllowed(home_);
        aptSetSleepAllowed(sleep_);
    }

private:
    bool home_, sleep_;
};

}  // namespace

// ---------------------------------------------------------------- Listes

Response CtrBackend::listProfiles() {  // la 3DS n'a pas de profils : une seule ligne
    Response r = Response::success();
    r.rows.push_back({std::string(32, '0'), "3DS"});
    return r;
}

Response CtrBackend::listTitles(const std::string& /*userId*/) {
    Response r = Response::success();
    for (const auto& t : titles_.list()) {
        r.rows.push_back({idToHex(t.id), t.name});
        if (t.media == MEDIATYPE_GAME_CARD) r.rows.back().push_back("card");
    }
    return r;
}

Response CtrBackend::listApps() {  // pour le choix d'une image : la même en cartouche et installé
    Response r = Response::success();
    for (const auto& t : titles_.list()) {
        const std::string id = idToHex(t.id);
        const bool twice = !r.rows.empty() && r.rows.front()[0] == id;  // la cartouche est en premier
        if (!twice) r.rows.push_back({id, t.name});
    }
    return r;
}

std::string CtrBackend::cartridge() {
    const u64 slot = titles_.slot();
    return slot == 0 ? std::string() : slot == Titles::kDsCard ? std::string("nds") : idToHex(slot);
}

Response CtrBackend::listDir(const std::string& sdPath) {
    std::vector<DirItem> items;
    if (!card().list(onCard(sdPath), items)) return Response::failure(sb::trf("Folder not found: {0}", sdPath));
    Response r = Response::success();
    for (const auto& item : items) r.rows.push_back({item.name, item.isDir ? "d" : "f", std::to_string(item.size)});
    return r;
}

// L'app occupe la console à la place des jeux : aucun ne peut être ouvert. Reste la cartouche absente.
bool CtrBackend::isBusy(const Location& loc) {
    u64 id = 0;
    return loc.card && (!idFromHex(loc.titleId, id) || !titles_.cardInserted(id));
}

// ---------------------------------------------------------------- Images

bool CtrBackend::gameImage(const Location& loc, int& side, std::vector<uint8_t>& rgba) {
    if (loc.kind == Location::Kind::Ctr) {
        u64 id = 0;
        Title title;
        if (!idFromHex(loc.titleId, id) || !titles_.find(id, title)) return false;
        side = sb::dsmedia::kSmdhIcon;
        rgba = sb::dsmedia::iconToRgba(title.icon, side);
        return !rgba.empty();
    }
    if (loc.kind != Location::Kind::Nds) return false;
    for (const auto& rom : sb::dsmedia::ndsRomPaths(loc.path)) {
        Handle file = 0;
        if (!card().open(onCard(rom), FS_OPEN_READ, file)) continue;
        u64 size = 0;
        FSFILE_GetSize(file, &size);
        const bool ok = sb::dsmedia::ndsIcon(
            [file](uint64_t offset, size_t n, void* out) {
                u32 got = 0;
                return R_SUCCEEDED(FSFILE_Read(file, &got, offset, out, static_cast<u32>(n))) && got == n;
            },
            size, rgba);
        FSFILE_Close(file);
        side = sb::dsmedia::kNdsIcon;
        if (ok) return true;
    }
    return false;
}

bool CtrBackend::readIcon(const std::string& kind, const std::string& arg, std::string& image, std::string& err) {
    Location loc;
    if (kind == "title") {
        loc.kind = Location::Kind::Ctr;
        loc.titleId = arg;
    } else if (kind == "nds") {
        loc.kind = Location::Kind::Nds;
        loc.path = arg;
    }
    int side = 0;
    std::vector<uint8_t> rgba;
    if (loc.kind != Location::Kind::Sd && gameImage(loc, side, rgba) && sb::png::encode(side, side, rgba.data(), image)) {
        return true;
    }
    err = sb::tr("No icon for this game");
    return false;
}

// ---------------------------------------------------------------- Lecture

bool CtrBackend::present(const Location& loc, u64 id, std::string& err) {
    if (loc.card) {
        if (titles_.cardInserted(id)) return true;
        err = sb::agent::busyText(loc);
        return false;
    }
    if (titles_.installed(id)) return true;
    err = titles_.cardInserted(id)
              ? sb::tr("This game is not installed on this 3DS. For its cartridge, add it separately: \"Add a game\", then the cartridge at the top.")
              : sb::tr("This game is not installed on this 3DS.");
    return false;
}

bool CtrBackend::openSave(const Location& loc, Volume& save, bool& missing, std::string& err) {
    missing = false;
    u64 id = 0;
    if (!parseId(loc, id, err) || !present(loc, id, err)) return false;
    const Result rc = save.openSave(mediaOf(loc), id);
    if (R_SUCCEEDED(rc)) return true;
    missing = saveMissing(rc);
    err = missing ? std::string(sb::tr("No save data yet for this game: start it once on the 3DS."))
                  : sb::trf("Unable to open the save data (error {0})", hexCode(rc));
    return false;
}

std::unique_ptr<sb::agent::ReadHandle> CtrBackend::openRead(const Location& loc, bool& missing, std::string& err) {
    missing = false;
    if (loc.kind == Location::Kind::Nds) {
        auto handle = std::make_unique<FileRead>(onCard(loc.path));
        if (!handle->reader().list(handle->entries, err)) return nullptr;
        missing = handle->entries.empty();
        if (missing) return nullptr;
        return handle;
    }
    auto handle = std::make_unique<TitleRead>();
    if (!openSave(loc, handle->save, missing, err)) return nullptr;
    if (!handle->reader().list(handle->entries, err)) return nullptr;
    return handle;
}

std::unique_ptr<sb::agent::WriteHandle> CtrBackend::openWrite(const Location& loc, std::string& err) {
    if (loc.kind == Location::Kind::Nds) {
        if (card().isDir(onCard(loc.path))) {
            err = sb::trf("This is not a file: {0}", loc.path);
            return nullptr;
        }
    } else {
        // Vérifie tout de suite que la save existe : on ne sait pas la créer.
        Volume probe;
        bool missing = false;
        if (!openSave(loc, probe, missing, err)) return nullptr;
    }
    const std::string tmp = kTmpDir + "/incoming";
    card().removeTree(tmp);
    if (!card().makeDirs(tmp)) {
        err = sb::tr("Unable to create the temporary folder on the SD card");
        return nullptr;
    }
    return std::make_unique<Write>(*this, loc, tmp);
}

// ---------------------------------------------------------------- Installation

size_t CtrBackend::keepFor(const Location& loc) const {
    const auto it = gameKeep_.find(loc.key());
    const size_t n = it != gameKeep_.end() ? static_cast<size_t>(std::max(0, it->second)) : keep_;
    return keepOne_ ? std::max<size_t>(n, 1) : n;
}

std::string CtrBackend::keptNote(const Location& loc, const std::string& backup) const {
    return keepFor(loc) > 0 ? sb::trf("Old save data kept in {0}", "sdmc:" + backup)
                            : std::string(sb::tr("Backups are off: the old save data was not kept."));
}

bool CtrBackend::install(const Location& loc, const std::string& srcDir, const sb::Sha256::Digest& digest,
                         std::string& note, std::string& err) {
    const NoInterruption guard;
    return loc.kind == Location::Kind::Nds ? installFile(loc, srcDir, note, err)
                                           : installTitle(loc, srcDir, digest, note, err);
}

// Jeu DS : le nouveau fichier est déjà complet à côté, l'ancien devient la copie de sécurité.
bool CtrBackend::installFile(const Location& loc, const std::string& srcDir, std::string& note, std::string& err) {
    std::vector<sb::Entry> entries;
    VolumeReader received(card(), srcDir);
    if (!received.list(entries, err) || !sb::agent::checkSingleFileTree(entries, err)) return false;

    const std::string target = onCard(loc.path);
    const bool had = card().isFile(target);
    std::string keyDir, backup, saved;
    if (had) {
        keyDir = prepareBackupDir(loc);
        backup = keyDir + "/" + newCopyName(keyDir);
        saved = backup + "/" + sb::agent::kSingleFile;
        if (!card().makeDirs(backup) || !card().rename(target, saved)) {
            card().removeTree(backup);
            err = sb::trf("Unable to move the old save data ({0})", loc.path);
            return false;
        }
    } else if (!card().makeDirs(parentOf(target))) {
        err = sb::trf("Unable to create the folder: {0}", "sdmc:" + parentOf(target));
        return false;
    }
    if (!card().rename(srcDir + "/" + sb::agent::kSingleFile, target)) {
        err = sb::trf("Unable to install the new save data in {0}", loc.path);
        if (had && card().rename(saved, target)) card().removeTree(backup);
        return false;
    }
    note.clear();  // pas de save avant
    if (had) {
        prune(keyDir, keepFor(loc));
        note = keptNote(loc, backup);
    }
    return true;
}

// Remplace le contenu de la save par celui de srcDir, puis la rouvre, la relit et compare son
// empreinte. Rien n'est définitif avant commit().
bool CtrBackend::replaceSave(const Location& loc, const std::string& srcDir, const sb::Sha256::Digest& digest,
                             std::string& err) {
    VolumeReader source(card(), srcDir);
    std::vector<sb::Entry> entries;
    if (!source.list(entries, err)) return false;

    bool missing = false;
    {
        Volume save;
        if (!openSave(loc, save, missing, err) || !save.removeContents("", err)) return false;
        VolumeWriter writer(save, "");
        if (!sb::copyTree(source, entries, writer, err, progressFor(sb::tr("Writing the save data")))) return false;
        if (!save.commit()) {
            err = sb::tr("Unable to commit the save data");
            return false;
        }
    }
    Volume save;
    if (!openSave(loc, save, missing, err)) return false;
    VolumeReader written(save, "");
    sb::Sha256::Digest got{};
    if (!hashOf(written, got, err)) return false;
    if (got != digest) {
        err = sb::tr("The save data read back does not match what was written");
        return false;
    }
    return true;
}

bool CtrBackend::installTitle(const Location& loc, const std::string& srcDir, const sb::Sha256::Digest& digest,
                              std::string& note, std::string& err) {
    u64 id = 0;
    const FS_MediaType media = mediaOf(loc);
    if (!parseId(loc, id, err) || !present(loc, id, err)) return false;

    {
        VolumeReader received(card(), srcDir);
        std::vector<sb::Entry> incoming;
        if (!received.list(incoming, err)) return false;
        const u32 where[3] = {static_cast<u32>(media), static_cast<u32>(id), static_cast<u32>(id >> 32)};
        u32 total = 0, dirs = 0, files = 0;
        bool twice = false;
        if (R_SUCCEEDED(FSUSER_GetFormatInfo(&total, &dirs, &files, &twice, ARCHIVE_USER_SAVEDATA,
                                             {PATH_BINARY, sizeof(where), where})) &&
            total > 0 && sb::totalBytes(incoming) > total) {
            err = sb::trf("Save data too large ({0}) for the Switch save ({1})", sb::humanSize(sb::totalBytes(incoming)),
                          sb::humanSize(total));
            return false;
        }
    }

    // Copie de sécurité sur la carte SD.
    const std::string keyDir = prepareBackupDir(loc);
    const std::string backup = keyDir + "/" + newCopyName(keyDir);
    Title title;
    if (loc.card && titles_.find(id, title) && readText(keyDir + "/" + kNameFile) != title.name) {
        writeText(keyDir + "/" + kNameFile, title.name);
    }
    sb::Sha256::Digest before{};
    {
        Volume save;
        bool missing = false;
        if (!openSave(loc, save, missing, err)) return false;
        std::vector<sb::Entry> entries;
        VolumeReader reader(save, "");
        VolumeWriter writer(card(), backup);
        if (!card().makeDirs(backup)) {
            err = sb::trf("Unable to create the folder: {0}", "sdmc:" + backup);
            return false;
        }
        sb::Sha256::Digest copied{};
        VolumeReader check(card(), backup);
        if (!reader.list(entries, err) || !sb::copyTree(reader, entries, writer, err, progressFor(sb::tr("Backing up"))) ||
            !hashOf(reader, before, err) || !hashOf(check, copied, err) || before != copied) {
            if (err.empty()) err = sb::tr("Data corrupted while writing to the SD card");
            err = sb::trf("Unable to make a backup: {0}", err);
            card().removeTree(backup);
            return false;
        }
    }

    if (!replaceSave(loc, srcDir, digest, err)) {
        std::string restoreErr;
        if (replaceSave(loc, backup, before, restoreErr)) {
            err += std::string(" ") + sb::tr("(original save data restored)");
        } else {
            err += "; " + sb::trf("UNABLE TO RESTORE THE ORIGINAL ({0}), copy on the SD card: {1}", restoreErr, "sdmc:" + backup);
        }
        return false;
    }
    // Jeu installé : la console garde à part un numéro qui change à chaque sauvegarde, et refuse une
    // save plus ancienne (« données corrompues »). Effacé, il est recréé au prochain lancement.
    if (!loc.card) {
        u64 value = (static_cast<u64>(SECUREVALUE_SLOT_SD) << 32) | (id & 0xFFFFFF00u);
        u8 existed = 0;
        FSUSER_ControlSecureSave(SECURESAVE_ACTION_DELETE, &value, sizeof(value), &existed, sizeof(existed));
    }
    // Jamais en cas d'échec : la copie peut être la seule save restante.
    prune(keyDir, keepFor(loc));
    note = keptNote(loc, backup);
    return true;
}

// ---------------------------------------------------------------- Copies de sécurité

std::vector<sb::compact::Host::BackupSet> CtrBackend::listBackups() {
    std::vector<sb::compact::Host::BackupSet> out;
    for (const auto& key : subdirs(kBackupDir)) {
        sb::compact::Host::BackupSet set;
        set.id = key;
        std::vector<std::string> args;
        std::string line;
        for (char c : readText(kBackupDir + "/" + key + "/" + kLocationFile)) {
            if (c != '\n') {
                line += c;
                continue;
            }
            args.push_back(line);
            line.clear();
        }
        std::string err;
        if (!Location::fromArgs(args, set.loc, err)) continue;  // fichier abîmé
        set.copies = subdirs(kBackupDir + "/" + key);
        std::reverse(set.copies.begin(), set.copies.end());
        if (set.copies.empty()) continue;
        if (set.loc.kind == Location::Kind::Ctr) {
            u64 id = 0;
            Title title;
            if (idFromHex(set.loc.titleId, id) && titles_.find(id, title)) set.label = title.name;
            else set.label = readText(kBackupDir + "/" + key + "/" + kNameFile);
            if (set.label.empty()) set.label = set.loc.titleId;
        } else {
            const std::string file = set.loc.path.substr(set.loc.path.find_last_of('/') + 1);
            set.label = file.substr(0, file.find_last_of('.'));
        }
        out.push_back(std::move(set));
    }
    return out;
}

bool CtrBackend::restoreBackup(const sb::compact::Host::BackupSet& set, const std::string& copy, std::string& note,
                               std::string& err) {
    // On travaille sur une copie : la copie choisie reste intacte quoi qu'il arrive.
    const std::string tmp = kTmpDir + "/restore";
    card().removeTree(tmp);
    if (!card().makeDirs(tmp)) {
        err = sb::tr("Unable to create the temporary folder");
        return false;
    }
    VolumeReader source(card(), kBackupDir + "/" + set.id + "/" + copy);
    VolumeReader check(card(), tmp);
    VolumeWriter writer(card(), tmp);
    std::vector<sb::Entry> entries;
    sb::Sha256::Digest wanted{}, got{};
    bool ok = source.list(entries, err) && sb::copyTree(source, entries, writer, err, progressFor(sb::tr("Preparing"))) &&
              hashOf(source, wanted, err) && hashOf(check, got, err);
    if (ok && wanted != got) {
        err = sb::tr("Data corrupted while writing to the SD card");
        ok = false;
    }
    if (ok) {
        keepOne_ = true;  // la save actuelle est toujours mise de côté, même si les copies sont désactivées
        ok = install(set.loc, tmp, wanted, note, err);
        keepOne_ = false;
    }
    card().removeTree(tmp);
    return ok;
}

}  // namespace ctr
