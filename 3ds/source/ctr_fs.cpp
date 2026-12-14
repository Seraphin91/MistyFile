#include "ctr_fs.hpp"

#include <algorithm>
#include <cstring>

#include "agent.hpp"
#include "ds_media.hpp"
#include "i18n.hpp"

namespace ctr {
namespace {

// Chemin au format de la console. Le texte doit vivre le temps de l'appel.
class Path {
public:
    explicit Path(const std::string& utf8) : text_(sb::dsmedia::utf8ToUtf16(utf8.empty() ? "/" : utf8)) {}
    operator FS_Path() const {
        return {PATH_UTF16, static_cast<u32>((text_.size() + 1) * 2), text_.c_str()};
    }

private:
    std::u16string text_;
};

constexpr u32 kBatch = 32;

}  // namespace

std::string onCard(const std::string& sdPath) {
    return sdPath.rfind("sdmc:", 0) == 0 ? sdPath.substr(5) : sdPath;
}

std::string join(const std::string& dir, const std::string& name) {
    if (name.empty()) return dir;
    return !dir.empty() && dir.back() == '/' ? dir + name : dir + "/" + name;
}

std::string parentOf(const std::string& path) {
    const size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? std::string() : path.substr(0, slash);
}

// ---------------------------------------------------------------- Volume

Result Volume::openSd() {
    close();
    const Result rc = FSUSER_OpenArchive(&archive_, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""));
    open_ = R_SUCCEEDED(rc);
    return rc;
}

Result Volume::openSave(FS_MediaType media, u64 titleId) {
    close();
    const u32 id[3] = {static_cast<u32>(media), static_cast<u32>(titleId), static_cast<u32>(titleId >> 32)};
    const Result rc = FSUSER_OpenArchive(&archive_, ARCHIVE_USER_SAVEDATA, {PATH_BINARY, sizeof(id), id});
    open_ = R_SUCCEEDED(rc);
    return rc;
}

void Volume::close() {
    if (open_) FSUSER_CloseArchive(archive_);
    open_ = false;
}

bool Volume::list(const std::string& dir, std::vector<DirItem>& out) const {
    out.clear();
    Handle handle = 0;
    if (!open_ || R_FAILED(FSUSER_OpenDirectory(&handle, archive_, Path(dir)))) return false;
    std::vector<FS_DirectoryEntry> batch(kBatch);
    bool ok = true;
    while (true) {
        u32 count = 0;
        if (R_FAILED(FSDIR_Read(handle, &count, kBatch, batch.data()))) {
            ok = false;
            break;
        }
        for (u32 i = 0; i < count; ++i) {
            DirItem item;
            item.name = sb::dsmedia::utf16ToUtf8(batch[i].name, sizeof(batch[i].name) / sizeof(batch[i].name[0]));
            if (item.name.empty() || item.name == "." || item.name == "..") continue;
            item.isDir = (batch[i].attributes & FS_ATTRIBUTE_DIRECTORY) != 0;
            item.size = item.isDir ? 0 : batch[i].fileSize;
            out.push_back(std::move(item));
        }
        if (count < kBatch) break;
    }
    FSDIR_Close(handle);
    std::sort(out.begin(), out.end(), [](const DirItem& a, const DirItem& b) {
        return a.isDir != b.isDir ? a.isDir : a.name < b.name;
    });
    return ok;
}

bool Volume::isDir(const std::string& path) const {
    Handle handle = 0;
    if (!open_ || R_FAILED(FSUSER_OpenDirectory(&handle, archive_, Path(path)))) return false;
    FSDIR_Close(handle);
    return true;
}

bool Volume::isFile(const std::string& path, uint64_t* size) const {
    Handle handle = 0;
    if (!open(path, FS_OPEN_READ, handle)) return false;
    u64 bytes = 0;
    const bool ok = R_SUCCEEDED(FSFILE_GetSize(handle, &bytes));
    FSFILE_Close(handle);
    if (ok && size) *size = bytes;
    return ok;
}

