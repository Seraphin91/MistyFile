#include "game_icon.hpp"

#include <algorithm>
#include <cctype>

namespace sb::gameicon {

namespace {

std::string lowerAlnum(const std::string& text) {
    std::string out;
    for (unsigned char c : text) {
        if (std::isalnum(c)) out += static_cast<char>(std::tolower(c));
    }
    return out;
}

bool endsWithNro(const std::string& name) {
    return name.size() > 4 && lowerAlnum(name.substr(name.size() - 4)) == "nro" && name[name.size() - 4] == '.';
}

bool stopped(const Finder& f) { return f.stopped && f.stopped(); }

bool read(const Finder& f, const std::string& kind, const std::string& arg, std::string& jpeg) {
    std::string data;
    if (stopped(f) || !f.readIcon(kind, arg, data) || data.empty()) return false;
    jpeg = std::move(data);
    return true;
}

}  // namespace

bool namesMatch(const std::string& a, const std::string& b) {
    const std::string x = lowerAlnum(a);
    const std::string y = lowerAlnum(b);
    if (x.empty() || y.empty()) return false;
    if (x == y) return true;
    if (x.size() >= 4 && y.find(x) != std::string::npos) return true;
    return y.size() >= 4 && x.find(y) != std::string::npos;
}

std::string switchFolderOf(const std::string& sdPath) {
    const std::string prefix = "sdmc:/switch/";
    if (sdPath.compare(0, prefix.size(), prefix) != 0) return "";
    const std::string rest = sdPath.substr(prefix.size());
    const size_t slash = rest.find('/');
    return slash == std::string::npos ? rest : rest.substr(0, slash);
}

bool findAuto(const agent::Location& loc, const std::string& name, const Finder& f, std::string& jpeg) {
    if (!loc.titleId.empty()) return read(f, "title", loc.titleId, jpeg);  // Switch, 3DS
    if (loc.kind == agent::Location::Kind::Nds) return read(f, "nds", loc.path, jpeg);
    // 1. Homebrew installé sur l'écran d'accueil (forwarder) avec le même nom.
    std::vector<proto::Row> apps;
    if (!stopped(f) && f.listApps(apps)) {
        for (const auto& row : apps) {
            if (row.size() >= 2 && namesMatch(row[1], name) && read(f, "title", row[0], jpeg)) return true;
        }
    }
    // 2. Fichier .nro rangé avec la save : sdmc:/switch/<jeu>/...
    const std::string folder = switchFolderOf(loc.path);
    if (folder.empty() || stopped(f)) return false;
    const std::string dir = "sdmc:/switch/" + folder;
    std::vector<proto::Row> list;
    if (f.listDir(dir, list)) {
        std::vector<std::string> nros;
        for (const auto& row : list) {
            if (row.size() >= 2 && row[1] == "f" && endsWithNro(row[0])) nros.push_back(row[0]);
        }
        std::stable_sort(nros.begin(), nros.end(), [&](const std::string& a, const std::string& b) {
            return namesMatch(a.substr(0, a.size() - 4), folder) && !namesMatch(b.substr(0, b.size() - 4), folder);
        });
        for (const auto& nro : nros) {
            if (read(f, "nro", dir + "/" + nro, jpeg)) return true;
        }
    }
    return read(f, "nro", "sdmc:/switch/" + folder + ".nro", jpeg);
}

bool findSource(const std::string& source, const Finder& f, std::string& jpeg) {
    if (source.rfind("title:", 0) == 0) return read(f, "title", source.substr(6), jpeg);
    if (source.rfind("nro:", 0) == 0) return read(f, "nro", source.substr(4), jpeg);
    return false;
}

}  // namespace sb::gameicon
