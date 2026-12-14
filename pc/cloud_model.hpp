#pragma once

// Mode Google Drive de l'app PC : des jeux synchronisés entre un dossier du PC et Google Drive.
//
// Ce mode a sa propre liste de jeux (drive_games.json, core/drive_list), séparée de celle du mode
// local (config.ini) : ses références, noms et réglages de synchro ne touchent jamais à ceux du
// mode local. Ses jeux sont ajoutés sur la Switch (en mode Google Drive) : ce PC les trouve sur le
// Drive et leur choisit un dossier.
// Images : celle du Drive (faite par la Switch, ou mise par un appareil) est reçue et gardée ici
// (drive_icons\<clé>-<version>.png) : affichée même si le Drive ne l'a plus. Sans elle, celle du
// jeu du mode local au même emplacement, qui part alors sur le Drive (et quand elle change ici).
// Une save va sur le Drive en un fichier zip (core/zip), rangé par core/cloud. Le statut d'un
// jeu suit la même règle qu'en mode local, avec la référence gardée dans cette liste.
// Tout se passe sur le thread de l'interface, sauf les travaux (vérifier, envoyer, recevoir,
// connexion à Google), faits un par un sur un thread à part avec des copies.
//
// Une partie par console (Switch, 3DS / DS) : même compte, même liste enregistrée, mais seuls les
// jeux de la partie affichée (setConsole) sont montrés, vérifiés et synchronisés ensemble.
//
// Le compte Google est gardé dans google.ini : adresse e-mail et jeton de renouvellement
// chiffré pour la session Windows (DPAPI), inutilisable sur un autre ordinateur.

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "cloud.hpp"
#include "controller.hpp"
#include "drive_list.hpp"
#include "google.hpp"
#include "http.hpp"
#include "sync.hpp"
#include "ui_model.hpp"

namespace sb::pc {

using GoogleAccount = ui::GoogleAccount;  // compte affiché (ui_model.hpp)

struct CloudOptions {
    std::filesystem::path dataDir;       // google.ini et drive_games.json ; vide : celui du contrôleur
    std::filesystem::path tempDir;       // fichiers zip de passage ; vide : dossier temporaire de Windows
    std::shared_ptr<http::Client> http;  // vide : WinHTTP (tests : faux Google)
    google::ClientId client;             // vide : celui compilé dans l'app (google_client.txt)
    std::function<void()> wake;          // réveille le thread de l'interface (depuis un autre thread)
};

class CloudModel : public ui::Model, public ui::CloudAccount {
public:
    explicit CloudModel(Controller& controller) : controller_(controller) {}
    ~CloudModel() override;
    CloudModel(const CloudModel&) = delete;
    CloudModel& operator=(const CloudModel&) = delete;

    bool start(const CloudOptions& options, std::string& err);
    // Autre console de l'app (avant start) : ses jeux du mode local prêtent aussi leur image.
    void addLocal(const Controller& local) { locals_.push_back(&local); }
    // Partie affichée (Switch au départ). Les travaux déjà demandés continuent.
    void setConsole(Console console);
    Console console() const { return console_; }
    void stop();  // annule le travail en cours (sans rien laisser à moitié) et attend la fin

    // Thread de l'interface, plusieurs fois par seconde.
    void tick();
    // Le mode Google Drive s'affiche : vérifie tous les jeux (réglage « Vérifier les jeux »).
    void activate();
    bool transferring() const { return transfers_ > 0; }  // envoi ou réception en cours / en attente
    bool active() const;  // quelque chose avance (à redessiner en continu)
    // Dossier des copies de sécurité de ce mode (dans celui du contrôleur).
    std::filesystem::path backupRoot() const;

    // ---- Compte Google
    bool hasClient() const override { return client_.valid(); }  // identifiant Google Cloud compilé dans l'app
    const GoogleAccount& account() const override { return account_; }
    void signIn() override;
    void cancelSignIn() override;
    void signOut() override;  // Google oublie l'autorisation ; les saves restent sur le Drive

