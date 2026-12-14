#pragma once

// App d'une petite console (3DS), sans son dessin : choix du mode, connexion au PC et reconnexion,
// requêtes du PC, mode Google Drive, réglages, dernier état connu gardé sur la carte SD.
// Mêmes règles que l'app Switch (remote/switch_app), et les mêmes briques : pc_link, RemoteModel,
// DriveModel. Les écrans (compact/ui) lisent cet état et appellent ces fonctions, toujours hors du
// dessin. Rien n'est propre à la 3DS : une autre petite console n'apporte que son Host.

#include <chrono>
#include <deque>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "agent.hpp"
#include "console_host.hpp"
#include "drive_model.hpp"
#include "pc_link.hpp"
#include "remote_model.hpp"

namespace sb::compact {

// Ce que la console (ou le test) fournit, en plus de ConsoleHost.
class Host : public remote::ConsoleHost {
public:
    // Clavier de la console : bloquant ; false si annulé.
    virtual bool keyboard(const std::string& title, const std::string& initial, std::string& out) = 0;

    // Copies de sécurité gardées sur la console.
    struct BackupSet {
        std::string id;     // pour restoreBackup
        std::string label;  // nom du jeu
        agent::Location loc;
        std::vector<std::string> copies;  // dates ("2026-12-13_21-14-05"), la plus récente d'abord
    };
    virtual std::vector<BackupSet> listBackups() { return {}; }
    virtual bool restoreBackup(const BackupSet& set, const std::string& copy, std::string& note, std::string& err) {
        (void)set;
        (void)copy;
        (void)note;
        (void)err;
        return false;
    }

    // Dossiers de la carte SD où chercher les saves des jeux DS (ceux qui existent).
    virtual std::vector<std::string> ndsFolders() { return {}; }
    // Cartouche insérée : "" (aucune), "nds" (jeu DS) ou l'identifiant du jeu. Demandé souvent.
    virtual std::string cartridge() { return ""; }
    // Pourquoi le réseau de la console ne marche pas ("" : il marche, ou on ne sait pas).
    virtual std::string networkProblem() { return ""; }
    // Image d'un jeu de la console, avant qu'il soit dans la liste (petite, lue vite).
    virtual bool gameIcon(const agent::Location& loc, ui::IconImage& out) {
        (void)loc;
        (void)out;
        return false;
    }
};

struct AppOptions {
    proto::Ports ports = proto::Ports::forConsole(Console::N3ds);
    std::string version;
    uint16_t switchPort = proto::Ports().tcp;  // voir remote::link::Options (0 : pas d'essai)
    int connectTimeoutMs = 5000;  // le Wi-Fi d'une 3DS met parfois plusieurs secondes à répondre
    int discoveryMs = 3000;
    int retryMs = 3000;       // délai entre deux essais de reconnexion
    std::shared_ptr<http::Client> http;  // HTTPS du mode Google Drive
    google::ClientId googleClient;       // vide : celui compilé dans l'app
};

class ConsoleApp {
public:
    enum class View { Home, Local, Cloud };

    ConsoleApp(Host& host, const AppOptions& options);
    ~ConsoleApp();
    ConsoleApp(const ConsoleApp&) = delete;
    ConsoleApp& operator=(const ConsoleApp&) = delete;

    // false si l'identité de la console n'a pas pu être créée (aléa indisponible).
    bool start();
    // À chaque tour de la boucle, hors du dessin : connexion, requêtes du PC, mode Google Drive.
    void update();

    // ---- Modes
    View view() const { return view_; }
    bool cloud() const { return view_ == View::Cloud; }
    View lastMode() const { return lastMode_; }  // dernier mode choisi (le curseur y revient)
    void choose(View mode);
    void goHome();  // coupe la connexion au PC, ou arrête Google Drive (copie en cours annulée)

    ui::Model& model();  // celui du mode affiché
    remote::RemoteModel& local() { return local_; }
    remote::DriveModel& drive() { return *drive_; }
    Host& host() { return host_; }
    const std::string& version() const { return options_.version; }

