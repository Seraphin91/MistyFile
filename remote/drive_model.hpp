#pragma once

// Mode Google Drive de l'app Switch : les jeux de cette Switch synchronisés avec Google Drive,
// sans PC. Même rangement sur le Drive et même règle que l'app PC (core/cloud) : un jeu envoyé
// par l'une apparaît chez l'autre.
//  - ce mode a sa propre liste de jeux, séparée de celle du mode local (gardée par le PC) :
//    drive_games.json sur la carte SD (core/drive_list), avec les références et réglages de synchro ;
//  - le compte Google aussi : google_account.txt, jeton de renouvellement chiffré avec une clé
//    tirée d'un secret de la console (numéro de série) : copié sur une autre console, il ne sert
//    à rien ; l'accès se retire aussi à tout moment depuis le compte Google ;
//  - tout se passe sur le thread de l'interface, sauf les travaux (vérifier, envoyer, recevoir,
//    connexion à Google), faits un par un sur un thread à part, avec des copies ;
//  - les saves sont lues et écrites par le backend de la console, jamais par deux threads à
//    la fois : les listes demandées par l'interface attendent leur tour sans figer l'écran ;
//  - image de chaque jeu : faite ici (icône du jeu, d'un forwarder ou d'un .nro, automatique ou
//    choisie) et mise sur le Drive avec la save, ou reçue du Drive (mise par un autre appareil) ;
//    gardée sur la carte SD (dicon_<clé>.rgba, 128 x 128 au plus, liste dans drive_icons.txt) :
//    affichée aussi hors ligne, et même si le Drive ne l'a plus.
// Dans model::GameInfo, « pc » désigne cet appareil (la Switch) et « sw » Google Drive.

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "agent.hpp"
#include "cloud.hpp"
#include "console_host.hpp"
#include "drive_list.hpp"
#include "google.hpp"
#include "http.hpp"
#include "ui_model.hpp"

namespace sb::remote {

struct DriveOptions {
    std::shared_ptr<http::Client> http;  // HTTPS (console : service TLS ; tests : faux Google)
    google::ClientId client;             // vide : celui compilé dans l'app (google_client.txt)
};

class DriveModel : public ui::Model, public ui::CloudAccount {
public:
    explicit DriveModel(ConsoleHost& host);
    ~DriveModel() override;
    DriveModel(const DriveModel&) = delete;
    DriveModel& operator=(const DriveModel&) = delete;

    // Lit les jeux et le compte sur la carte SD, puis lance le thread du Drive.
    void start(const DriveOptions& options);
    bool started() const { return started_; }
    void stop();  // annule le travail en cours (sans rien laisser à moitié) et attend la fin

    // Thread de l'interface, à chaque image.
    void tick();
    // Le mode Google Drive s'affiche : vérifie tous les jeux (réglage « Vérifier les jeux »).
    void activate();
    bool transferring() const { return transfers_ > 0; }  // envoi ou réception en cours / en attente
    bool active() const;                                   // quelque chose avance
    // Copies de sécurité gardées sur cette Switch (réglage général). Celles du Drive : réglage
    // partagé, enregistré sur le Drive (setSettings, driveBackups).
    void setBackupsToKeep(int n);
    // Journal de l'app.
    void setLog(std::function<void(const std::string&)> fn) { log_ = std::move(fn); }
    // Jeux qui ont leur propre nombre de copies : emplacement (Location::key()) -> nombre.
    std::map<std::string, int> gameBackups() const;

    // Appelé par le thread du Drive (le backend de la console demande une barre d'avancement
    // pendant ses copies) : jamais de dessin, seulement l'état affiché par l'interface.
    bool onDriveThread() const;
    Progress progressFor(const std::string& label);
    // Backend libre (aucune copie avec Google Drive en cours) : verrou pris ; sinon verrou vide.
    std::unique_lock<std::mutex> tryLockBackend() { return std::unique_lock<std::mutex>(backendMutex_, std::try_to_lock); }

