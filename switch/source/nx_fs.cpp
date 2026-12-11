#include "nx_fs.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>

#include "i18n.hpp"

namespace nx {

std::string join(const std::string& root, const std::string& rel) {
    return rel.empty() ? root + "/" : root + "/" + rel;
}

bool mkdirs(const std::string& path) {
    const size_t device = path.find(":/");
    size_t start = device == std::string::npos ? 0 : device + 2;
    while (true) {
        const size_t slash = path.find('/', start);
        const std::string part = path.substr(0, slash);
        if (!part.empty() && part.back() != ':' && part.back() != '/') {
            if (mkdir(part.c_str(), 0777) != 0 && errno != EEXIST) return false;
        }
        if (slash == std::string::npos) break;
        start = slash + 1;
    }
    return true;
}

bool removeContents(const std::string& root, std::string& err) {
    PosixTreeReader reader(root);
    std::vector<sb::Entry> entries;
    if (!reader.list(entries, err)) return false;
    sb::sortEntries(entries);
    // Ordre inverse : le contenu d'un dossier est supprimé avant le dossier.
    for (auto it = entries.rbegin(); it != entries.rend(); ++it) {
        const std::string full = join(root, it->path);
        const int rc = it->isDir ? rmdir(full.c_str()) : unlink(full.c_str());
        if (rc != 0) {
            err = sb::trf("Unable to delete: {0}", full);
            return false;
        }
    }
    return true;
}

void removeTree(const std::string& root) {
    struct stat st {};
    if (stat(root.c_str(), &st) != 0) return;
    std::string err;
    removeContents(root, err);
    rmdir(root.c_str());
}

std::vector<std::string> listSubdirs(const std::string& dir) {
    std::vector<std::string> out;
    DIR* d = opendir(dir.c_str());
    if (!d) return out;
    while (dirent* ent = readdir(d)) {
        const std::string name = ent->d_name;
        if (name == "." || name == "..") continue;
        struct stat st {};
        if (stat(join(dir, name).c_str(), &st) == 0 && S_ISDIR(st.st_mode)) out.push_back(name);
    }
    closedir(d);
    std::sort(out.begin(), out.end());
    return out;
}

// ---------------------------------------------------------------- PosixTreeReader

bool PosixTreeReader::list(std::vector<sb::Entry>& out, std::string& err) {
    out.clear();
    return walk("", out, err);
}

bool PosixTreeReader::walk(const std::string& rel, std::vector<sb::Entry>& out, std::string& err) {
    const std::string dirPath = join(root_, rel);
    DIR* d = opendir(dirPath.c_str());
    if (!d) {
        err = sb::trf("Unable to open the folder: {0}", dirPath);
        return false;
    }
    // On lit tous les noms avant de descendre : un seul dossier ouvert à la fois.
    std::vector<std::string> names;
    while (dirent* ent = readdir(d)) {
        const std::string name = ent->d_name;
        if (name != "." && name != "..") names.push_back(name);
    }
    closedir(d);

    for (const auto& name : names) {
        const std::string childRel = rel.empty() ? name : rel + "/" + name;
        const std::string full = join(root_, childRel);
        struct stat st {};
        if (stat(full.c_str(), &st) != 0) {
            err = sb::trf("Unable to read the file information: {0}", full);
            return false;
        }
        sb::Entry e;
        e.path = childRel;
        if (S_ISDIR(st.st_mode)) {
            e.isDir = true;
            out.push_back(e);
            if (!walk(childRel, out, err)) return false;
        } else if (S_ISREG(st.st_mode)) {
            e.size = static_cast<uint64_t>(st.st_size);
            out.push_back(e);
        }
    }
    return true;
}

// Lecture directe, sans stdio : le tampon de stdio fait 1 Ko sur la Switch (BUFSIZ de devkitA64),
// soit un appel au service FS par Ko lu. Ici, un appel par morceau demandé (64 Ko).
bool PosixTreeReader::openFile(const std::string& path) {
    closeFile();
    fd_ = ::open(join(root_, path).c_str(), O_RDONLY);
    return fd_ >= 0;
}

long long PosixTreeReader::read(void* buf, size_t len) {
    if (fd_ < 0) return -1;
    auto* p = static_cast<char*>(buf);
    size_t got = 0;
    while (got < len) {
        const ssize_t n = ::read(fd_, p + got, len - got);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) return got > 0 ? static_cast<long long>(got) : -1;
        if (n == 0) break;  // fin du fichier
        got += static_cast<size_t>(n);
    }
    return static_cast<long long>(got);
}

void PosixTreeReader::closeFile() {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
}

// ---------------------------------------------------------------- PosixTreeWriter

PosixTreeWriter::~PosixTreeWriter() {
    if (file_) std::fclose(file_);
}

namespace {
// Tampon d'écriture de 64 Ko au lieu de 1 Ko : moins d'écritures, plus grosses (surtout dans une save).
FILE* openForWrite(const std::string& path, const char* mode) {
    FILE* f = std::fopen(path.c_str(), mode);
    if (f) std::setvbuf(f, nullptr, _IOFBF, 64 * 1024);
    return f;
}
}  // namespace

bool PosixTreeWriter::makeDir(const std::string& path) {
    const std::string full = join(root_, path);
    return mkdir(full.c_str(), 0777) == 0 || errno == EEXIST;
}

bool PosixTreeWriter::beginFile(const std::string& path, uint64_t /*size*/) {
    if (file_) std::fclose(file_);
    current_ = join(root_, path);
    file_ = openForWrite(current_, "wb");
    return file_ != nullptr;
}

bool PosixTreeWriter::write(const void* buf, size_t len) {
    return file_ && std::fwrite(buf, 1, len, file_) == len;
}

