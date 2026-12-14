#include "agent.hpp"

#include <cctype>
#include <cstdlib>

#include "i18n.hpp"

namespace sb::agent {
namespace {

using proto::Op;
using proto::Response;
using proto::Status;

const char* const kSdPrefix = "sdmc:/";

std::string lower(std::string text) {
    for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

std::vector<std::string> splitPath(const std::string& rest) {
    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= rest.size()) {
        const size_t slash = rest.find('/', start);
        const std::string part = rest.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
        if (!part.empty()) parts.push_back(part);
        if (slash == std::string::npos) break;
        start = slash + 1;
    }
    return parts;
}

Progress progressFor(const Hooks& hooks, const std::string& label) {
    return hooks.progress ? hooks.progress(label) : Progress();
}

void logLine(const Hooks& hooks, const std::string& text) {
    if (hooks.log) hooks.log(text);
}

bool parseLocation(const proto::Request& req, const Backend& backend, Location& loc, std::string& err) {
    if (!Location::fromArgs(req.args, loc, err)) return false;
    if (loc.console() == backend.console()) return true;
    err = tr("This game belongs to another console");
    return false;
}

bool endsWith(const std::string& text, const std::string& suffix) {
    return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool checkIconArgs(const std::vector<std::string>& args, Console console, std::string& err) {
    if (args.size() == 2 && args[0] == "title" && isHex(args[1], 16)) return true;
    if (args.size() == 2 && args[0] == "nro") {
        const std::string path = normalizeSdPath(args[1]);
        if (!checkSdPath(path, false, err)) return false;
        if (!endsWith(lower(path), ".nro")) {
            err = tr("This is not a .nro file");
            return false;
        }
        return true;
    }
    // Jeu DS : image de la ROM qui porte le même nom que cette save.
    if (args.size() == 2 && args[0] == "nds" && console == Console::N3ds) return checkNdsPath(normalizeSdPath(args[1]), err);
    err = tr("Invalid icon request");
    return false;
}

}  // namespace

// ---------------------------------------------------------------- Location

bool Location::complete() const {
    switch (kind) {
        case Kind::Official: return !titleId.empty() && !userId.empty();
        case Kind::Ctr: return !titleId.empty();
        case Kind::Sd:
        case Kind::Nds: break;
    }
    return !path.empty();
}

std::vector<std::string> Location::toArgs() const {
    switch (kind) {
        case Kind::Official: return {"official", titleId, userId};
        case Kind::Ctr: return card ? std::vector<std::string>{"3ds", titleId, "card"} : std::vector<std::string>{"3ds", titleId};
        case Kind::Nds: return {"nds", path};
        case Kind::Sd: break;
    }
    return {"sd", path};
}

bool Location::fromArgs(const std::vector<std::string>& args, Location& out, std::string& err) {
    if (args.size() == 2 && args[0] == "sd") {
        out = Location();
        out.kind = Kind::Sd;
        out.path = normalizeSdPath(args[1]);
        return checkSdPath(out.path, true, err);
    }
    if (args.size() == 3 && args[0] == "official") {
        out = Location();
        out.kind = Kind::Official;
        out.titleId = args[1];
        out.userId = args[2];
        if (!isHex(out.titleId, 16) || !isHex(out.userId, 32)) {
            err = tr("Invalid game or user ID");
            return false;
        }
        return true;
    }
    if ((args.size() == 2 || (args.size() == 3 && args[2] == "card")) && args[0] == "3ds") {
        out = Location();
        out.kind = Kind::Ctr;
        out.titleId = args[1];
        out.card = args.size() == 3;
        if (isHex(out.titleId, 16)) return true;
        err = tr("Invalid game ID");
        return false;
    }
    if (args.size() == 2 && args[0] == "nds") {
        out = Location();
        out.kind = Kind::Nds;
        out.path = normalizeSdPath(args[1]);
        return checkNdsPath(out.path, err);
    }
    err = tr("Invalid save location");
    return false;
}

std::string Location::key() const {
    const std::string file = path.size() > 6 ? path.substr(6) : path;
    const std::string raw = kind == Kind::Official ? titleId + "_" + userId.substr(0, 8)
                            : kind == Kind::Ctr    ? "3ds_" + titleId + (card ? "_card" : "")
                            : kind == Kind::Nds    ? "nds_" + file
                                                   : "sd_" + file;
    std::string out;
    for (char c : raw) {
        const bool keep = std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.';
        out += keep ? c : '_';
    }
    if (out.size() > 100) out = out.substr(out.size() - 100);
    return out;
}

std::string Location::label() const {
    if (kind == Kind::Official) return trf("game {0} / user {1}", titleId, userId.substr(0, 8));
    if (kind == Kind::Ctr) return card ? trf("cartridge {0}", titleId) : trf("game {0}", titleId);
    return path;
}

std::string busyText(const Location& loc) {
    return loc.card ? tr("Insert this game's cartridge in the Switch, then try again.")
                    : tr("The game is running on the Switch: close it (HOME, then X).");
}

std::string normalizeSdPath(const std::string& path) {
    if (path.compare(0, 6, kSdPrefix) != 0) return path;
    std::string out = kSdPrefix;
    const auto parts = splitPath(path.substr(6));
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i) out += '/';
        out += parts[i];
    }
    return out;
}

