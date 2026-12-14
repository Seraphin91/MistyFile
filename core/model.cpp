#include "model.hpp"

#include <algorithm>
#include <climits>
#include <cstdio>
#include <cstdlib>

#include "i18n.hpp"

namespace sb::model {
namespace {

std::string b(bool v) { return v ? "1" : "0"; }
bool isTrue(const std::string& s) { return s == "1"; }
uint64_t u64(const std::string& s) { return std::strtoull(s.c_str(), nullptr, 10); }
// Borné aux int : un nombre trop grand ne donne pas n'importe quoi (comme avec atoi).
int i32(const std::string& s) {
    const long long v = std::strtoll(s.c_str(), nullptr, 10);
    return static_cast<int>(std::clamp<long long>(v, INT_MIN, INT_MAX));
}

constexpr size_t kGameFields = 30;
constexpr size_t kStatusFields = 11;
constexpr size_t kSettingsFields = 5;

}  // namespace

std::string modeName(SyncMode mode) {
    switch (mode) {
        case SyncMode::Smart: return "smart";
        case SyncMode::Push: return "push";
        case SyncMode::Pull: return "pull";
    }
    return "smart";
}

bool parseMode(const std::string& text, SyncMode& mode) {
    if (text == "smart") mode = SyncMode::Smart;
    else if (text == "push") mode = SyncMode::Push;
    else if (text == "pull") mode = SyncMode::Pull;
    else return false;
    return true;
}

proto::Row toRow(const GameInfo& g) {
    proto::Row row = {
            g.id,
            g.name,
            b(g.official),
            g.sdPath,
            g.titleId,
            g.userId,
            g.titleName,
            g.userName,
            g.pcDir,
            std::to_string(static_cast<int>(g.verdict)),
            g.errorText,
            std::to_string(g.pending),
            g.lastMessage,
            b(g.lastOk),
            b(g.swKnown),
            b(g.swExists),
            std::to_string(g.swFiles),
            std::to_string(g.swBytes),
            g.swHash,
            b(g.pcKnown),
            b(g.pcExists),
            std::to_string(g.pcFiles),
            std::to_string(g.pcBytes),
            g.pcHash,
            g.lastHash,
            g.lastSync,
            std::to_string(g.iconVersion),
            g.iconSource,
            g.lastFrom,
            "",
            std::to_string(g.backupsKeep)};
    if (g.platform != Platform::Switch) row.push_back(platformKey(g.platform));  // Switch : ligne des versions 1.0
    if (g.card) row.push_back("card");
    return row;
}

bool fromRow(const proto::Row& r, GameInfo& g) {
    if (r.size() < kGameFields) return false;
    g = GameInfo();
    g.id = r[0];
    g.name = r[1];
    g.official = isTrue(r[2]);
    g.sdPath = r[3];
    g.titleId = r[4];
    g.userId = r[5];
    g.titleName = r[6];
    g.userName = r[7];
    g.pcDir = r[8];
    const int v = i32(r[9]);
    g.verdict = v >= 0 && v <= static_cast<int>(Verdict::Error) ? static_cast<Verdict>(v) : Verdict::Unknown;
    g.errorText = r[10];
    g.pending = i32(r[11]);
    g.lastMessage = r[12];
    g.lastOk = isTrue(r[13]);
    g.swKnown = isTrue(r[14]);
    g.swExists = isTrue(r[15]);
    g.swFiles = u64(r[16]);
    g.swBytes = u64(r[17]);
    g.swHash = r[18];
    g.pcKnown = isTrue(r[19]);
    g.pcExists = isTrue(r[20]);
    g.pcFiles = u64(r[21]);
    g.pcBytes = u64(r[22]);
    g.pcHash = r[23];
    g.lastHash = r[24];
    g.lastSync = r[25];
    g.iconVersion = static_cast<uint32_t>(u64(r[26]));
    g.iconSource = r[27];
    g.lastFrom = r[28];
    // Absent avant la 0.5.1 (et dans les états gardés hors ligne) : réglage général.
    if (r.size() > 30 && !r[30].empty()) g.backupsKeep = std::clamp(i32(r[30]), -1, 100);
    if (r.size() > 31 && !platformFromKey(r[31], g.platform)) return false;
    g.card = g.platform == Platform::Ctr && r.size() > 32 && r[32] == "card";
    return true;
}

void setLocation(GameInfo& g, const agent::Location& loc) {
    g.platform = loc.platform();
    g.official = loc.kind == agent::Location::Kind::Official;
    g.sdPath = loc.path;
    g.titleId = loc.titleId;
    g.userId = loc.userId;
    g.card = loc.card;
}

proto::Row toRow(const Status& s) {
    return {b(s.switchConnected), s.switchName, s.switchIp, b(s.busy), s.activity, std::to_string(s.done),
            std::to_string(s.total), std::to_string(s.queued), s.pcName, s.pcIps, std::to_string(s.revision)};
}

bool fromRow(const proto::Row& r, Status& s) {
    if (r.size() < kStatusFields) return false;
    s = Status();
    s.switchConnected = isTrue(r[0]);
    s.switchName = r[1];
    s.switchIp = r[2];
    s.busy = isTrue(r[3]);
    s.activity = r[4];
    s.done = u64(r[5]);
    s.total = u64(r[6]);
    s.queued = static_cast<uint32_t>(u64(r[7]));
    s.pcName = r[8];
    s.pcIps = r[9];
    s.revision = u64(r[10]);
    return true;
}

proto::Row toRow(const Settings& s) {
    char scale[16];
    std::snprintf(scale, sizeof(scale), "%.2f", s.textScale);
    return {s.pcName, std::to_string(s.backupsToKeep), b(s.confirmOverwrite), b(s.autoCheck), scale, s.language};
}

bool fromRow(const proto::Row& r, Settings& s) {
    if (r.size() < kSettingsFields) return false;
    s = Settings();
    s.pcName = r[0];
    s.backupsToKeep = i32(r[1]);
    s.confirmOverwrite = isTrue(r[2]);
    s.autoCheck = isTrue(r[3]);
    s.textScale = static_cast<float>(std::atof(r[4].c_str()));
    if (s.textScale < 0.5f) s.textScale = 1.0f;
    if (r.size() > 5 && !r[5].empty()) s.language = r[5];  // absent avant la 0.5
    return true;
}

std::vector<std::string> toArgs(const NewGame& g) {
    std::vector<std::string> a = {b(g.official), g.name,      g.sdPath,   g.titleId,
                                  g.userId,      g.titleName, g.userName, g.pcDir};
    if (g.platform != Platform::Switch) a.push_back(platformKey(g.platform));
    if (g.card) a.push_back("card");
    return a;
}

void setLocation(NewGame& g, const agent::Location& loc) {
    g.platform = loc.platform();
    g.official = loc.kind == agent::Location::Kind::Official;
    g.sdPath = loc.path;
    g.titleId = loc.titleId;
    g.userId = loc.userId;
    g.card = loc.card;
}

bool locationOf(const NewGame& g, agent::Location& loc, std::string& err) {
    // Espaces autour d'un chemin tapé à la main.
    const size_t first = g.sdPath.find_first_not_of(" \t\r\n");
    const std::string path =
        first == std::string::npos ? "" : g.sdPath.substr(first, g.sdPath.find_last_not_of(" \t\r\n") - first + 1);
    switch (g.platform) {
        case Platform::Ctr:
            if (agent::Location::fromArgs({"3ds", g.titleId}, loc, err)) {
                loc.card = g.card;
                return true;
            }
            err = tr("Choose the game on the Switch.");
            return false;
        case Platform::Nds: return agent::Location::fromArgs({"nds", path}, loc, err);
        case Platform::Switch: break;
    }
    if (!g.official) return agent::Location::fromArgs({"sd", path}, loc, err);
    if (agent::Location::fromArgs({"official", g.titleId, g.userId}, loc, err)) return true;
    err = tr("Choose the game and user on the Switch.");
    return false;
}

bool fromArgs(const std::vector<std::string>& a, NewGame& g) {
    if (a.size() < 8) return false;
    g = NewGame();
    g.official = isTrue(a[0]);
    g.name = a[1];
    g.sdPath = a[2];
    g.titleId = a[3];
    g.userId = a[4];
    g.titleName = a[5];
    g.userName = a[6];
    g.pcDir = a[7];
    if (a.size() > 8 && !platformFromKey(a[8], g.platform)) return false;
    g.card = g.platform == Platform::Ctr && a.size() > 9 && a[9] == "card";
    return true;
}

}  // namespace sb::model
