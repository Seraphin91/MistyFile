#pragma once

// Textes d'état et d'aide des jeux, les mêmes dans toutes les interfaces : écrans du PC et de la
// Switch (Dear ImGui), écrans de la 3DS. Rien ici ne dessine.

#include <string>
#include <utility>

#include "model.hpp"

namespace sb::ui {

// Appareil et mode affichés : les textes en dépendent.
struct TextView {
    bool console = false;  // app d'une console (Switch, 3DS), sinon le PC
    bool cloud = false;    // mode Google Drive : l'autre côté est Google Drive
    bool compact = false;  // petits écrans (3DS) : onglets au lieu de la liste de gauche
};
TextView& textView();

// "Envoyer" part toujours de l'appareil où l'on est.
model::SyncMode sendMode();
model::SyncMode fetchMode();
std::string modeLabel(model::SyncMode m);
std::string modeLabelAll(model::SyncMode m);

std::string typeText(const model::GameInfo& g);  // sorte de jeu
std::string mediaText(sb::Platform platform, bool card);  // 3DS : cartouche, dématérialisé ou jeu DS ; "" ailleurs
std::string mediaText(const model::GameInfo& g);
std::string verdictText(const model::GameInfo& g, bool online, bool shortText);
std::string helpText(const model::GameInfo& g, bool online);
std::string latestDetail(const model::GameInfo& g);  // où est la version la plus récente
std::string saveText(bool known, bool exists, uint64_t files, uint64_t bytes);

std::string backupsLabel(int n);
std::pair<std::string, std::string> backupsOption(int n);  // choix, et explication
// Ce que devient la save remplacée (onPc : celle du PC, ou en mode Google Drive celle d'ici).
// localBackups : copies gardées par cette console.
std::string backupNote(bool onPc, const model::GameInfo* g, const model::Settings& settings, int localBackups);
std::string replaceText(bool push);     // ce qui sera remplacé : un jeu
std::string replaceAllText(bool push);  // tous les jeux

std::string lastComponent(std::string path);      // dernier nom d'un chemin (sans .nro)
std::string ndsName(const std::string& path);     // fichier .sav sans son extension : nom de la ROM
std::string sdParent(const std::string& path);
std::string sdJoin(const std::string& dir, const std::string& name);
std::string pcJoin(const std::string& dir, const std::string& name);  // chemins Windows
std::string pcParent(std::string path);                               // "" : retour aux emplacements

}  // namespace sb::ui