bool checkSdPath(const std::string& path, bool asSave, std::string& err) {
    if (path.compare(0, 6, kSdPrefix) != 0) {
        err = tr("The path must start with sdmc:/");
        return false;
    }
    const auto parts = splitPath(path.substr(6));
    for (const auto& part : parts) {
        if (part == "." || part == "..") {
            err = trf("Path refused (..): {0}", path);
            return false;
        }
        for (char c : part) {
            if (c == '\\' || c == ':' || static_cast<unsigned char>(c) < 0x20) {
                err = trf("Forbidden character in the path: {0}", path);
                return false;
            }
        }
    }
    if (!asSave) return true;

    if (parts.size() < 2) {
        err = tr("Choose a more specific folder (at least sdmc:/folder/subfolder)");
        return false;
    }
    const std::string first = lower(parts[0]);
    static const char* const kSystem[] = {"atmosphere", "bootloader", "nintendo", "emummc", "sxos", "reinx"};
    for (const char* name : kSystem) {
        if (first == name) {
            err = trf("System folder not allowed: {0}", path);
            return false;
        }
    }
    if (first == "config" && lower(parts[1]) == "mistyfile") {
        err = trf("MistyFile's own folder is not allowed: {0}", path);
        return false;
    }
    return true;
}

bool isNdsSaveName(const std::string& name) {
    const std::string n = lower(name);
    if (endsWith(n, ".sav")) return n.size() > 4;
    return n.size() > 5 && n.back() >= '1' && n.back() <= '9' && endsWith(n.substr(0, n.size() - 1), ".sav");
}

bool checkNdsPath(const std::string& path, std::string& err) {
    if (!checkSdPath(path, false, err)) return false;
    if (isNdsSaveName(path.substr(path.rfind('/') + 1))) return true;
    err = tr("Choose a DS save file (.sav)");
    return false;
}

bool checkSingleFileTree(const std::vector<Entry>& entries, std::string& err) {
    if (entries.size() == 1 && !entries[0].isDir && entries[0].path == kSingleFile &&
        entries[0].size > 0 && entries[0].size <= kMaxSingleFile) {
        return true;
    }
    err = tr("This is not the save data of a DS game");
    return false;
}

bool isHex(const std::string& text, size_t length) {
    if (text.size() != length) return false;
    for (char c : text) {
        if (!std::isxdigit(static_cast<unsigned char>(c))) return false;
    }
    return true;
}

// ---------------------------------------------------------------- SaveInfo

proto::Row infoToRow(const SaveInfo& info) {
    return {info.exists ? "1" : "0", info.hashHex, std::to_string(info.files), std::to_string(info.bytes),
            info.busy ? "1" : "0"};
}

bool infoFromRow(const proto::Row& row, SaveInfo& info) {
    if (row.size() < 5) return false;
    info = SaveInfo();
    info.exists = row[0] == "1";
    info.hashHex = row[1];
    info.files = std::strtoull(row[2].c_str(), nullptr, 10);
    info.bytes = std::strtoull(row[3].c_str(), nullptr, 10);
    info.busy = row[4] == "1";
    return true;
}

bool summarize(TreeReader& reader, const std::vector<Entry>& entries, SaveInfo& info, std::string& err) {
    Sha256::Digest digest{};
    if (!hashTree(reader, entries, digest, err)) return false;
    info.exists = !entries.empty();
    info.hashHex = Sha256::toHex(digest);
    info.files = 0;
    for (const auto& e : entries) {
        if (!e.isDir) ++info.files;
    }
    info.bytes = totalBytes(entries);
    return true;
}

bool isEmptyTreeDigest(const Sha256::Digest& digest) {
    Sha256 empty;
    return digest == empty.finish();
}

// ---------------------------------------------------------------- Requêtes