bool PosixTreeWriter::endFile() {
    if (!file_) return false;
    const bool ok = std::fclose(file_) == 0;
    file_ = nullptr;
    return ok;
}

// ---------------------------------------------------------------- SaveTreeWriter

bool commitSave() { return R_SUCCEEDED(fsdevCommitDevice(kSaveDevice)); }

SaveTreeWriter::SaveTreeWriter(int64_t journalSize) : PosixTreeWriter(kSaveRoot) {
    if (journalSize <= 0) journalSize = 0x40000;  // inconnu : valeur prudente (256 Ko)
    const int64_t withMargin = journalSize - 0x8000;
    budget_ = withMargin > 0x4000 ? static_cast<uint64_t>(withMargin) : static_cast<uint64_t>(journalSize / 2);
}

bool SaveTreeWriter::commit() {
    sinceCommit_ = 0;
    return commitSave();
}

bool SaveTreeWriter::makeDir(const std::string& path) { return PosixTreeWriter::makeDir(path) && commit(); }

bool SaveTreeWriter::write(const void* buf, size_t len) {
    const auto* p = static_cast<const uint8_t*>(buf);
    while (len > 0) {
        if (sinceCommit_ >= budget_) {
            // Journal presque plein : on ferme, on valide, on rouvre en ajout.
            if (!file_) return false;
            const bool closed = std::fclose(file_) == 0;
            file_ = nullptr;
            if (!closed || !commit()) return false;
            file_ = openForWrite(current_, "ab");
            if (!file_) return false;
        }
        const size_t n = static_cast<size_t>(std::min<uint64_t>(len, budget_ - sinceCommit_));
        if (!file_ || std::fwrite(p, 1, n, file_) != n) return false;
        p += n;
        len -= n;
        sinceCommit_ += n;
    }
    return true;
}

bool SaveTreeWriter::endFile() { return PosixTreeWriter::endFile() && commit(); }

bool SaveTreeWriter::finish() { return commit(); }

// ---------------------------------------------------------------- MountedSave

bool MountedSave::mount(u64 applicationId, AccountUid uid, std::string& err) {
    unmount();
    FsSaveDataAttribute attr;
    std::memset(&attr, 0, sizeof(attr));
    attr.application_id = applicationId;
    attr.uid = uid;
    attr.save_data_type = FsSaveDataType_Account;

    notFound_ = false;
    FsFileSystem fs;
    const Result rc = fsOpenSaveDataFileSystem(&fs, FsSaveDataSpaceId_User, &attr);
    if (R_FAILED(rc)) {
        // 0x7D402 : module FS (2), "cible introuvable" (1002).
        notFound_ = R_MODULE(rc) == 2 && R_DESCRIPTION(rc) == 1002;
        char code[16];
        std::snprintf(code, sizeof(code), "0x%X", static_cast<unsigned>(rc));
        err = sb::trf("Unable to open the save data (code {0}). Is the game closed?", std::string(code));
        return false;
    }
    if (fsdevMountDevice(kSaveDevice, fs) == -1) {
        fsFsClose(&fs);
        err = sb::tr("Unable to mount the save data");
        return false;
    }
    mounted_ = true;
    return true;
}

void MountedSave::unmount() {
    if (mounted_) {
        fsdevUnmountDevice(kSaveDevice);
        mounted_ = false;
    }
}

bool MountedSave::totalSpace(int64_t& out) const {
    if (!mounted_) return false;
    FsFileSystem* fs = fsdevGetDeviceFileSystem(kSaveDevice);
    s64 value = 0;
    if (!fs || R_FAILED(fsFsGetTotalSpace(fs, "/", &value))) return false;
    out = value;
    return true;
}

}  // namespace nx

namespace nx {

// ---------------------------------------------------------------- Dossiers de la SD

std::string child(const std::string& dir, const std::string& name) {
    if (!dir.empty() && dir.back() == '/') return dir + name;
    return dir + "/" + name;
}

bool listDir(const std::string& dir, std::vector<DirItem>& out) {
    out.clear();
    DIR* d = opendir(dir.c_str());
    if (!d) return false;
    while (dirent* ent = readdir(d)) {
        DirItem item;
        item.name = ent->d_name;
        if (item.name == "." || item.name == "..") continue;
        struct stat st {};
        if (stat(child(dir, item.name).c_str(), &st) != 0) continue;
        item.isDir = S_ISDIR(st.st_mode);
        item.size = item.isDir ? 0 : static_cast<uint64_t>(st.st_size);
        out.push_back(item);
    }
    closedir(d);
    std::sort(out.begin(), out.end(), [](const DirItem& a, const DirItem& b) {
        if (a.isDir != b.isDir) return a.isDir;
        return a.name < b.name;
    });
    return true;
}

bool isDirectory(const std::string& path) {
    struct stat st {};
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool pathExists(const std::string& path) {
    struct stat st {};
    return stat(path.c_str(), &st) == 0;
}

bool movePath(const std::string& from, const std::string& to) { return std::rename(from.c_str(), to.c_str()) == 0; }

void pruneSubdirs(const std::string& dir, size_t keep) {
    const std::vector<std::string> names = listSubdirs(dir);  // triés : les plus anciens d'abord
    if (names.size() <= keep) return;
    for (size_t i = 0; i < names.size() - keep; ++i) removeTree(join(dir, names[i]));
}

bool writeTextFile(const std::string& path, const std::string& text) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    return std::fclose(f) == 0 && ok;
}

std::string readTextFile(const std::string& path) {
    std::string out;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return out;
    char buf[16384];  // images des jeux (64 Ko) : peu de lectures
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
    std::fclose(f);
    return out;
}

}  // namespace nx
