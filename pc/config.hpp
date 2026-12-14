#pragma once

// Configuration de l'app PC : réglages + liste des jeux, dans
// %APPDATA%\MistyFile\config.ini (format INI simple, en UTF-8).

#include <filesystem>
#include <string>
#include <vector>

#include "agent.hpp"

namespace sb::pc {

constexpr int kMaxBackups = 100;  // copies de sécurité gardées par jeu, au plus

struct GameConfig {
    std::string id;          // identifiant interne (8 caractères hexadécimaux)
    std::string name;        // nom affiché
    agent::Location loc;     // où est la save sur la console
    std::string titleName;   // jeu officiel : nom donné par la Switch
    std::string userName;    // jeu officiel : nom du profil
    std::string pcDir;       // dossier de la save sur le PC, ou fichier .sav d'un jeu DS (UTF-8)
    std::string lastHash;    // empreinte commune à la dernière synchro (référence)
    std::string lastSync;    // date de la dernière synchro, lisible
    std::string lastFrom;    // d'où venait la save de la dernière synchro : "switch" ou "pc"
    std::string iconSource;  // "", "auto", "auto-none", "title:<id>", "nro:<chemin>", "file", "none"
    int backupsKeep = -1;    // copies de sécurité propres à ce jeu (-1 : réglage général)

    bool switchConfigured() const;
    bool pcConfigured() const { return !pcDir.empty(); }
};

struct AppSettings {
    std::string pcName;           // nom montré sur la Switch (vide = nom de l'ordinateur)
    int backupsToKeep = 10;       // copies de sécurité gardées par jeu sur le PC
    bool confirmOverwrite = true; // demander avant Envoyer / Récupérer
    bool autoCheck = true;        // vérifier tous les jeux dès que la Switch se connecte
    float textScale = 1.0f;       // taille du texte
    std::string language = "en";  // langue des deux apps (anglais à la première installation)
    std::string homeMode = "local";  // dernier mode choisi à l'accueil : "local" ou "cloud"
    Console homeConsole = Console::Switch;  // dernière console choisie sur la page suivante
};

struct Config {
    AppSettings app;
    std::vector<GameConfig> games;

    bool load(const std::filesystem::path& file, std::string& err);
    bool save(const std::filesystem::path& file, std::string& err) const;

    GameConfig* find(const std::string& id);
};

std::string newGameId();
std::string nowText();  // "06/12/2026 21:14"

}  // namespace sb::pc
