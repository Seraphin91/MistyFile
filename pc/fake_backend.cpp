#include "fake_backend.hpp"

#include <algorithm>
#include <fstream>

#include "fs_tree.hpp"
#include "i18n.hpp"
#include "nro.hpp"
#include "pc_util.hpp"

namespace sb::pc {
namespace {

using agent::Location;
using proto::Response;

constexpr size_t kBackupsToKeep = 5;

std::string readSmallFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
    return text;
}

class Read : public agent::ReadHandle {
public:
    explicit Read(fs::path dir) : reader_(std::move(dir)) {}
    TreeReader& reader() override { return reader_; }

private:
    DirReader reader_;
};

// Save d'un jeu DS : un fichier .sav.
class ReadFile : public agent::ReadHandle {
public:
    explicit ReadFile(fs::path file) : reader_(std::move(file)) {}
    TreeReader& reader() override { return reader_; }

private:
    SingleFileReader reader_;
};

class Write : public agent::WriteHandle {
public:
    Write(FakeBackend& backend, Location loc, fs::path tmp)
        : backend_(backend), loc_(std::move(loc)), tmp_(std::move(tmp)), writer_(new DirWriter(tmp_)) {}
    ~Write() override {
        writer_.reset();
        std::error_code ec;
        fs::remove_all(tmp_, ec);
    }
    TreeWriter& writer() override { return *writer_; }

    bool install(const Sha256::Digest& expected, const Progress& /*progress*/, std::string& note,
                 std::string& err) override {
        writer_.reset();
        Sha256::Digest got{};
        std::vector<Entry> entries;
        if (!hashDir(tmp_, got, entries, err)) return false;
        if (got != expected) {
            err = tr("Data corrupted while writing to the SD card");
            return false;
        }
        const fs::path target = backend_.pathOf(loc_);
        std::error_code ec;
        fs::path source = tmp_;
        if (loc_.singleFile()) {  // seul ce fichier est remplacé, pas ses voisins
            if (!agent::checkSingleFileTree(entries, err)) return false;
            source = tmp_ / agent::kSingleFile;
        }
        const bool had = fs::exists(target, ec);
        fs::path backup;
        const fs::path keyDir = backend_.root() / "backups" / loc_.key();
        if (had) {
            fs::create_directories(keyDir, ec);
            std::ofstream(keyDir / "location.txt") << loc_.label() << "\n";
            backup = keyDir / timestamp();
            for (int i = 2; fs::exists(backup, ec); ++i) backup = keyDir / (timestamp() + "_" + std::to_string(i));
            fs::rename(target, backup, ec);
            if (ec) {
                err = trf("Unable to move the old save data ({0})", ec.message());
                return false;
            }
        } else {
            fs::create_directories(target.parent_path(), ec);
        }
        fs::rename(source, target, ec);
        if (ec) {
            err = trf("Unable to install the new save data in {0}", ec.message());
            std::error_code back;
            if (had) fs::rename(backup, target, back);
            return false;
        }
        if (had) {
            std::vector<fs::path> copies;
            for (const auto& item : fs::directory_iterator(keyDir, ec)) {
                if (item.is_directory() || loc_.singleFile()) copies.push_back(item.path());
            }
            std::sort(copies.begin(), copies.end());
            for (size_t i = 0; i + kBackupsToKeep < copies.size(); ++i) fs::remove_all(copies[i], ec);
            note = trf("Old save data kept in {0}", pathToUtf8(backup));
        } else {
            note.clear();  // pas de save avant
        }
        return true;
    }

private:
    FakeBackend& backend_;
    Location loc_;
    fs::path tmp_;
    std::unique_ptr<DirWriter> writer_;
};

}  // namespace

fs::path FakeBackend::sdPath(const std::string& sdmcPath) const {
    // "sdmc:/a/b" -> <racine>/sd/a/b
    return root_ / "sd" / pathFromUtf8(sdmcPath.substr(6));
}

fs::path FakeBackend::pathOf(const Location& loc) const {
    switch (loc.kind) {
        case Location::Kind::Official: return titlesDir() / loc.titleId / loc.userId;
        case Location::Kind::Ctr: return (loc.card ? root_ / "card" : titlesDir()) / loc.titleId / "save";
        case Location::Kind::Sd:
        case Location::Kind::Nds: break;
    }
    return sdPath(loc.path);
}

Response FakeBackend::listProfiles() {
    Response r = Response::success();
    // 3DS : pas de profils, une seule ligne.
    if (console_ == Console::N3ds) r.rows.push_back({std::string(32, '0'), "3DS"});
    else r.rows.push_back({kUserId, "Joueur test"});
    return r;
}

Response FakeBackend::listTitles(const std::string& userId) {
    Response r = Response::success();
    std::error_code ec;
    const std::string saves = console_ == Console::N3ds ? "save" : userId;
    for (const auto& item : fs::directory_iterator(titlesDir(), ec)) {
        if (!item.is_directory() || !fs::is_directory(item.path() / saves, ec)) continue;
        const std::string id = pathToUtf8(item.path().filename());
        std::string name = readSmallFile(item.path() / "name.txt");
        r.rows.push_back({id, name.empty() ? id : name});
    }
    if (const std::string id = cartridge(); !id.empty() && fs::is_directory(root_ / "card" / id / "save", ec)) {
        const std::string name = readSmallFile(root_ / "card" / id / "name.txt");
        r.rows.insert(r.rows.begin(), {id, name.empty() ? id : name, "card"});
    }
    return r;
}

