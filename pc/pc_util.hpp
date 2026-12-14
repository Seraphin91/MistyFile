#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "tree.hpp"

namespace sb::pc {

namespace fs = std::filesystem;

// Console en UTF-8 (accents corrects sous Windows).
void setupConsole();

// Arguments de la ligne de commande en UTF-8 (Windows : chemins avec accents pris en charge).
std::vector<std::string> utf8Args(int argc, char** argv);

// Lit une ligne tapée au clavier, en UTF-8.
std::string readLine();

// %APPDATA%\MistyFile sous Windows, ~/.local/share/MistyFile ailleurs.
fs::path appDataDir();

#ifdef _WIN32
// Dossier connu de l'utilisateur (déplacé dans OneDrive compris) ; vide si introuvable.
enum class KnownFolder { Desktop, Documents, Downloads, SavedGames, Pictures };
fs::path knownFolder(KnownFolder which);
#endif

// Save d'un jeu 3DS dans un émulateur installé sur ce PC (Azahar, Citra, Lime3DS), en UTF-8 :
// ...\title\<8 chiffres>\<8 chiffres>\data\00000001. "" si aucun n'a encore ce jeu.
std::string emulatorSaveDir(const std::string& titleId);

// Date et heure locales, triables : 2026-12-06_21-14-03
std::string timestamp();

std::string hostName();
std::vector<std::string> localIPv4Addresses();

bool askYesNo(const std::string& question, bool autoYes);

Progress consoleProgress(const std::string& label);

// Ne garde que [A-Za-z0-9_-] (pour fabriquer un nom de dossier à partir d'un identifiant reçu).
std::string sanitizeName(const std::string& text);

// Enlève les guillemets et espaces autour d'un chemin glissé-déposé dans la console.
std::string trimPath(std::string text);

}  // namespace sb::pc
