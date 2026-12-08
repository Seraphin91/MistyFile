#pragma once

// Image d'un jeu cherchée sur la Switch, la même partout : le PC en mode local (par le réseau)
// et la Switch en mode Google Drive (directement) :
//  - jeu officiel : son icône ;
//  - homebrew : l'icône d'un forwarder installé du même nom, sinon celle d'un .nro rangé avec la
//    save (sdmc:/switch/<dossier>/*.nro, puis sdmc:/switch/<dossier>.nro) ;
//  - ou une source choisie : "title:<title ID>" (jeu ou forwarder installé), "nro:<chemin>".

#include <functional>
#include <string>
#include <vector>

#include "agent.hpp"
#include "protocol.hpp"

namespace sb::gameicon {

struct Finder {
    // Icône JPEG : kind "title" (arg = title ID) ou "nro" (arg = chemin du .nro).
    std::function<bool(const std::string& kind, const std::string& arg, std::string& jpeg)> readIcon;
    std::function<bool(std::vector<proto::Row>& rows)> listApps;                         // [title ID, nom]
    std::function<bool(const std::string& dir, std::vector<proto::Row>& rows)> listDir;  // [nom, "d"/"f", ...]
    std::function<bool()> stopped;  // true : abandonner (connexion perdue) ; vide : jamais
};

bool findAuto(const agent::Location& loc, const std::string& name, const Finder& f, std::string& jpeg);
bool findSource(const std::string& source, const Finder& f, std::string& jpeg);

// "Dusklight" et "dusklight" ; "Zelda TP" et "Zelda TP (Dusklight)".
bool namesMatch(const std::string& a, const std::string& b);
// "sdmc:/switch/Dusklight/save" -> "Dusklight" ("" : pas dans sdmc:/switch).
std::string switchFolderOf(const std::string& sdPath);

}  // namespace sb::gameicon
