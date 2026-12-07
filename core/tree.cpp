#include "tree.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>

#include "binary_io.hpp"
#include "i18n.hpp"

namespace sb {

void sortEntries(std::vector<Entry>& entries) {
    std::sort(entries.begin(), entries.end(),
              [](const Entry& a, const Entry& b) { return a.path < b.path; });
}

static bool isDeviceName(std::string name) {
    while (!name.empty() && name.back() == ' ') name.pop_back();
    for (auto& c : name) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    static const char* const kNames[] = {"CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$"};
    for (const char* n : kNames) {
        if (name == n) return true;
    }
    return name.size() == 4 && (name.compare(0, 3, "COM") == 0 || name.compare(0, 3, "LPT") == 0) &&
           name[3] >= '0' && name[3] <= '9';
}

bool isSafeRelativePath(const std::string& path) {
    if (path.empty() || path.size() > 1024) return false;
    if (path.front() == '/' || path.back() == '/') return false;
    if (path.find('\\') != std::string::npos || path.find(':') != std::string::npos ||
        path.find('\0') != std::string::npos) {
        return false;
    }
    size_t start = 0;
    while (true) {
        const size_t end = path.find('/', start);
        const std::string segment =
            path.substr(start, end == std::string::npos ? std::string::npos : end - start);
        if (segment.empty() || segment == "." || segment == "..") return false;
        // Windows retire les points et espaces finaux, et réserve les noms de périphériques
        // (CON, NUL, COM1...) : le fichier écrit ne serait pas celui reçu.
        if (segment.back() == '.' || segment.back() == ' ') return false;
        if (isDeviceName(segment.substr(0, segment.find('.')))) return false;
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return true;
}

uint64_t totalBytes(const std::vector<Entry>& entries) {
    uint64_t total = 0;
    for (const auto& e : entries) total += e.size;
    return total;
}

std::string humanSize(uint64_t bytes) {
    // Unités et séparateur décimal de la langue ("1.5 MB" / "1,5 Mo").
    auto number = [](double value, int decimals) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.*f", decimals, value);
        for (char* c = buf; *c; ++c) {
            if (*c == '.') *c = i18n::decimalSeparator();
        }
        return std::string(buf);
    };
    const double b = static_cast<double>(bytes);
    if (bytes < 1024) return trf("{0} B", bytes);
    if (bytes < 1024ull * 1024) return trf("{0} KB", number(b / 1024.0, 1));
    if (bytes < 1024ull * 1024 * 1024) return trf("{0} MB", number(b / (1024.0 * 1024.0), 1));
    return trf("{0} GB", number(b / (1024.0 * 1024.0 * 1024.0), 2));
}

void TreeHasher::addDir(const std::string& path) {
    const uint8_t tag = 'D';
    const uint8_t zero = 0;
    sha_.update(&tag, 1);
    sha_.update(path.data(), path.size());
    sha_.update(&zero, 1);
}

void TreeHasher::beginFile(const std::string& path, uint64_t size) {
    const uint8_t tag = 'F';
    const uint8_t zero = 0;
    uint8_t sizeBytes[8];
    putU64LE(sizeBytes, size);
    sha_.update(&tag, 1);
    sha_.update(path.data(), path.size());
    sha_.update(&zero, 1);
    sha_.update(sizeBytes, sizeof(sizeBytes));
}

void TreeHasher::addData(const void* data, size_t len) { sha_.update(data, len); }

bool readFileChunks(TreeReader& reader, const Entry& entry, std::vector<uint8_t>& buffer,
                    std::string& err, const std::function<bool(const uint8_t*, size_t)>& onChunk) {
    if (!reader.openFile(entry.path)) {
        err = trf("Unable to read: {0}", entry.path);
        return false;
    }
    uint64_t remaining = entry.size;
    bool ok = true;
    while (remaining > 0) {
        const size_t want = static_cast<size_t>(std::min<uint64_t>(buffer.size(), remaining));
        const long long n = reader.read(buffer.data(), want);
        if (n <= 0) {
            err = trf("Unreadable file, or modified while reading: {0}", entry.path);
            ok = false;
            break;
        }
        if (!onChunk(buffer.data(), static_cast<size_t>(n))) {
            ok = false;
            break;
        }
        remaining -= static_cast<uint64_t>(n);
    }
    reader.closeFile();
    return ok;
}

bool hashTree(TreeReader& reader, std::vector<Entry> entries, Sha256::Digest& out, std::string& err) {
    sortEntries(entries);
    TreeHasher hasher;
    std::vector<uint8_t> buffer(kChunkSize);
    for (const auto& e : entries) {
        if (e.isDir) {
            hasher.addDir(e.path);
            continue;
        }
        hasher.beginFile(e.path, e.size);
        const bool ok = readFileChunks(reader, e, buffer, err, [&](const uint8_t* data, size_t n) {
            hasher.addData(data, n);
            return true;
        });
        if (!ok) return false;
    }
    out = hasher.finish();
    return true;
}

bool copyTree(TreeReader& reader, std::vector<Entry> entries, TreeWriter& writer, std::string& err,
              const Progress& progress) {
    sortEntries(entries);
    const uint64_t total = totalBytes(entries);
    uint64_t done = 0;
    std::vector<uint8_t> buffer(kChunkSize);

    for (const auto& e : entries) {
        if (e.isDir) {
            if (!writer.makeDir(e.path)) {
                err = trf("Unable to create the folder: {0}", e.path);
                return false;
            }
            continue;
        }
        if (!writer.beginFile(e.path, e.size)) {
            err = trf("Unable to create the file: {0}", e.path);
            return false;
        }
        const bool ok = readFileChunks(reader, e, buffer, err, [&](const uint8_t* data, size_t n) {
            if (!writer.write(data, n)) {
                err = trf("Unable to write: {0}", e.path);
                return false;
            }
            done += n;
            if (progress) progress(done, total);
            return true;
        });
        const bool closed = writer.endFile();
        if (!ok) return false;
        if (!closed) {
            err = trf("Unable to write: {0}", e.path);
            return false;
        }
    }
    if (!writer.finish()) {
        err = tr("Unable to finish writing");
        return false;
    }
    if (progress) progress(total, total);
    return true;
}

}  // namespace sb