    // ---- Compte Google
    bool hasClient() const override { return client_.valid(); }
    const ui::GoogleAccount& account() const override { return account_; }
    void signIn() override;
    void cancelSignIn() override;
    void signOut() override;

    // ---- ui::Model
    bool online() const override { return account_.state == ui::GoogleAccount::State::SignedIn; }
    const model::Status& status() const override { return status_; }
    const model::Settings& settings() const override { return settings_; }
    const std::vector<model::GameInfo>& games() const override { return games_; }
    void sync(const std::string& id, model::SyncMode mode) override;
    void syncAll(model::SyncMode mode) override;
    void check(const std::string& id) override;
    void checkAll() override;
    std::string addGame(const model::NewGame& game, std::string& err) override;
    // key : "name" [nom], "backups" [nombre] (copies sur cette Switch), "drive-backups" [nombre] (anciennes
    // versions sur le Drive, pour tous les appareils ; aussi pour un jeu seulement sur le Drive),
    // "add" [] (jeu seulement sur le Drive : ajouté à cette Switch),
    // "remove-drive" [] (retiré de la liste et mis dans la corbeille du Drive)
    bool updateGame(const std::string& id, const std::string& key, const std::vector<std::string>& values,
                    std::string& err) override;
    // Jeu de la Switch : retiré de la liste. Jeu seulement sur le Drive : mis dans la corbeille du Drive.
    void removeGame(const std::string& id) override;
    bool setSettings(const model::Settings& settings, std::string& err) override;
    // source "auto", "title" (value : title ID), "nro" (value : chemin) : faite puis mise sur le Drive.
    void setIcon(const std::string& id, const std::string& source, const std::string& value) override;
    const ui::IconImage* icon(const std::string& id) override;
    void listSd(const std::string& path, ui::RowsCallback cb) override;
    void listProfiles(ui::RowsCallback cb) override;
    void listTitles(const std::string& userId, ui::RowsCallback cb) override;
    void listApps(ui::RowsCallback cb) override;
    void listPc(const std::string&, bool, ui::RowsCallback cb) override;

private:
    struct GameTask {  // copie d'un jeu pour le thread du Drive
        std::string id;
        std::string name;
        agent::Location loc;
        std::string key;
        std::string reference;
        cloud::GameMeta meta;
        std::string iconSource;  // voir cloud::ListGame
        bool iconSend = false;
    };
    struct Job {
        enum class Kind { SignIn, SignOut, Check, Sync, Trash, Keep };
        Kind kind = Kind::Check;
        std::vector<GameTask> games;
        model::SyncMode mode = model::SyncMode::Smart;
        std::string key;     // Trash, Keep : jeu sur le Drive (Keep : "" pour le réglage général)
        std::string id;      // Trash, Keep : son identifiant dans la liste (Keep : "" pour le réglage général)
        int keep = -1;       // Keep : anciennes versions à garder sur le Drive
        std::string device;  // nom de la console, écrit avec les saves envoyées
        unsigned gen = 0;    // SignIn : numéro de la tentative
        std::string token;   // SignOut : autorisation précise à annuler ("" : celle du compte)
        std::map<std::string, uint32_t> iconHave;  // Check, Sync : clé -> version de l'image gardée ici
        std::set<std::string> iconHold;            // Check, Sync : images choisies ici, pas encore sur le Drive
    };
    struct GameState {  // par identifiant de jeu
        bool localKnown = false;
        agent::SaveInfo local;
        std::string localError;
        int pending = 0;
        std::string lastMessage;
        bool lastOk = true;
    };
    struct Outcome;
    struct DriveIcon {  // image reçue du Drive, par clé de jeu
        uint32_t version = 0;
        bool loaded = false;  // lue sur la carte SD (au premier affichage)
        ui::IconImage image;
    };

