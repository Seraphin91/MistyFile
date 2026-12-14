#include "fs_tree.hpp"

#include <cctype>

#include "agent.hpp"
#include "i18n.hpp"

#ifdef _WIN32
#include <windows.h>
#endif

namespace sb::pc {

fs::path pathFromUtf8(const std::string& utf8) { return fs::u8path(utf8); }

std::string pathToUtf8(const fs::path& path) { return path.u8string(); }

fs::path realPath(const fs::path& path) {
    std::error_code ec;
    fs::path existing = fs::absolute(path, ec).lexically_normal();
    if (ec) return path;
    std::vector<fs::path> rest;  // composants pas encore créés, du plus profond au plus haut
    while (!fs::exists(existing, ec)) {
        const fs::path parent = existing.parent_path();
        if (parent == existing || parent.empty()) return path;
        if (!existing.filename().empty()) rest.push_back(existing.filename());
        existing = parent;
    }
#ifdef _WIN32
    const HANDLE h = CreateFileW(existing.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                 OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return path;
    std::wstring buf(MAX_PATH, L'\0');
    DWORD n = GetFinalPathNameByHandleW(h, buf.data(), static_cast<DWORD>(buf.size()), FILE_NAME_NORMALIZED);
    if (n >= buf.size()) {
        buf.resize(n + 1);
        n = GetFinalPathNameByHandleW(h, buf.data(), static_cast<DWORD>(buf.size()), FILE_NAME_NORMALIZED);
    }
    CloseHandle(h);
    if (n == 0 || n >= buf.size()) return path;
    buf.resize(n);
    if (buf.compare(0, 8, L"\\\\?\\UNC\\") == 0) buf = L"\\\\" + buf.substr(8);
    else if (buf.compare(0, 4, L"\\\\?\\") == 0) buf.erase(0, 4);
    fs::path out(buf);
#else
    fs::path out = fs::canonical(existing, ec);
    if (ec) return path;
#endif
    for (auto it = rest.rbegin(); it != rest.rend(); ++it) out /= *it;
    return out;
}

bool isRunnableFile(const std::string& name) {
    const size_t dot = name.rfind('.');
    if (dot == std::string::npos) return false;
    std::string ext = name.substr(dot + 1);
    for (auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    static const char* const kRunnable[] = {
        "exe", "com", "scr", "pif", "bat", "cmd", "ps1", "psm1", "vbs", "vbe", "js", "jse", "wsf", "wsh",
        "hta", "msi", "msp", "msc", "lnk", "url", "reg", "cpl", "dll", "ocx", "jar", "scf", "appref-ms",
        "application", "settingcontent-ms", "library-ms", "appx", "appxbundle", "msix", "msixbundle"};
    for (const char* r : kRunnable) {
        if (ext == r) return true;
    }
    return false;
}

fs::path normalizeDir(const fs::path& path) {
    fs::path out = fs::absolute(path).lexically_normal();
    if (!out.has_filename() && out.has_parent_path() && out != out.root_path()) out = out.parent_path();
    return out;
}

bool isEmptyOrMissing(const fs::path& dir) {
    std::error_code ec;
    if (!fs::exists(dir, ec)) return true;
    return fs::is_directory(dir, ec) && fs::is_empty(dir, ec);
}

// ---------------------------------------------------------------- DirReader

bool DirReader::list(std::vector<Entry>& out, std::string& err) {
    out.clear();
    std::error_code ec;
    if (!fs::is_directory(root_, ec)) {
        err = trf("Folder not found: {0}", pathToUtf8(root_));
        return false;
    }
    fs::recursive_directory_iterator it(root_, ec);
    const fs::recursive_directory_iterator end;
    while (!ec && it != end) {
        Entry e;
        e.path = it->path().lexically_relative(root_).generic_u8string();
        std::error_code typeEc;
        if (it->is_directory(typeEc)) {
            e.isDir = true;
            out.push_back(e);
        } else if (it->is_regular_file(typeEc)) {
            e.size = it->file_size(typeEc);
            out.push_back(e);
        }
        if (typeEc) {
            err = trf("Unable to read: {0}", pathToUtf8(it->path()) + " (" + typeEc.message() + ")");
            return false;
        }
        it.increment(ec);
    }
    if (ec) {
        err = trf("Unable to browse the folder: {0}", ec.message());
        return false;
    }
    return true;
}

bool DirReader::openFile(const std::string& path) {
    closeFile();
    in_.open(root_ / pathFromUtf8(path), std::ios::binary);
    return in_.is_open();
}

long long DirReader::read(void* buf, size_t len) {
    in_.read(static_cast<char*>(buf), static_cast<std::streamsize>(len));
    const std::streamsize n = in_.gcount();
    if (n == 0 && in_.bad()) return -1;
    return static_cast<long long>(n);
}

void DirReader::closeFile() {
    if (in_.is_open()) in_.close();
    in_.clear();
}

// ---------------------------------------------------------------- SingleFileReader

bool SingleFileReader::list(std::vector<Entry>& out, std::string& err) {
    out.clear();
    std::error_code ec;
    if (!fs::exists(file_, ec)) return true;
    if (!fs::is_regular_file(file_, ec)) {
        err = trf("This is not a file: {0}", pathToUtf8(file_));
        return false;
    }
    Entry e;
    e.path = agent::kSingleFile;
    e.size = fs::file_size(file_, ec);
    if (ec) {
        err = trf("Unable to read: {0}", pathToUtf8(file_) + " (" + ec.message() + ")");
        return false;
    }
    if (e.size == 0) return true;  // fichier vide (créé par un émulateur) : pas de save
    out.push_back(std::move(e));
    return true;
}

bool SingleFileReader::openFile(const std::string& path) {
    closeFile();
    if (path != agent::kSingleFile) return false;
    in_.open(file_, std::ios::binary);
    return in_.is_open();
}

long long SingleFileReader::read(void* buf, size_t len) {
    in_.read(static_cast<char*>(buf), static_cast<std::streamsize>(len));
    const std::streamsize n = in_.gcount();
    return n == 0 && in_.bad() ? -1 : static_cast<long long>(n);
}

void SingleFileReader::closeFile() {
    if (in_.is_open()) in_.close();
    in_.clear();
}

// ---------------------------------------------------------------- DirWriter

bool DirWriter::makeDir(const std::string& path) {
    std::error_code ec;
    fs::create_directories(root_ / pathFromUtf8(path), ec);
    return !ec;
}

bool DirWriter::beginFile(const std::string& path, uint64_t /*size*/) {
    if (fromNetwork_ && isRunnableFile(path)) {
        if (refused_.empty()) refused_ = path;
        return false;
    }
    const fs::path full = root_ / pathFromUtf8(path);
    std::error_code ec;
    fs::create_directories(full.parent_path(), ec);
    if (out_.is_open()) out_.close();
    out_.clear();
    out_.open(full, std::ios::binary | std::ios::trunc);
    return out_.is_open();
}

bool DirWriter::write(const void* buf, size_t len) {
    out_.write(static_cast<const char*>(buf), static_cast<std::streamsize>(len));
    return static_cast<bool>(out_);
}

bool DirWriter::endFile() {
    out_.close();
    const bool ok = !out_.fail();
    out_.clear();
    return ok;
}

// ---------------------------------------------------------------- Utilitaires

bool hashDir(const fs::path& dir, Sha256::Digest& out, std::vector<Entry>& entries, std::string& err) {
    DirReader reader(dir);
    return reader.list(entries, err) && hashTree(reader, entries, out, err);
}

bool copyDir(const fs::path& src, const fs::path& dst, std::string& err) {
    std::error_code ec;
    fs::create_directories(dst, ec);
    if (ec) {
        err = trf("Unable to create the folder: {0}", pathToUtf8(dst));
        return false;
    }
    DirReader reader(src);
    DirWriter writer(dst);
    std::vector<Entry> entries;
    return reader.list(entries, err) && copyTree(reader, entries, writer, err);
}

bool swapDirectories(const fs::path& dir, const fs::path& incoming, std::string& err) {
    std::error_code ec;
    fs::path old = dir;
    old += ".mistyfile-old";
    fs::remove_all(old, ec);

    const bool hadOld = fs::exists(dir, ec);
    if (hadOld) {
        fs::rename(dir, old, ec);
        if (ec) {
            err = trf("Unable to move the old folder (is a program using it?): {0}", ec.message());
            return false;
        }
    }
    fs::rename(incoming, dir, ec);
    if (ec) {
        err = trf("Unable to put the new folder in place: {0}", ec.message());
        if (hadOld) {
            std::error_code back;
            fs::rename(old, dir, back);
        }
        return false;
    }
    if (hadOld) fs::remove_all(old, ec);
    return true;
}

bool replaceFile(const fs::path& file, const fs::path& incoming, std::string& err) {
    std::error_code ec;
    fs::rename(incoming, file, ec);  // remplace l'ancien fichier d'un coup
    if (!ec) return true;
    err = trf("Unable to replace the file (is a program using it?): {0}", ec.message());
    return false;
}

}  // namespace sb::pc
