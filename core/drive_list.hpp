#pragma once

// Liste des jeux du mode Google Drive, commune au PC et à la Switch, et séparée de celle du mode
// local : chaque mode a ses propres jeux, références et réglages de synchro, rien n'est partagé.
// Un jeu peut ainsi être dans les deux listes (même save) sans que l'une touche aux données de
// l'autre. Gardée dans drive_games.json : dossier de données du PC, ou config/MistyFile sur la SD.

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

#include "agent.hpp"
#include "model.hpp"
#include "platform.hpp"

namespace sb::cloud {

constexpr const char* kListFile = "drive_games.json";
constexpr size_t kMaxListGames = 500;

struct ListGame {
    std::string id;                   // identifiant dans cette liste (16 caractères hexadécimaux)
    std::string name;
    agent::Location loc;              // emplacement de la save sur la console : identité du jeu sur le Drive
    std::string titleName, userName;  // jeu officiel ou 3DS : noms donnés par la console
    std::string pcDir;                // PC : dossier (ou fichier .sav) de la save sur ce PC (UTF-8) ; console : vide
    std::string hash;                 // référence : dernière save identique ici et sur le Drive
    std::string sync;                 // date de la dernière copie ("jj/mm/aaaa hh:mm")
    std::string from;                 // origine de cette copie : "pc", "switch" ou "3ds" (cet appareil), "drive", ""
    int backupsKeep = -1;             // copies propres à ce jeu (-1 : réglage général)
    std::string icon;                 // PC : version (8 chiffres hexadécimaux) de son image déjà mise sur le Drive
    // Switch : d'où vient l'image faite ici ("" : automatique, "auto-none" : rien trouvé,
    // "title:<title ID>" : jeu ou forwarder installé, "nro:<chemin>" : fichier .nro).
    std::string iconSource;
    bool iconSend = false;            // Switch : image choisie ici, à mettre sur le Drive (remplace la sienne)
};

struct ListOptions {
    bool confirmOverwrite = true;  // demander avant de remplacer une save
    bool autoCheck = true;         // vérifier les jeux à l'ouverture du mode Google Drive
    bool operator==(const ListOptions& o) const {
        return confirmOverwrite == o.confirmOverwrite && autoCheck == o.autoCheck;
    }
    bool operator!=(const ListOptions& o) const { return !(*this == o); }
};

struct GameList {
    ListOptions options;      // une console : les siens ; PC : partie Switch
    ListOptions optionsN3ds;  // PC : partie 3DS / DS
    std::vector<ListGame> games;
    ListOptions& optionsFor(Console c) { return c == Console::N3ds ? optionsN3ds : options; }
    const ListOptions& optionsFor(Console c) const { return c == Console::N3ds ? optionsN3ds : options; }

    ListGame* find(const std::string& id);
    const ListGame* find(const std::string& id) const;
    const ListGame* findKey(const std::string& key) const;  // par gameKey(loc)
};

// Texte vide (fichier absent) : liste vide. Jeux invalides ou en double ignorés, le reste est gardé.
// false : fichier illisible (pas du JSON de MistyFile) : à mettre de côté plutôt qu'écraser.
bool listFromJson(const std::string& text, GameList& out);
std::string listToJson(const GameList& list);

bool validListId(const std::string& id);
// Nouvel identifiant, ni dans la liste ni pris ailleurs (taken, s'il y en a) ; "" sans hasard du système.
std::string newListId(const GameList& list, const std::function<bool(const std::string&)>& taken = nullptr);

// Jeu à ajouter, vérifié : emplacement sûr, nom (automatique s'il est vide), place dans la liste
// (pas pleine, emplacement pas déjà utilisé). pcDir est copié tel quel : à vérifier par l'appelant.
bool makeGame(const GameList& list, const model::NewGame& ng, ListGame& out, std::string& err);

// Nom choisi pour un jeu : une ligne, 200 caractères au plus ("" : vide, refusé).
std::string gameName(const std::string& text);
// Copies propres à un jeu, telles qu'envoyées par l'interface : "-1" (réglage général) à "100".
bool backupsValue(const std::string& text, int& out);
// Source d'image d'un jeu (voir ListGame::iconSource) : chemin .nro vérifié comme une demande du réseau.
bool validIconSource(const std::string& source);

// Synchro terminée : nouvelle référence, et date et origine si une copie a eu lieu (from non vide).
// Renvoie true si quelque chose a changé (à enregistrer).
bool recordCopy(ListGame& g, const std::string& hash, const std::string& from);
// Déconnexion du compte Google : plus de référence (un autre compte a d'autres saves et images).
bool clearReferences(GameList& list);

std::string nowText();  // "06/12/2026 21:14", heure locale

}  // namespace sb::cloud
