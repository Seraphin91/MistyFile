#include "protocol.hpp"

#include <algorithm>
#include <cstring>

#include "i18n.hpp"

namespace sb::proto {
namespace {

constexpr uint8_t kTagEnd = 0;
constexpr uint8_t kTagDir = 1;
constexpr uint8_t kTagFile = 2;
constexpr uint32_t kMaxEntries = 100000;
constexpr uint32_t kMaxRows = 100000;
constexpr uint16_t kMaxArgs = 64;
constexpr uint64_t kMaxFileSize = 4ull * 1024 * 1024 * 1024;
constexpr size_t kMaxPath = 1024;
constexpr size_t kMaxString = 8192;
const char* const kLost = N_("Connection lost");

bool fail(std::string& err, bool* inSync, const char* message) {
    err = message;
    if (inSync) *inSync = false;
    return false;
}

}  // namespace

Response Response::success(std::string message) {
    Response r;
    r.message = std::move(message);
    return r;
}

Response Response::failure(std::string message, Status status) {
    Response r;
    r.status = status;
    r.message = std::move(message);
    return r;
}

const char* opName(Op op) {
    switch (op) {
        case Op::Ping: return "Ping";
        case Op::ListProfiles: return "ListProfiles";
        case Op::ListTitles: return "ListTitles";
        case Op::ListDir: return "ListDir";
        case Op::Describe: return "Describe";
        case Op::Read: return "Read";
        case Op::Write: return "Write";
        case Op::Bye: return "Bye";
        case Op::ListApps: return "ListApps";
        case Op::GetIcon: return "GetIcon";
        case Op::CtlState: return "CtlState";
        case Op::CtlSync: return "CtlSync";
        case Op::CtlSyncAll: return "CtlSyncAll";
        case Op::CtlCheck: return "CtlCheck";
        case Op::CtlCheckAll: return "CtlCheckAll";
        case Op::CtlAddGame: return "CtlAddGame";
        case Op::CtlUpdateGame: return "CtlUpdateGame";
        case Op::CtlRemoveGame: return "CtlRemoveGame";
        case Op::CtlListPcDir: return "CtlListPcDir";
        case Op::CtlGetIcon: return "CtlGetIcon";
        case Op::CtlSetIcon: return "CtlSetIcon";
        case Op::CtlSetSettings: return "CtlSetSettings";
    }
    return "?";
}

bool isKnownOp(uint8_t op) {
    return (op >= static_cast<uint8_t>(Op::Ping) && op <= static_cast<uint8_t>(Op::GetIcon)) ||
           (op >= static_cast<uint8_t>(Op::CtlState) && op <= static_cast<uint8_t>(Op::CtlSetSettings));
}

// ---------------------------------------------------------------- Présentation

bool sendHello(Stream& s, const std::string& name) {
    return writeU32(s, kMagic) && writeU32(s, kVersion) && writeString(s, name.substr(0, 128)) && s.flush();
}

bool recvHello(Stream& s, std::string& peerName, std::string& err) {
    uint32_t magic = 0;
    uint32_t version = 0;
    if (!readU32(s, magic) || !readU32(s, version)) {
        err = tr(kLost);
        return false;
    }
    if (magic != kMagic) {
        err = tr("The other device is not running MistyFile");
        return false;
    }
    if (version != kVersion) {
        err = trf("Incompatible versions ({0} vs {1}): update both apps", version, kVersion);
        return false;
    }
    if (!readString(s, peerName, 128)) {
        err = tr(kLost);
        return false;
    }
    return true;
}

// ---------------------------------------------------------------- Requêtes / réponses

bool sendRequest(Stream& s, const Request& r) {
    if (r.args.size() > kMaxArgs) return false;
    if (!writeU8(s, static_cast<uint8_t>(r.op)) || !writeU16(s, static_cast<uint16_t>(r.args.size()))) return false;
    for (const auto& a : r.args) {
        if (!writeString(s, a)) return false;
    }
    return s.flush();
}

bool recvRequest(Stream& s, Request& r) {
    uint8_t op = 0;
    uint16_t argc = 0;
    if (!readU8(s, op) || !readU16(s, argc)) return false;
    if (!isKnownOp(op) || argc > kMaxArgs) return false;
    r.op = static_cast<Op>(op);
    r.args.assign(argc, std::string());
    for (auto& a : r.args) {
        if (!readString(s, a, kMaxString)) return false;
    }
    return true;
}

bool sendResponse(Stream& s, const Response& r) {
    if (r.rows.size() > kMaxRows) return false;
    if (!writeU8(s, static_cast<uint8_t>(r.status)) || !writeString(s, r.message.substr(0, kMaxString)) ||
        !writeU32(s, static_cast<uint32_t>(r.rows.size()))) {
        return false;
    }
    for (const auto& row : r.rows) {
        if (row.size() > kMaxArgs || !writeU16(s, static_cast<uint16_t>(row.size()))) return false;
        for (const auto& field : row) {
            if (!writeString(s, field)) return false;
        }
    }
    return s.flush();
}

bool recvResponse(Stream& s, Response& r) {
    uint8_t status = 0;
    uint32_t count = 0;
    if (!readU8(s, status) || status > static_cast<uint8_t>(Status::Busy)) return false;
    r.status = static_cast<Status>(status);
    if (!readString(s, r.message, kMaxString) || !readU32(s, count) || count > kMaxRows) return false;
    r.rows.assign(count, Row());
    for (auto& row : r.rows) {
        uint16_t n = 0;
        if (!readU16(s, n) || n > kMaxArgs) return false;
        row.assign(n, std::string());
        for (auto& field : row) {
            if (!readString(s, field, kMaxString)) return false;
        }
    }
    return true;
}

bool sendBlob(Stream& s, const std::string& data) {
    if (data.size() > kMaxBlob) return false;
    return writeU32(s, static_cast<uint32_t>(data.size())) && (data.empty() || s.writeAll(data.data(), data.size())) &&
           s.flush();
}

bool recvBlob(Stream& s, std::string& data, size_t maxLen) {
    uint32_t len = 0;
    if (!readU32(s, len) || len > maxLen) return false;
    data.assign(len, '\0');
    return len == 0 || s.readAll(&data[0], len);
}

bool call(Stream& s, Op op, const std::vector<std::string>& args, Response& out) {
    Request req;
    req.op = op;
    req.args = args;
    return sendRequest(s, req) && recvResponse(s, out);
}

// ---------------------------------------------------------------- Arborescences

bool sendTree(Stream& s, TreeReader& reader, std::vector<Entry> entries, Sha256::Digest& out, std::string& err,
              const Progress& progress, bool* inSync) {
    if (inSync) *inSync = true;
    sortEntries(entries);
    const uint64_t total = totalBytes(entries);
    if (!writeU32(s, static_cast<uint32_t>(entries.size())) || !writeU64(s, total)) {
        return fail(err, inSync, tr(kLost));
    }

    TreeHasher hasher;
    std::vector<uint8_t> buffer(kChunkSize);
    uint64_t done = 0;
    std::string localErr;

    for (const auto& e : entries) {
        if (e.isDir) {
            hasher.addDir(e.path);
            if (!writeU8(s, kTagDir) || !writeString(s, e.path)) return fail(err, inSync, tr(kLost));
            continue;
        }
        hasher.beginFile(e.path, e.size);
        if (!writeU8(s, kTagFile) || !writeString(s, e.path) || !writeU64(s, e.size)) {
            return fail(err, inSync, tr(kLost));
        }
        uint64_t sent = 0;
        bool streamOk = true;
        const bool readOk = readFileChunks(reader, e, buffer, localErr, [&](const uint8_t* data, size_t n) {
            hasher.addData(data, n);
            if (!s.writeAll(data, n)) {
                streamOk = false;
                return false;
            }
            sent += n;
            done += n;
            if (progress) progress(done, total);
            return true;
        });
        if (!streamOk) return fail(err, inSync, tr(kLost));
        if (!readOk) {
            // Fichier illisible : on complète avec des zéros pour garder le flux
            // synchronisé, puis on termine en signalant l'erreur.
            std::fill(buffer.begin(), buffer.end(), 0);
            while (sent < e.size) {
                const size_t n = static_cast<size_t>(std::min<uint64_t>(buffer.size(), e.size - sent));
                if (!s.writeAll(buffer.data(), n)) return fail(err, inSync, tr(kLost));
                sent += n;
            }
            break;
        }
    }

    out = hasher.finish();
    const bool senderOk = localErr.empty();
    if (!writeU8(s, kTagEnd) || !writeU8(s, senderOk ? 1 : 0) || !writeString(s, localErr) ||
        !s.writeAll(out.data(), out.size()) || !s.flush()) {
        return fail(err, inSync, tr(kLost));
    }
    if (!senderOk) {
        err = localErr;
        return false;
    }
    if (progress) progress(total, total);
    return true;
}

bool recvTree(Stream& s, TreeWriter& writer, Sha256::Digest& out, std::string& err, const Progress& progress,
              bool* inSync) {
    if (inSync) *inSync = true;
    uint32_t count = 0;
    uint64_t total = 0;
    if (!readU32(s, count) || !readU64(s, total)) return fail(err, inSync, tr(kLost));
    if (count > kMaxEntries) return fail(err, inSync, tr("Too many files announced"));

    TreeHasher hasher;
    std::vector<uint8_t> buffer(kChunkSize);
    uint64_t done = 0;
    uint32_t seen = 0;
    std::string previous;
    std::string localErr;  // erreur de notre côté : on continue de lire pour rester synchronisé
    auto localFail = [&](const std::string& message) {
        if (localErr.empty()) localErr = message;
    };

    while (true) {
        uint8_t tag = 0;
        if (!readU8(s, tag)) return fail(err, inSync, tr(kLost));
        if (tag == kTagEnd) break;
        if (tag != kTagDir && tag != kTagFile) return fail(err, inSync, tr("Invalid data received"));
        if (++seen > count) return fail(err, inSync, tr("More files than expected"));

        std::string path;
        if (!readString(s, path, kMaxPath)) return fail(err, inSync, tr(kLost));
        bool usable = localErr.empty();
        if (!isSafeRelativePath(path)) {
            localFail(trf("Path refused: {0}", path));
            usable = false;
        } else if (!previous.empty() && !(previous < path)) {
            // L'ordre trié garantit la même empreinte des deux côtés.
            localFail(tr("Invalid file order"));
            usable = false;
        }
        previous = path;

        if (tag == kTagDir) {
            hasher.addDir(path);
            if (usable && !writer.makeDir(path)) localFail(trf("Unable to create the folder: {0}", path));
            continue;
        }

        uint64_t size = 0;
        if (!readU64(s, size)) return fail(err, inSync, tr(kLost));
        if (size > kMaxFileSize) return fail(err, inSync, tr("File too large"));
        hasher.beginFile(path, size);

        bool opened = false;
        if (usable) {
            opened = writer.beginFile(path, size);
            if (!opened) localFail(trf("Unable to create the file: {0}", path));
        }
        bool writing = opened;
        uint64_t remaining = size;
        while (remaining > 0) {
            const size_t n = static_cast<size_t>(std::min<uint64_t>(buffer.size(), remaining));
            if (!s.readAll(buffer.data(), n)) {
                if (opened) writer.endFile();
                return fail(err, inSync, tr(kLost));
            }
            hasher.addData(buffer.data(), n);
            if (writing && !writer.write(buffer.data(), n)) {
                localFail(trf("Unable to write: {0}", path));
                writing = false;
            }
            remaining -= n;
            done += n;
            if (progress) progress(done, total);
        }
        if (opened && !writer.endFile()) localFail(trf("Unable to write: {0}", path));
    }

    uint8_t senderOk = 0;
    std::string senderErr;
    Sha256::Digest announced{};
    if (!readU8(s, senderOk) || !readString(s, senderErr, kMaxString) ||
        !s.readAll(announced.data(), announced.size())) {
        return fail(err, inSync, tr(kLost));
    }
    out = hasher.finish();
    if (!senderOk) {
        err = trf("Error on the sending device: {0}", senderErr);
        return false;
    }
    if (!localErr.empty()) {
        err = localErr;
        return false;
    }
    if (out != announced) {
        err = tr("Checksum mismatch: the data was corrupted during the transfer");
        return false;
    }
    if (!writer.finish()) {
        err = tr("Unable to finish writing");
        return false;
    }
    if (progress) progress(total, total);
    return true;
}

}  // namespace sb::proto