    // ---- ui::Model
    bool online() const override { return account_.state == GoogleAccount::State::SignedIn; }
    const model::Status& status() const override { return status_; }
    // Réglages de l'app (contrôleur), sauf ceux de la synchro : propres à ce mode, dans sa liste.
    const model::Settings& settings() const override { return settings_; }
    const std::vector<model::GameInfo>& games() const override { return games_; }
    void sync(const std::string& id, model::SyncMode mode) override;
    void syncAll(model::SyncMode mode) override;
    void check(const std::string& id) override;
    void checkAll() override;
    std::string addGame(const model::NewGame& game, std::string& err) override;
    // key : "name" [nom], "backups" [nombre] (copies sur ce PC), "drive-backups" [nombre] (anciennes
    // versions sur le Drive, pour tous les appareils), "pc" [dossier], "remove-drive" [] (retiré de la
    // liste et mis dans la corbeille du Drive). Jeu seulement sur le Drive : "pc" l'ajoute,
    // "drive-backups" possible aussi.
    bool updateGame(const std::string& id, const std::string& key, const std::vector<std::string>& values,
                    std::string& err) override;
    // Jeu de la liste : retiré de la liste. Jeu seulement sur le Drive : mis dans la corbeille du Drive.
    void removeGame(const std::string& id) override;
    bool setSettings(const model::Settings& settings, std::string& err) override;
    void setIcon(const std::string&, const std::string&, const std::string&) override {}  // image du mode local
    const ui::IconImage* icon(const std::string& id) override;
    void listSd(const std::string& path, ui::RowsCallback cb) override;
    void listProfiles(ui::RowsCallback cb) override;
    void listTitles(const std::string& userId, ui::RowsCallback cb) override;
    void listApps(ui::RowsCallback cb) override;
    void listPc(const std::string& path, bool withImages, ui::RowsCallback cb) override;

private:
    struct GameTask {  // copie d'un jeu pour le thread du Drive
        std::string id;
        std::string name;
        std::string pcDir;
        std::string key;
        std::string reference;
        int keep = 0;  // copies de sécurité sur ce PC
        std::filesystem::path backupDir;
        cloud::GameMeta meta;
        std::shared_ptr<const ui::IconImage> icon;  // image de ce PC à mettre sur le Drive (nullptr : aucune)
        std::string iconVersion;                    // sa version (8 chiffres hexadécimaux)
        std::string iconRef;                        // version déjà mise sur le Drive (liste)
    };
    struct Job {
        enum class Kind { SignIn, SignOut, Check, Sync, Trash, Keep };
        Kind kind = Kind::Check;
        Console console = Console::Switch;  // partie qui l'a demandé (textes)
        std::vector<GameTask> games;
        model::SyncMode mode = model::SyncMode::Smart;
        std::string key;     // Trash, Keep : jeu sur le Drive (Keep : "" pour le réglage général)
        std::string id;      // Trash, Keep : son identifiant dans la liste (Keep : "" pour le réglage général)
        int keep = -1;       // Keep : anciennes versions à garder sur le Drive
        std::string device;  // nom du PC, écrit avec les saves envoyées
        unsigned gen = 0;    // SignIn : numéro de la tentative
        std::string token;   // SignOut : autorisation précise à annuler ("" : celle du compte)
        // Check, Sync : images du Drive déjà gardées ici.
        std::map<std::string, uint32_t> iconHave;  // clé -> version
    };
    struct DriveIcon {  // image reçue du Drive (thread de l'interface)
        uint32_t version = 0;
        std::filesystem::path file;
        bool loaded = false;  // image lue (au premier affichage)
        ui::IconImage image;
    };
    struct GameState {  // par identifiant de jeu
        bool pcKnown = false;
        LocalInfo pc;
        std::string pcError;
        int pending = 0;
        std::string lastMessage;
        bool lastOk = true;
    };
    struct Outcome;  // résultat d'une synchro (cloud_model.cpp)