bool Volume::makeDir(const std::string& path) {
    if (!open_) return false;
    return R_SUCCEEDED(FSUSER_CreateDirectory(archive_, Path(path), 0)) || isDir(path);
}

bool Volume::makeDirs(const std::string& path) {
    if (path.empty() || path == "/" || isDir(path)) return true;
    return makeDirs(parentOf(path)) && makeDir(path);
}

bool Volume::removeFile(const std::string& path) {
    return open_ && R_SUCCEEDED(FSUSER_DeleteFile(archive_, Path(path)));
}

bool Volume::rename(const std::string& from, const std::string& to) {
    if (!open_) return false;
    const Path a(from), b(to);
    return isDir(from) ? R_SUCCEEDED(FSUSER_RenameDirectory(archive_, a, archive_, b))
                       : R_SUCCEEDED(FSUSER_RenameFile(archive_, a, archive_, b));
}

bool Volume::removeContents(const std::string& dir, std::string& err) {
    std::vector<DirItem> items;
    if (!list(dir, items)) {
        err = sb::trf("Unable to open the folder: {0}", dir.empty() ? std::string("/") : dir);
        return false;
    }
    for (const auto& item : items) {
        const std::string path = join(dir, item.name);
        if (item.isDir) {
            if (!removeContents(path, err)) return false;
            if (R_SUCCEEDED(FSUSER_DeleteDirectory(archive_, Path(path)))) continue;
        } else if (removeFile(path)) {
            continue;
        }
        err = sb::trf("Unable to delete: {0}", path);
        return false;
    }
    return true;
}

void Volume::removeTree(const std::string& path) {
    if (path.empty() || path == "/") return;
    if (isDir(path)) {
        std::string err;
        removeContents(path, err);
        FSUSER_DeleteDirectory(archive_, Path(path));
    } else {
        removeFile(path);
    }
}

bool Volume::open(const std::string& path, u32 flags, Handle& out) const {
    return open_ && R_SUCCEEDED(FSUSER_OpenFile(&out, archive_, Path(path), flags, 0));
}

bool Volume::create(const std::string& path, uint64_t size) {
    return open_ && R_SUCCEEDED(FSUSER_CreateFile(archive_, Path(path), 0, size));
}

bool Volume::commit() {
    return open_ && R_SUCCEEDED(FSUSER_ControlArchive(archive_, ARCHIVE_ACTION_COMMIT_SAVE_DATA, nullptr, 0, nullptr, 0));
}

bool saveMissing(Result rc) {
    constexpr int kModuleFs = 17, kNotFormatted = 340;
    return R_FAILED(rc) && (R_SUMMARY(rc) == RS_NOTFOUND ||
                            (R_MODULE(rc) == kModuleFs && R_DESCRIPTION(rc) == kNotFormatted));
}

namespace {
Volume g_card;
}  // namespace
Volume& card() { return g_card; }
Result openCard() { return g_card.openSd(); }

// ---------------------------------------------------------------- Petits fichiers

bool writeText(const std::string& path, const std::string& text) {
    const std::string fresh = path + ".new";
    {
        VolumeWriter writer(card(), parentOf(fresh));
        if (!writer.beginFile(fresh.substr(parentOf(fresh).size() + 1), text.size()) ||
            (!text.empty() && !writer.write(text.data(), text.size())) || !writer.endFile()) {
            card().removeFile(fresh);
            return false;
        }
    }
    card().removeFile(path);
    return card().rename(fresh, path);
}

std::string readText(const std::string& path) {
    Handle handle = 0;
    // Éteinte entre les deux dernières étapes de writeText : le nouveau contenu est complet.
    if (!card().open(path, FS_OPEN_READ, handle) && !card().open(path + ".new", FS_OPEN_READ, handle)) return "";
    u64 size = 0;
    std::string out;
    constexpr u64 kMax = 4 * 1024 * 1024;  // ces fichiers font quelques Ko
    if (R_SUCCEEDED(FSFILE_GetSize(handle, &size)) && size > 0 && size <= kMax) {
        out.resize(static_cast<size_t>(size));
        u32 got = 0;
        if (R_FAILED(FSFILE_Read(handle, &got, 0, &out[0], static_cast<u32>(size)))) got = 0;
        out.resize(got);
    }
    FSFILE_Close(handle);
    return out;
}

