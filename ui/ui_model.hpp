#pragma once

// Ce dont l'interface a besoin, quelle que soit l'app :
//  - sur le PC, c'est le contrôleur local (pc::Controller) ;
//  - sur la Switch, c'est une copie tenue à jour par la connexion "contrôle" avec le PC.
// Toutes les fonctions sont appelées sur le thread de l'interface. Les rappels
// (callbacks) aussi, plus tard (jamais pendant l'appel).

#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "model.hpp"
#include "protocol.hpp"

namespace sb::ui {

using Rows = std::vector<proto::Row>;
using RowsCallback = std::function<void(bool ok, const std::string& err, const Rows& rows)>;

struct IconImage {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgba;
    uint32_t version = 0;
};

class Model {
public:
    virtual ~Model() = default;

    // PC : la Switch est connectée. Switch : connectée au PC.
    virtual bool online() const = 0;
    virtual const model::Status& status() const = 0;
    virtual const model::Settings& settings() const = 0;
    virtual const std::vector<model::GameInfo>& games() const = 0;

    const model::GameInfo* find(const std::string& id) const {
        for (const auto& g : games()) {
            if (g.id == id) return &g;
        }
        return nullptr;
    }

    virtual void sync(const std::string& id, model::SyncMode mode) = 0;
    virtual void syncAll(model::SyncMode mode) = 0;
    virtual void check(const std::string& id) = 0;
    virtual void checkAll() = 0;

    // Renvoie l'id du nouveau jeu, ou "" (err explique pourquoi).
    virtual std::string addGame(const model::NewGame& game, std::string& err) = 0;
    // key : "name" [nom], "sd" [chemin SD], "title" [title ID, profil, nom du jeu, nom du profil], "pc" [dossier]
    virtual bool updateGame(const std::string& id, const std::string& key, const std::vector<std::string>& values,
                            std::string& err) = 0;
    virtual void removeGame(const std::string& id) = 0;
    virtual bool setSettings(const model::Settings& settings, std::string& err) = 0;

    // source : "auto", "title" (value = title ID), "nro" (chemin SD), "file" (chemin PC), "none"
    virtual void setIcon(const std::string& id, const std::string& source, const std::string& value) = 0;
    // nullptr : pas d'image (ou pas encore reçue).
    virtual const IconImage* icon(const std::string& id) = 0;

    virtual void listSd(const std::string& path, RowsCallback cb) = 0;        // [nom, "d"/"f", taille]
    virtual void listProfiles(RowsCallback cb) = 0;                            // [id profil, nom]
    virtual void listTitles(const std::string& userId, RowsCallback cb) = 0;  // [title ID, nom]
    virtual void listApps(RowsCallback cb) = 0;                                // [title ID, nom]
    // [nom, chemin complet, type] ; type : "place", "drive", "dir" (et "image" si withImages)
    virtual void listPc(const std::string& path, bool withImages, RowsCallback cb) = 0;

    // Hors ligne avec un état gardé (Switch) : date de ce dernier état, "jj/mm/aaaa hh:mm" ; sinon "".
    virtual std::string offlineSince() const { return ""; }

    // Mode Google Drive du PC : jeux de la liste du mode local qui peuvent être copiés dans la sienne
    // (emplacement, dossier du PC, nom). Seulement copiés : les deux listes restent séparées.
    virtual std::vector<model::NewGame> importable() const { return {}; }
};

// Compte Google du mode Google Drive (PC et Switch), tel que l'interface l'affiche.
struct GoogleAccount {
    // Starting : demande du code ; Waiting : code affiché, en attente de l'accord sur google.com.
    enum class State { SignedOut, Starting, Waiting, SignedIn };
    State state = State::SignedOut;
    std::string email;
    std::string userCode;  // Waiting : code à taper
    std::string url;       // Waiting : page où le taper (toujours une page de Google)
    std::chrono::steady_clock::time_point expires;  // Waiting : fin de validité du code
    std::string error;     // dernier problème (connexion refusée, code expiré, accès retiré...)
};

// Connexion à Google : chaque utilisateur se connecte avec son propre compte, par un code à taper
// sur la page de Google (téléphone ou ordinateur). Rien à compiler de son côté.
class CloudAccount {
public:
    virtual ~CloudAccount() = default;
    // Identifiant Google Cloud de MistyFile, intégré à l'app par celui qui la publie.
    virtual bool hasClient() const = 0;
    virtual const GoogleAccount& account() const = 0;
    virtual void signIn() = 0;
    virtual void cancelSignIn() = 0;
    virtual void signOut() = 0;  // Google oublie l'autorisation ; les saves restent sur le Drive
};

}  // namespace sb::ui