    // Thread de l'interface
    void queue(Job job);
    void post(std::function<void()> fn);
    void cancelQueued();
    GameTask taskFor(const cloud::ListGame& game) const;
    std::filesystem::path backupDirFor(const cloud::ListGame& game) const;
    std::string newId() const;
    std::string driveOnlyKey(const std::string& id) const;  // "" : pas un jeu seulement sur le Drive
    void saveList();
    model::Settings mergedSettings() const;
    void applyScan(bool ok, std::shared_ptr<const cloud::Snapshot> snap, const std::string& err);
    void queueKeep(const std::string& key, const std::string& id, int keep);
    void applyOutcome(const GameTask& task, const Outcome& out);
    void finishGame(const std::string& id, bool ok, const std::string& message);
    void recordDrive(const std::string& id, const std::string& hash, const std::string& from);
    void refreshReferences();
    void lostAccount(const std::string& why);
    void rebuild();
    void prepareIcons(Job& job);
    void recordIcon(const std::string& id, const std::string& version);
    void storeDriveIcon(const std::string& key, uint32_t version, const std::filesystem::path& file,
                        ui::IconImage image);
    void pruneDriveIcons();

    // Thread du Drive
    void run();
    void runSignIn(unsigned gen);
    void runCheck(const Job& job);
    void runSync(const Job& job);
    void runTrash(const Job& job);
    void runKeep(const Job& job);
    void syncOne(const GameTask& task, model::SyncMode mode, cloud::Snapshot& snap, Outcome& out);
    bool pushOne(const GameTask& task, cloud::Snapshot& snap, Outcome& out, std::string& err);
    bool pullOne(const GameTask& task, const cloud::SaveFile& save, Outcome& out, std::string& err);
    bool syncIcons(const Job& job, cloud::Snapshot& snap);
    void progress(const std::string& activity, uint64_t done, uint64_t total);
    std::filesystem::path tempFile(const char* prefix) const;

    bool shown(const cloud::ListGame& game) const { return game.loc.console() == console_; }  // partie affichée

    Controller& controller_;                 // réglages de l'app, journal, dossiers (et jeux Switch)
    std::vector<const Controller*> locals_;  // modes locaux des autres consoles
    Console console_ = Console::Switch;
    bool started_ = false;
    std::filesystem::path accountFile_;
    std::filesystem::path listFile_;
    std::filesystem::path tempDir_;
    std::filesystem::path iconDir_;  // images reçues du Drive
    google::ClientId client_;
    std::function<void()> wake_;
    std::shared_ptr<http::Client> http_;
    std::unique_ptr<google::Drive> drive_;  // thread du Drive seulement (sauf cancel())
    std::unique_ptr<cloud::Store> store_;
    std::string device_;  // nom du PC pour le travail en cours (thread du Drive)

    // État vu par l'interface
    cloud::GameList list_;  // jeux de ce mode (drive_games.json)
    GoogleAccount account_;
    model::Status status_;
    model::Settings settings_;
    std::vector<model::GameInfo> games_;
    std::map<std::string, GameState> states_;
    std::shared_ptr<const cloud::Snapshot> snap_;  // dernière liste du Drive (nullptr : inconnue)
    std::string scanError_;
    std::map<std::string, std::string> driveIds_;  // clé -> identifiant des jeux seulement sur le Drive
    // identifiant ici -> jeu du mode local au même emplacement (et son contrôleur)
    std::map<std::string, std::pair<const Controller*, std::string>> iconIds_;
    std::map<std::string, DriveIcon> driveIcons_;  // clé -> image reçue du Drive
    std::map<std::string, std::string> driveIconIds_;  // identifiant ici -> clé (image du Drive montrée)
    std::map<std::string, uint32_t> iconsFetched_;     // thread du Drive : images déjà reçues (clé -> version)
    uint64_t seenRevision_ = 0;
    bool dirty_ = true;
    int transfers_ = 0;

    // Échanges entre les deux threads
    std::thread thread_;
    mutable std::mutex queueMutex_;
    std::condition_variable queueCv_;
    std::deque<Job> queue_;
    std::atomic<bool> stopping_{false};
    bool busy_ = false;
    bool signingIn_ = false;  // le travail en cours est une connexion (attente de l'accord : pas un transfert)
    // Change à chaque connexion demandée ou annulée : une ancienne attente s'arrête d'elle-même.
    std::atomic<unsigned> signInGen_{0};
    std::mutex uiMutex_;
    std::vector<std::function<void()>> uiTasks_;
    mutable std::mutex progressMutex_;
    std::string activity_;
    uint64_t done_ = 0, total_ = 0;
};

}  // namespace sb::pc