// ---------------------------------------------------------------- VolumeReader

bool VolumeReader::list(std::vector<sb::Entry>& out, std::string& err) {
    out.clear();
    return walk("", out, err);
}

bool VolumeReader::walk(const std::string& rel, std::vector<sb::Entry>& out, std::string& err) {
    const std::string dir = rel.empty() ? root_ : join(root_, rel);
    std::vector<DirItem> items;
    if (!volume_.list(dir, items)) {
        err = sb::trf("Unable to open the folder: {0}", dir.empty() ? std::string("/") : dir);
        return false;
    }
    for (const auto& item : items) {
        sb::Entry e;
        e.path = rel.empty() ? item.name : rel + "/" + item.name;
        e.isDir = item.isDir;
        e.size = item.size;
        out.push_back(e);
        if (item.isDir && !walk(e.path, out, err)) return false;
    }
    return true;
}

bool VolumeReader::openPath(const std::string& full) {
    closeFile();
    at_ = 0;
    return volume_.open(full, FS_OPEN_READ, file_);
}

bool VolumeReader::openFile(const std::string& path) { return openPath(join(root_, path)); }

long long VolumeReader::read(void* buf, size_t len) {
    if (!file_) return -1;
    if (len == 0) return 0;
    u32 got = 0;
    if (R_FAILED(FSFILE_Read(file_, &got, at_, buf, static_cast<u32>(len)))) return -1;
    at_ += got;
    return got;
}

void VolumeReader::closeFile() {
    if (file_) FSFILE_Close(file_);
    file_ = 0;
}

bool SingleFileReader::list(std::vector<sb::Entry>& out, std::string& err) {
    out.clear();
    uint64_t size = 0;
    if (!volume_.isFile(root_, &size)) {
        if (!volume_.isDir(root_)) return true;
        err = sb::trf("This is not a file: {0}", "sdmc:" + root_);
        return false;
    }
    if (size > sb::agent::kMaxSingleFile) {
        err = sb::tr("File too large");
        return false;
    }
    sb::Entry e;
    e.path = sb::agent::kSingleFile;
    e.size = size;
    out.push_back(e);
    return true;
}

bool SingleFileReader::openFile(const std::string& path) { return path == sb::agent::kSingleFile && openPath(root_); }

// ---------------------------------------------------------------- VolumeWriter

bool VolumeWriter::makeDir(const std::string& path) { return volume_.makeDir(join(root_, path)); }

bool VolumeWriter::beginFile(const std::string& path, uint64_t size) {
    closeFile();
    const std::string full = join(root_, path);
    at_ = 0;
    size_ = size;
    if (!volume_.create(full, size)) {  // existe déjà : remplacé
        volume_.removeFile(full);
        if (!volume_.create(full, size)) return false;
    }
    return volume_.open(full, FS_OPEN_WRITE, file_);
}

bool VolumeWriter::write(const void* buf, size_t len) {
    if (!file_ || at_ + len > size_) return false;
    if (len == 0) return true;
    u32 done = 0;
    if (R_FAILED(FSFILE_Write(file_, &done, at_, buf, static_cast<u32>(len), 0)) || done != len) return false;
    at_ += len;
    return true;
}

bool VolumeWriter::endFile() {
    if (!file_) return false;
    const bool ok = at_ == size_ && R_SUCCEEDED(FSFILE_Flush(file_));
    const bool closed = R_SUCCEEDED(FSFILE_Close(file_));
    file_ = 0;
    return ok && closed;
}

void VolumeWriter::closeFile() {
    if (file_) FSFILE_Close(file_);
    file_ = 0;
}

}  // namespace ctr