    // Thread de l'interface
    void loadGames();
    void saveGames();
    void queue(Job job);
    void post(std::function<void()> fn);
    void backendCall(std::function<void()> fn);
    void cancelQueued();
    GameTask taskFor(const cloud::ListGame& game) const;
    std::string newId() const;
    std::string driveOnlyKey(const std::string& id) const;
    void applyScan(bool ok, std::shared_ptr<const cloud::Snapshot> snap, const std::string& err);
    void queueKeep(const std::string& key, const std::string& id, int keep);
    void applyOutcome(const GameTask& task, const Outcome& out);
    void finishGame(const std::string& id, bool ok, const std::string& message);
    void recordDrive(const std::string& id, const std::string& hash, const std::string& from);
    void refreshReferences();
    void lostAccount(const std::string& why);
    void addLog(const std::string& text);
    void rebuild();
    void loadIcons();
    void saveIcons();
    void storeIcon(const std::string& key, ui::IconImage image);
    void pruneIcons();
    void dropIcons();

    // Thread du Drive
    void run();
    void runSignIn(unsigned gen);
    void runCheck(const Job& job);
    void runSync(const Job& job);
    void runTrash(const Job& job);
    void runKeep(const Job& job);
    bool syncIcons(const Job& job, cloud::Snapshot& snap);  // true : image mise sur le Drive
    bool makeIcon(const GameTask& task, std::string& png);
    bool describe(const agent::Location& loc, agent::SaveInfo& info, std::string& err);
    void syncOne(const GameTask& task, model::SyncMode mode, cloud::Snapshot& snap, Outcome& out);
    bool pushOne(const GameTask& task, cloud::Snapshot& snap, Outcome& out, std::string& err);
    bool pullOne(const GameTask& task, const cloud::SaveFile& save, Outcome& out, std::string& err);
    void progress(const std::string& activity, uint64_t done, uint64_t total);
    std::string tempFile(const char* prefix) const;

    ConsoleHost& host_;
    agent::Backend& backend_;
    bool started_ = false;
    std::string tempDir_;
    google::ClientId client_;
    std::shared_ptr<http::Client> http_;
    std::unique_ptr<google::Drive> drive_;  // thread du Drive seulement (sauf cancel())
    std::unique_ptr<cloud::Store> store_;
    std::string device_;  // nom de la console pour le travail en cours (thread du Drive)
    std::map<std::string, uint32_t> iconsFetched_;  // thread du Drive : images déjà reçues (clé -> version)
    std::map<std::string, std::string> iconsMade_;   // thread du Drive : images faites ici, pas encore envoyées (PNG)
    std::function<void(const std::string&)> log_;

    // État vu par l'interface
    cloud::GameList list_;  // jeux de ce mode (drive_games.json), à part de ceux du mode local
    ui::GoogleAccount account_;
    model::Status status_;
    model::Settings settings_;
    std::vector<model::GameInfo> games_;
    std::map<std::string, GameState> states_;
    std::shared_ptr<const cloud::Snapshot> snap_;
    std::string scanError_;
    std::map<std::string, std::string> driveIds_;  // clé -> identifiant des jeux seulement sur le Drive
    std::map<std::string, DriveIcon> icons_;      // clé -> image reçue du Drive
    std::map<std::string, std::string> iconKeys_;  // identifiant affiché -> clé de son image
    bool dirty_ = true;
    int transfers_ = 0;
    std::vector<std::function<void()>> backendCalls_;  // listes demandées, en attente du backend

    // Échanges entre les deux threads
    std::thread thread_;
    std::thread::id threadId_;
    mutable std::mutex queueMutex_;
    std::condition_variable queueCv_;
    std::deque<Job> queue_;
    std::atomic<bool> stopping_{false};
    bool busy_ = false;
    bool signingIn_ = false;
    std::atomic<unsigned> signInGen_{0};
    std::mutex uiMutex_;
    std::vector<std::function<void()>> uiTasks_;
    mutable std::mutex progressMutex_;
    std::string activity_;
    uint64_t done_ = 0, total_ = 0;
    std::mutex backendMutex_;  // backend de la console : un seul utilisateur à la fois
};

}  // namespace sb::remote