bool handleRequest(Stream& s, Backend& backend, const proto::Request& req, const Hooks& hooks) {
    auto reply = [&](const Response& r) { return proto::sendResponse(s, r); };
    std::string err;
    Location loc;

    switch (req.op) {
        case Op::Ping:
            return reply(Response::success());

        case Op::Bye:
            reply(Response::success());
            return false;

        case Op::ListProfiles:
            return reply(backend.listProfiles());

        case Op::ListTitles:
            if (req.args.size() != 1 || !isHex(req.args[0], 32)) return reply(Response::failure(tr("Invalid user")));
            return reply(backend.listTitles(req.args[0]));

        case Op::ListDir: {
            if (req.args.size() != 1) return reply(Response::failure(tr("Invalid request")));
            const std::string path = normalizeSdPath(req.args[0]);
            if (!checkSdPath(path, false, err)) return reply(Response::failure(err, Status::Refused));
            return reply(backend.listDir(path));
        }

        case Op::ListApps:
            return reply(backend.listApps());

        case Op::GetIcon: {
            if (!checkIconArgs(req.args, backend.console(), err)) return reply(Response::failure(err, Status::Refused));
            std::string jpeg;
            const std::string arg = req.args[0] == "title" ? req.args[1] : normalizeSdPath(req.args[1]);
            if (!backend.readIcon(req.args[0], arg, jpeg, err)) return reply(Response::failure(err));
            if (jpeg.size() > proto::kMaxBlob) return reply(Response::failure(tr("Image too large")));
            Response r = Response::success();
            r.rows.push_back({std::to_string(jpeg.size())});
            return reply(r) && proto::sendBlob(s, jpeg);
        }

        case Op::CtlState:
        case Op::CtlSync:
        case Op::CtlSyncAll:
        case Op::CtlCheck:
        case Op::CtlCheckAll:
        case Op::CtlAddGame:
        case Op::CtlUpdateGame:
        case Op::CtlRemoveGame:
        case Op::CtlListPcDir:
        case Op::CtlGetIcon:
        case Op::CtlSetIcon:
        case Op::CtlSetSettings:
            break;  // requêtes de la connexion "contrôle" : pas pour l'agent

        case Op::Describe: {
            if (!parseLocation(req, backend, loc, err)) return reply(Response::failure(err, Status::Refused));
            SaveInfo info;
            info.busy = backend.isBusy(loc);
            bool missing = false;
            auto handle = backend.openRead(loc, missing, err);
            if (handle) {
                if (!summarize(handle->reader(), handle->entries, info, err)) return reply(Response::failure(err));
            } else if (!missing) {
                if (info.busy) err = busyText(loc);
                return reply(Response::failure(err, info.busy ? Status::Busy : Status::Error));
            }
            Response r = Response::success();
            r.rows.push_back(infoToRow(info));
            return reply(r);
        }

        case Op::Read: {
            if (!parseLocation(req, backend, loc, err)) return reply(Response::failure(err, Status::Refused));
            bool missing = false;
            auto handle = backend.openRead(loc, missing, err);
            if (!handle) {
                if (missing) return reply(Response::failure(tr("No save data at this location on the Switch"), Status::Refused));
                return reply(Response::failure(err));
            }
            if (handle->entries.empty()) return reply(Response::failure(tr("The Switch's save data is empty"), Status::Refused));
            logLine(hooks, trf("Sending to the PC: {0}", loc.label()));
            Response r = Response::success();
            r.rows.push_back({std::to_string(handle->entries.size()), std::to_string(totalBytes(handle->entries))});
            if (!reply(r)) return false;
            Sha256::Digest digest{};
            bool inSync = true;
            const bool sent = proto::sendTree(s, handle->reader(), handle->entries, digest, err,
                                              progressFor(hooks, "Envoi"), &inSync);
            if (!inSync) {
                logLine(hooks, tr("Connection lost while sending"));
                return false;
            }
            logLine(hooks, "  " + (sent ? trf("Sent ({0})", humanSize(totalBytes(handle->entries))) : trf("Failed: {0}", err)));
            return true;
        }

        case Op::Write: {
            if (!parseLocation(req, backend, loc, err)) return reply(Response::failure(err, Status::Refused));
            if (backend.isBusy(loc)) {
                return reply(Response::failure(busyText(loc), Status::Busy));
            }
            auto handle = backend.openWrite(loc, err);
            if (!handle) return reply(Response::failure(err));
            if (!reply(Response::success("pret"))) return false;

            logLine(hooks, trf("Receiving from the PC: {0}", loc.label()));
            Sha256::Digest digest{};
            bool inSync = true;
            const bool received =
                proto::recvTree(s, handle->writer(), digest, err, progressFor(hooks, "Reception"), &inSync);
            if (!inSync) {
                logLine(hooks, tr("Connection lost while receiving: the save data was not changed"));
                return false;
            }
            if (!received) {
                logLine(hooks, "  " + trf("Failed: {0}", err));
                return reply(Response::failure(err));
            }
            if (isEmptyTreeDigest(digest)) {
                return reply(Response::failure(tr("Received save data is empty: refused"), Status::Refused));
            }
            std::string note;
            if (!handle->install(digest, progressFor(hooks, "Installation"), note, err)) {
                logLine(hooks, "  " + trf("Failed: {0}", err));
                return reply(Response::failure(err));
            }
            logLine(hooks, "  " + (note.empty() ? std::string(tr("Installed.")) : trf("Installed. {0}", note)));
            return reply(Response::success(note));
        }
    }
    return reply(Response::failure(tr("Unknown request")));
}

}  // namespace sb::agent