    // ---- Connexion au PC
    bool connected() const { return agent_ != nullptr && local_.attached(); }
    bool connecting() const { return worker_.valid(); }
    const std::string& pcName() const { return pcName_; }
    const std::string& pcIp() const { return pcIp_; }
    const std::string& connectError() const { return connectError_; }
    const remote::KnownPc* knownPc() const;  // PC associé auquel on se reconnecte (nullptr : aucun)
    int retryIn() const;                     // secondes avant le prochain essai (-1 : pas d'essai prévu)
    void enterIp();                          // clavier, puis association par code si le PC est nouveau
    void reconnect();
    void search();  // cherche le PC sur le réseau

    // ---- Copies
    bool transferring() const { return inTransfer_; }  // la boucle principale est occupée par le PC
    bool copying() const;                              // une copie est en cours, avec le PC ou Google Drive
    // Restauration d'une copie de sécurité : false si une copie avec Google Drive utilise les saves.
    bool restoreBackup(const Host::BackupSet& set, const std::string& copy, std::string& note, std::string& err);
    Progress progressFor(const std::string& label);

    // Cartouche insérée (voir Host::cartridge), surveillée hors de l'accueil.
    const std::string& cartridge() const { return cartridge_; }

    // ---- Réglages de cette console
    int backupsToKeep() const { return backups_; }
    void setBackupsToKeep(int n);
    void setLanguage(const std::string& code);

    void log(const std::string& text);
    const std::deque<std::string>& journal() const { return log_; }

    void disconnect(const std::string& why = "");
    void onResume();  // retour de veille ou du menu HOME
    const std::vector<remote::KnownPc>& knownPcs() const { return pcs_; }
    uint64_t changes() const;  // change dès que ce qui est affiché peut avoir changé

private:
    using Clock = std::chrono::steady_clock;

    void launch(const remote::link::Plan& plan);
    void handle(remote::link::Outcome outcome, const remote::link::Plan& plan);
    void enterCode(remote::link::Outcome& outcome);
    remote::link::Plan autoPlan() const;
    void loadIdentity();
    void savePcs();
    void rememberPc(const remote::KnownPc& pc);
    void forgetPc(const std::string& id);
    void loadSettings();
    void saveSettings();
    void syncLanguage();
    void syncGameBackups();
    void watchCartridge();
    void loadCache();
    void saveCache(bool force);
    void serveRequests();

    Host& host_;
    AppOptions options_;
    remote::RemoteModel local_;
    std::unique_ptr<remote::DriveModel> drive_;
    std::thread::id mainThread_;
    View view_ = View::Home;
    View lastMode_ = View::Local;

    std::unique_ptr<net::TcpStream> agent_;
    agent::Hooks hooks_;
    bool inTransfer_ = false;
    Clock::time_point lastRender_{};
    std::string pcName_, pcIp_, lastIp_;

    secure::Identity me_;
    std::vector<remote::KnownPc> pcs_;
    std::future<remote::link::Outcome> worker_;
    remote::link::Plan workerPlan_;
    bool autoRetry_ = false;
    int failures_ = 0;
    Clock::time_point nextRetry_{};
    bool checkResume_ = false;
    Clock::time_point agentMissingSince_{};
    std::string connectError_, lastLogged_;

    int backups_ = 5;
    std::string lang_ = "en";
    bool langPending_ = false;  // choisie ici : à envoyer au PC à la connexion

    std::string cacheContent_;
    std::set<std::string> cachedIds_;
    uint64_t cacheSeen_ = 0;
    Clock::time_point nextCacheCheck_{};
    uint64_t gameBackupsSeen_ = ~uint64_t{0};
    std::map<std::string, int> gameBackups_;
    std::string cartridge_;
    Clock::time_point nextCartridge_{};

    std::deque<std::string> log_;
    uint64_t changes_ = 0;
};

}  // namespace sb::compact