std::string FakeBackend::cartridge() const {
    std::error_code ec;
    for (const auto& item : fs::directory_iterator(root_ / "card", ec)) {
        if (item.is_directory() && !fs::exists(item.path() / "absent", ec)) return pathToUtf8(item.path().filename());
    }
    return "";
}

Response FakeBackend::listDir(const std::string& path) {
    const fs::path dir = sdPath(path);
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return Response::failure(trf("Folder not found: {0}", path));
    std::vector<proto::Row> dirs;
    std::vector<proto::Row> files;
    for (const auto& item : fs::directory_iterator(dir, ec)) {
        const std::string name = pathToUtf8(item.path().filename());
        if (item.is_directory()) dirs.push_back({name, "d", "0"});
        else files.push_back({name, "f", std::to_string(item.file_size(ec))});
    }
    std::sort(dirs.begin(), dirs.end());
    std::sort(files.begin(), files.end());
    Response r = Response::success();
    r.rows = dirs;
    r.rows.insert(r.rows.end(), files.begin(), files.end());
    return r;
}

std::unique_ptr<agent::ReadHandle> FakeBackend::openRead(const Location& loc, bool& missing, std::string& err) {
    missing = false;
    if (loc.card && isBusy(loc)) {
        err = agent::busyText(loc);
        return nullptr;
    }
    const fs::path dir = pathOf(loc);
    std::error_code ec;
    if (loc.singleFile()) {
        auto handle = std::make_unique<ReadFile>(dir);
        if (!handle->reader().list(handle->entries, err)) return nullptr;
        missing = handle->entries.empty();
        if (missing) return nullptr;
        return handle;
    }
    if (!fs::is_directory(dir, ec)) {
        missing = !fs::exists(dir, ec);
        if (!missing) err = trf("This is a file, not a folder: {0}", loc.label());
        return nullptr;
    }
    auto handle = std::make_unique<Read>(dir);
    if (!handle->reader().list(handle->entries, err)) return nullptr;
    return handle;
}

std::unique_ptr<agent::WriteHandle> FakeBackend::openWrite(const Location& loc, std::string& err) {
    std::error_code ec;
    const fs::path target = pathOf(loc);
    if (!loc.titleId.empty() && !fs::is_directory(target, ec)) {
        err = tr("No save data yet for this game and user: start the game once on the Switch");
        return nullptr;
    }
    if (!loc.singleFile() && fs::exists(target, ec) && !fs::is_directory(target, ec)) {
        err = trf("A file already has this name: {0}", loc.label());
        return nullptr;
    }
    const fs::path tmp = root_ / "tmp" / "incoming";
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp, ec);
    if (ec) {
        err = tr("Unable to create the temporary folder");
        return nullptr;
    }
    return std::make_unique<Write>(*this, loc, tmp);
}

bool FakeBackend::isBusy(const Location& loc) {
    if (loc.titleId.empty()) return false;
    if (loc.card) return cartridge() != loc.titleId;
    std::error_code ec;
    return fs::exists(titlesDir() / loc.titleId / "busy", ec);
}

}  // namespace sb::pc

namespace sb::pc {

// Jeux installés : <racine>/official/<id>/ (jeux avec save) et <racine>/apps/<id>/ (homebrews installés).
Response FakeBackend::listApps() {
    std::vector<proto::Row> rows;
    std::error_code ec;
    for (const fs::path& folder : {titlesDir(), root_ / "apps"}) {
        for (const auto& item : fs::directory_iterator(folder, ec)) {
            if (!item.is_directory()) continue;
            const std::string id = pathToUtf8(item.path().filename());
            const std::string name = readSmallFile(item.path() / "name.txt");
            rows.push_back({id, name.empty() ? id : name});
        }
    }
    std::sort(rows.begin(), rows.end(), [](const proto::Row& a, const proto::Row& b) { return a[1] < b[1]; });
    Response r = Response::success();
    r.rows = rows;
    return r;
}

bool FakeBackend::readIcon(const std::string& kind, const std::string& arg, std::string& jpeg, std::string& err) {
    std::error_code ec;
    if (kind == "title") {
        for (const fs::path& folder : {titlesDir(), root_ / "apps"}) {
            const fs::path file = folder / arg / "icon.jpg";
            if (fs::is_regular_file(file, ec)) {
                std::ifstream in(file, std::ios::binary);
                jpeg.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
                return !jpeg.empty();
            }
        }
        err = tr("No icon for this game");
        return false;
    }
    if (kind == "nds") {  // la vraie 3DS lit l'image dans la ROM
        err = tr("No icon for this game");
        return false;
    }
    const fs::path file = sdPath(arg);
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        err = trf("File not found: {0}", arg);
        return false;
    }
    const uint64_t size = fs::file_size(file, ec);
    auto readAt = [&in](uint64_t offset, size_t n, void* out) {
        in.clear();
        in.seekg(static_cast<std::streamoff>(offset));
        return static_cast<bool>(in.read(static_cast<char*>(out), static_cast<std::streamsize>(n)));
    };
    return nro::extractIcon(readAt, size, jpeg, err);
}

}  // namespace sb::pc
