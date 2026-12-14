#include "config.hpp"

#include <algorithm>
#include <ctime>
#include <fstream>
#include <random>
#include <sstream>

#include "fs_tree.hpp"
#include "i18n.hpp"

namespace sb::pc {
namespace {

std::string trim(const std::string& text) {
    const size_t a = text.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    const size_t b = text.find_last_not_of(" \t\r\n");
    return text.substr(a, b - a + 1);
}

// Une valeur tient sur une ligne.
std::string oneLine(std::string text) {
    std::replace(text.begin(), text.end(), '\n', ' ');
    std::replace(text.begin(), text.end(), '\r', ' ');
    return text;
}

void applyGameKey(GameConfig& g, const std::string& key, const std::string& value) {
    if (key == "id") g.id = value;
    else if (key == "name") g.name = value;
    else if (key == "kind") {
        using Kind = agent::Location::Kind;
        g.loc.kind = value == "official" ? Kind::Official : value == "3ds" ? Kind::Ctr : value == "nds" ? Kind::Nds : Kind::Sd;
    }
    else if (key == "switch_path") g.loc.path = value;
    else if (key == "title_id") g.loc.titleId = value;
    else if (key == "card") g.loc.card = value == "1";
    else if (key == "user_id") g.loc.userId = value;
    else if (key == "title_name") g.titleName = value;
    else if (key == "user_name") g.userName = value;
    else if (key == "pc_dir") g.pcDir = value;
    else if (key == "last_hash") g.lastHash = value;
    else if (key == "last_sync") g.lastSync = value;
    else if (key == "last_from") g.lastFrom = value;
    else if (key == "icon_source") g.iconSource = value;
    else if (key == "backups_keep") g.backupsKeep = std::clamp(std::atoi(value.c_str()), -1, kMaxBackups);
}

void applyAppKey(AppSettings& a, const std::string& key, const std::string& value) {
    if (key == "pc_name") a.pcName = value;
    else if (key == "backups_keep") a.backupsToKeep = std::clamp(std::atoi(value.c_str()), 0, kMaxBackups);
    else if (key == "confirm_overwrite") a.confirmOverwrite = value != "0";
    else if (key == "auto_check") a.autoCheck = value != "0";
    else if (key == "text_scale") a.textScale = std::clamp(static_cast<float>(std::atof(value.c_str())), 0.8f, 1.6f);
    else if (key == "language") a.language = i18n::normalize(value);
    else if (key == "home_mode") a.homeMode = value == "cloud" ? "cloud" : "local";
    else if (key == "home_console") a.homeConsole = consoleFromKey(value);
}

}  // namespace

bool GameConfig::switchConfigured() const { return loc.complete(); }

GameConfig* Config::find(const std::string& id) {
    for (auto& g : games) {
        if (g.id == id) return &g;
    }
    return nullptr;
}

bool Config::load(const fs::path& file, std::string& err) {
    std::error_code ec;
    if (!fs::exists(file, ec)) return true;  // première ouverture
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        err = "Lecture impossible : " + pathToUtf8(file);
        return false;
    }
    *this = Config();
    enum class Section { None, App, Game } section = Section::None;
    std::string line;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line == "[app]") {
            section = Section::App;
            continue;
        }
        if (line == "[game]") {
            section = Section::Game;
            games.emplace_back();
            continue;
        }
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trim(line.substr(0, eq));
        const std::string value = trim(line.substr(eq + 1));
        if (section == Section::App) applyAppKey(app, key, value);
        else if (section == Section::Game) applyGameKey(games.back(), key, value);
    }
    for (auto& g : games) {
        if (g.id.empty()) g.id = newGameId();
    }
    return true;
}

bool Config::save(const fs::path& file, std::string& err) const {
    std::ostringstream out;
    out << "; Configuration de MistyFile (modifiable aussi depuis l'app)\n\n";
    out << "[app]\n";
    out << "pc_name=" << oneLine(app.pcName) << "\n";
    out << "backups_keep=" << app.backupsToKeep << "\n";
    out << "confirm_overwrite=" << (app.confirmOverwrite ? 1 : 0) << "\n";
    out << "auto_check=" << (app.autoCheck ? 1 : 0) << "\n";
    out << "text_scale=" << app.textScale << "\n";
    out << "language=" << app.language << "\n";
    out << "home_mode=" << app.homeMode << "\n";
    out << "home_console=" << consoleKey(app.homeConsole) << "\n";
    for (const auto& g : games) {
        out << "\n[game]\n";
        out << "id=" << g.id << "\n";
        out << "name=" << oneLine(g.name) << "\n";
        out << "kind=" << g.loc.toArgs()[0] << "\n";  // "official", "sd", "3ds" ou "nds"
        out << "switch_path=" << oneLine(g.loc.path) << "\n";
        out << "title_id=" << g.loc.titleId << "\n";
        if (g.loc.card) out << "card=1\n";
        out << "user_id=" << g.loc.userId << "\n";
        out << "title_name=" << oneLine(g.titleName) << "\n";
        out << "user_name=" << oneLine(g.userName) << "\n";
        out << "pc_dir=" << oneLine(g.pcDir) << "\n";
        out << "last_hash=" << g.lastHash << "\n";
        out << "last_sync=" << oneLine(g.lastSync) << "\n";
        out << "last_from=" << oneLine(g.lastFrom) << "\n";
        out << "icon_source=" << oneLine(g.iconSource) << "\n";
        if (g.backupsKeep >= 0) out << "backups_keep=" << g.backupsKeep << "\n";
    }

    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    fs::path tmp = file;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        f << out.str();
        f.close();
        if (!f) {
            err = "Ecriture impossible : " + pathToUtf8(tmp);
            return false;
        }
    }
    fs::rename(tmp, file, ec);  // remplace l'ancien fichier d'un coup
    if (ec) {
        err = "Enregistrement impossible : " + ec.message();
        return false;
    }
    return true;
}

std::string newGameId() {
    static std::mt19937 rng{std::random_device{}()};
    static const char* const kHex = "0123456789abcdef";
    std::string id;
    for (int i = 0; i < 8; ++i) id += kHex[rng() % 16];
    return id;
}

std::string nowText() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char buf[32];
    std::strftime(buf, sizeof(buf), "%d/%m/%Y %H:%M", &local);
    return buf;
}

}  // namespace sb::pc
