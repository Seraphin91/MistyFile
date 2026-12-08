#include "zip.hpp"

#include <algorithm>
#include <set>

#include "i18n.hpp"
#include "miniz.h"

namespace sb::zip {
namespace {

struct WriteCtx {
    const WriteAt* write = nullptr;
};

size_t writeCallback(void* opaque, mz_uint64 offset, const void* data, size_t len) {
    auto* ctx = static_cast<WriteCtx*>(opaque);
    return (*ctx->write)(offset, data, len) ? len : 0;
}

// Lecture d'un fichier de la save pendant sa compression, avec calcul de l'empreinte.
struct FileFeed {
    TreeReader* reader = nullptr;
    TreeHasher* hasher = nullptr;
    uint64_t expected = 0;
    uint64_t offset = 0;
    bool failed = false;
    const Progress* progress = nullptr;
    uint64_t* done = nullptr;
    uint64_t total = 0;
};

size_t feedCallback(void* opaque, mz_uint64 offset, void* buf, size_t len) {
    auto* f = static_cast<FileFeed*>(opaque);
    if (f->failed || offset != f->offset) {
        f->failed = true;
        return static_cast<size_t>(-1);  // plus grand que demandé : miniz arrête tout
    }
    const uint64_t remaining = f->expected - f->offset;
    if (remaining == 0) return 0;
    const size_t want = static_cast<size_t>(std::min<uint64_t>(len, remaining));
    const long long n = f->reader->read(buf, want);
    if (n <= 0) {
        f->failed = true;  // fichier raccourci ou illisible pendant la lecture
        return static_cast<size_t>(-1);
    }
    f->hasher->addData(buf, static_cast<size_t>(n));
    f->offset += static_cast<uint64_t>(n);
    *f->done += static_cast<uint64_t>(n);
    if (*f->progress) (*f->progress)(*f->done, f->total);
    return static_cast<size_t>(n);
}

struct ReadCtx {
    const ReadAt* read = nullptr;
};

size_t readCallback(void* opaque, mz_uint64 offset, void* data, size_t len) {
    auto* ctx = static_cast<ReadCtx*>(opaque);
    return (*ctx->read)(offset, data, len);
}

// Contenu d'un fichier du zip, écrit à mesure de sa décompression.
struct ExtractCtx {
    TreeWriter* writer = nullptr;
    TreeHasher* hasher = nullptr;
    uint64_t written = 0;
    uint64_t expected = 0;
    bool failed = false;
    const Progress* progress = nullptr;
    uint64_t* done = nullptr;
    uint64_t total = 0;
};

size_t extractCallback(void* opaque, mz_uint64 offset, const void* data, size_t len) {
    auto* c = static_cast<ExtractCtx*>(opaque);
    if (c->failed || offset != c->written || c->written + len > c->expected || !c->writer->write(data, len)) {
        c->failed = true;
        return 0;
    }
    c->hasher->addData(data, len);
    c->written += len;
    *c->done += len;
    if (*c->progress) (*c->progress)(*c->done, c->total);
    return len;
}

std::string zipError(mz_zip_archive& z) { return mz_zip_get_error_string(mz_zip_get_last_error(&z)); }

}  // namespace

bool zipTree(TreeReader& reader, std::vector<Entry> entries, const WriteAt& write, uint64_t& zipSize,
             Sha256::Digest& digest, std::string& err, const Progress& progress, int level) {
    sortEntries(entries);
    const uint64_t total = totalBytes(entries);
    bool huge = false;
    for (const auto& e : entries) huge = huge || e.size >= 0xFFFFFFFFull;

    WriteCtx wctx{&write};
    mz_zip_archive z{};
    z.m_pWrite = writeCallback;
    z.m_pIO_opaque = &wctx;
    if (!mz_zip_writer_init_v2(&z, 0, huge ? MZ_ZIP_FLAG_WRITE_ZIP64 : 0)) {
        err = trf("Unable to create the zip file: {0}", zipError(z));
        return false;
    }
    TreeHasher hasher;
    uint64_t done = 0;
    bool ok = true;
    const mz_uint flags = static_cast<mz_uint>(std::clamp(level, 0, 9));
    for (const auto& e : entries) {
        if (!isSafeRelativePath(e.path)) {
            err = trf("Unsafe file name refused: {0}", e.path);
            ok = false;
            break;
        }
        if (e.isDir) {
            hasher.addDir(e.path);
            const std::string name = e.path + "/";
            if (!mz_zip_writer_add_mem(&z, name.c_str(), nullptr, 0, MZ_NO_COMPRESSION)) {
                err = trf("Unable to create the zip file: {0}", zipError(z));
                ok = false;
                break;
            }
            continue;
        }
        if (!reader.openFile(e.path)) {
            err = trf("Unable to read: {0}", e.path);
            ok = false;
            break;
        }
        hasher.beginFile(e.path, e.size);
        FileFeed feed;
        feed.reader = &reader;
        feed.hasher = &hasher;
        feed.expected = e.size;
        feed.progress = &progress;
        feed.done = &done;
        feed.total = total;
        const mz_bool added = mz_zip_writer_add_read_buf_callback(&z, e.path.c_str(), feedCallback, &feed, e.size,
                                                                  nullptr, nullptr, 0, flags, nullptr, 0, nullptr, 0);
        reader.closeFile();
        if (!added || feed.failed || feed.offset != e.size) {
            err = feed.failed || feed.offset != e.size ? trf("Unreadable file, or modified while reading: {0}", e.path)
                                                       : trf("Unable to create the zip file: {0}", zipError(z));
            ok = false;
            break;
        }
    }
    if (ok && !mz_zip_writer_finalize_archive(&z)) {
        err = trf("Unable to create the zip file: {0}", zipError(z));
        ok = false;
    }
    zipSize = z.m_archive_size;
    mz_zip_writer_end(&z);
    if (ok) digest = hasher.finish();
    return ok;
}

bool unzipTree(const ReadAt& read, uint64_t zipSize, TreeWriter& writer, Sha256::Digest& digest, std::string& err,
               const Progress& progress, const Limits& limits) {
    ReadCtx rctx{&read};
    mz_zip_archive z{};
    z.m_pRead = readCallback;
    z.m_pIO_opaque = &rctx;
    if (!mz_zip_reader_init(&z, zipSize, 0)) {
        err = trf("Invalid zip file: {0}", zipError(z));
        return false;
    }
    struct Item {
        Entry entry;
        mz_uint index = 0;
        bool implicit = false;  // dossier parent absent du zip
    };
    std::vector<Item> items;
    std::set<std::string> seen;
    uint64_t total = 0;
    bool ok = true;
    auto refuse = [&](const std::string& why) {
        err = why;
        ok = false;
    };
    const mz_uint count = mz_zip_reader_get_num_files(&z);
    if (count > limits.maxEntries) refuse(tr("Too many files in the zip"));
    for (mz_uint i = 0; ok && i < count; ++i) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&z, i, &st)) {
            refuse(trf("Invalid zip file: {0}", zipError(z)));
            break;
        }
        std::string name = st.m_filename;
        const bool isDir = st.m_is_directory || (!name.empty() && name.back() == '/');
        while (!name.empty() && name.back() == '/') name.pop_back();
        if (!isSafeRelativePath(name)) {
            refuse(trf("Unsafe file name refused: {0}", name));
            break;
        }
        if (st.m_is_encrypted || !st.m_is_supported) {
            refuse(trf("Unsupported file in the zip: {0}", name));
            break;
        }
        if (!seen.insert(name).second) {
            refuse(trf("File present twice in the zip: {0}", name));
            break;
        }
        total += isDir ? 0 : st.m_uncomp_size;
        if (total > limits.maxBytes) {
            refuse(tr("Zip content too large"));
            break;
        }
        Item item;
        item.entry.path = name;
        item.entry.isDir = isDir;
        item.entry.size = isDir ? 0 : st.m_uncomp_size;
        item.index = i;
        items.push_back(std::move(item));
    }
    // Dossiers parents absents (zip fait à la main) : créés quand même.
    if (ok) {
        std::vector<Item> parents;
        for (const auto& it : items) {
            const std::string& p = it.entry.path;
            for (size_t slash = p.find('/'); slash != std::string::npos; slash = p.find('/', slash + 1)) {
                const std::string dir = p.substr(0, slash);
                if (seen.insert(dir).second) {
                    Item parent;
                    parent.entry.path = dir;
                    parent.entry.isDir = true;
                    parent.implicit = true;
                    parents.push_back(std::move(parent));
                }
            }
        }
        for (auto& p : parents) items.push_back(std::move(p));
        // Même ordre que l'empreinte : dossier avant son contenu.
        std::sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.entry.path < b.entry.path; });
    }
    // Un fichier et un dossier du même nom : refusé.
    if (ok) {
        std::set<std::string> files;
        for (const auto& it : items) {
            if (!it.entry.isDir) files.insert(it.entry.path);
        }
        for (const auto& it : items) {
            const std::string& p = it.entry.path;
            for (size_t slash = p.find('/'); ok && slash != std::string::npos; slash = p.find('/', slash + 1)) {
                if (files.count(p.substr(0, slash))) refuse(tr("Invalid zip file"));
            }
        }
    }

    TreeHasher hasher;
    uint64_t done = 0;
    for (size_t k = 0; ok && k < items.size(); ++k) {
        const Item& it = items[k];
        if (it.entry.isDir) {
            hasher.addDir(it.entry.path);
            if (!writer.makeDir(it.entry.path)) refuse(trf("Unable to create the folder: {0}", it.entry.path));
            continue;
        }
        hasher.beginFile(it.entry.path, it.entry.size);
        if (!writer.beginFile(it.entry.path, it.entry.size)) {
            refuse(trf("Unable to write: {0}", it.entry.path));
            break;
        }
        ExtractCtx ctx;
        ctx.writer = &writer;
        ctx.hasher = &hasher;
        ctx.expected = it.entry.size;
        ctx.progress = &progress;
        ctx.done = &done;
        ctx.total = total;
        // miniz vérifie aussi la taille et le CRC du fichier décompressé.
        const mz_bool extracted = mz_zip_reader_extract_to_callback(&z, it.index, extractCallback, &ctx, 0);
        if (!extracted || ctx.failed || ctx.written != it.entry.size) {
            refuse(ctx.failed ? trf("Unable to write: {0}", it.entry.path)
                              : trf("Damaged file in the zip: {0}", it.entry.path));
            break;
        }
        if (!writer.endFile()) refuse(trf("Unable to write: {0}", it.entry.path));
    }
    mz_zip_reader_end(&z);
    if (ok && !writer.finish()) refuse(tr("Unable to finish writing the save data"));
    if (ok) digest = hasher.finish();
    return ok;
}

}  // namespace sb::zip
