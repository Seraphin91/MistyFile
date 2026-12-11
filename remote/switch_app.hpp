#pragma once

// App Switch, sans ce qui dépend de la console (écran, manette, services) :
//  - première fois : on demande l'adresse IP du PC, le PC affiche un code, on le tape ici ;
//  - ensuite : connexion automatique au PC associé (dernière IP, sinon recherche sur le
//    réseau), et reconnexion toute seule si la liaison est coupée. On reste associé tant
//    que le PC ne déconnecte pas cette Switch (dans ses paramètres) ;
//  - connexion "agent" : répond aux requêtes du PC (lecture / écriture des saves) ;
//  - connexion "contrôle" + écrans communs : on pilote tout depuis la Switch ;
//  - hors ligne : le dernier état connu (jeux, états, dates, images) reste affiché, relu
//    depuis la carte SD (offline.txt et icon_<jeu>.rgba dans le dossier de l'app).
// Les connexions se font dans un thread à part : l'écran reste fluide pendant l'attente.
// La vraie app (switch/source/main.cpp) et les tests sur PC l'utilisent.

#include <chrono>
#include <deque>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "agent.hpp"
#include "drive_model.hpp"
#include "net.hpp"
#include "home.hpp"
#include "remote_model.hpp"
#include "screens.hpp"
#include "secure.hpp"

namespace sb::remote {

// Ce que la console (ou le test) fournit.
class SwitchHost : public ui::Platform {
public:
    virtual agent::Backend& backend() = 0;
    virtual std::string deviceName() = 0;
    // Petits fichiers de l'app (dernière IP, identité de la console, PC associés).
    virtual std::string loadText(const std::string& name) = 0;
    virtual bool saveText(const std::string& name, const std::string& text) = 0;
    virtual bool removeFile(const std::string& name) {
        (void)name;
        return false;
    }
    // Adresses où chercher le PC (diffusion générale et diffusion du réseau local).
    virtual std::vector<std::string> broadcastTargets() = 0;
    // Clavier numérique pour l'adresse IP ; false si annulé.
    virtual bool askIp(const std::string& initial, std::string& out) = 0;
    // Clavier numérique pour le code d'association affiché sur le PC ; false si annulé.
    virtual bool askCode(const std::string& header, const std::string& guide, std::string& out) = 0;
    // Dessine une image complète (pendant les transferts, qui bloquent la boucle principale).
    virtual void renderFrame() = 0;
    virtual void setKeepAwake(bool on) { (void)on; }
    // Copies de sécurité gardées par jeu sur la Switch (0 : aucune).
    virtual void setBackupsToKeep(int n) { (void)n; }
    // Jeux qui ont leur propre nombre de copies : emplacement (Location::key()) -> nombre.
    virtual void setGameBackups(const std::map<std::string, int>& byLocation) { (void)byLocation; }
    // Dossier des fichiers de passage du mode Google Drive (zips), qui existe et ne contient
    // que les nôtres ; "" : indisponible.
    virtual std::string tempDir() { return ""; }
    // Secret propre à la console (jamais écrit sur la carte SD), pour chiffrer le compte Google ;
    // false : indisponible (le compte n'est alors pas gardé).
    virtual bool deviceSecret(std::string& out) {
        (void)out;
        return false;
    }
};

struct SwitchAppOptions {
    proto::Ports ports;
    std::string version;
    int connectTimeoutMs = 1500;
    int discoveryMs = 2500;
    bool autoConnect = true;  // se connecte tout seul (et demande l'IP la première fois)
    int retryMs = 3000;       // délai entre deux essais de reconnexion
    bool home = true;         // accueil au lancement (choix du mode) ; false : mode local direct (tests)
    std::shared_ptr<http::Client> http;  // HTTPS du mode Google Drive (console : service TLS ; tests : faux Google)
    google::ClientId googleClient;       // vide : celui compilé dans l'app (google_client.txt)
};

// PC associé à cette Switch.
struct KnownPc {
    std::string id;
    std::string name;
    std::string ip;
    crypto::Key key{};
};

class SwitchApp {
public:
    SwitchApp(SwitchHost& host, const SwitchAppOptions& options);
    ~SwitchApp();
    SwitchApp(const SwitchApp&) = delete;
    SwitchApp& operator=(const SwitchApp&) = delete;

    // Pages propres à la console (ex. restauration des copies de sécurité), avant start().
    void addPage(ui::ExtraPage page) { hostPages_.push_back(std::move(page)); }
    // false si l'identité de la console n'a pas pu être créée (aléa indisponible).
    bool start();

    // Hors de l'image ImGui : connexion, saisie du code, requêtes du PC.
    void update();
    // Dans l'image ImGui (entre NewFrame et Render).
    void draw();

    bool connected() const { return agent_ != nullptr && model_.attached(); }
    bool connecting() const { return worker_.valid(); }
    bool transferring() const { return inTransfer_; }
    // Une copie est en cours (avec le PC, ou avec Google Drive) : on demande avant de quitter.
    bool copying() const;
    // Accès direct au backend de la console (restauration d'une copie de sécurité) : false si une
    // copie avec Google Drive l'utilise en ce moment (lock le garde sinon).
    bool backendFree(std::unique_lock<std::mutex>& lock);
    // Ferme la connexion (en quittant l'app) ; elle sera rouverte toute seule si on continue.
    void disconnect(const std::string& why = "");
    // Retour de veille ou du menu HOME : la liaison a pu mourir sans prévenir.
    void onResume();
    void log(const std::string& text);

    // Barre d'avancement d'une copie sur la Switch (redessine l'écran de temps en temps).
    Progress progressFor(const std::string& label);

    RemoteModel& model() { return model_; }
    // Écrans affichés : ceux du mode Google Drive ou ceux du mode local.
    ui::Screens& screens() { return view_ == View::Cloud ? *driveScreens_ : *screens_; }
    DriveModel& drive() { return *drive_; }
    bool cloudMode() const { return view_ == View::Cloud; }
    // Écran affiché : l'accueil (choix du mode), ou un mode. On ne se connecte au PC qu'en mode local.
    bool atHome() const { return view_ == View::Home; }
    bool localMode() const { return view_ == View::Local; }
    void chooseMode(ui::AppMode mode);  // comme une case choisie à l'accueil
    void goHome();                      // comme l'entrée « Accueil » (coupe la connexion au PC)
    const secure::Identity& identity() const { return me_; }
    const std::vector<KnownPc>& knownPcs() const { return pcs_; }
    const std::string& lastError() const { return connectError_; }

    // Tests : connexion à cette adresse, sans thread (le code est demandé à host.askCode).
    bool connectNow(const std::string& ip, std::string& err);

private:
    enum class View { Home, Local, Cloud };

    // Une tentative de connexion, préparée sur le thread principal et faite dans un autre.
    struct Plan {
        std::vector<std::string> ips;  // essayées dans l'ordre
        bool discover = false;         // puis recherche sur le réseau
        bool allowPairing = false;     // PC inconnu : on demande un code (sinon : échec)
        bool manual = false;           // demandée par l'utilisateur
    };
    struct Outcome {
        enum class Kind { Connected, NeedCode, Forgotten, Failed } kind = Kind::Failed;
        std::unique_ptr<net::TcpStream> agent, control;
        std::unique_ptr<secure::Pairing> pairing;
        secure::Identity server;
        std::string ip, error;
        std::vector<std::string> log;
    };
    struct Snapshot {  // copie pour le thread de connexion
        secure::Identity me;
        std::vector<KnownPc> pcs;
        SwitchAppOptions options;
        std::vector<std::string> broadcast;
        ~Snapshot();
    };

    static Outcome attempt(const Plan& plan, const Snapshot& snap);
    void launch(const Plan& plan);
    void handle(Outcome outcome, const Plan& plan);
    void enterCode(Outcome& outcome);
    Plan autoPlan() const;
    void askIpAndConnect();
    void enterLocal();
    void enterCloud();
    void setLanguage(const std::string& code);
    std::string ipPrefill();
    void drawConnectPage();
    void drawSwitchSettings(ui::Screens& screens);
    void loadSwitchSettings();
    void saveSwitchSettings();
    void setSwitchBackups(int n);
    void setSounds(bool on);
    void syncGameBackups();
    std::map<std::string, int> localGameBackups() const;
    void syncLanguage();
    void loadCache();
    void saveCache(bool force);
    void drawLogPage();

    // Identité et PC associés
    void loadIdentity();
    void loadPcs();
    void savePcs();
    bool findPcKey(const std::string& id, crypto::Key& key) const;
    void rememberPc(const KnownPc& pc);
    void forgetPc(const std::string& id);

    SwitchHost& host_;
    SwitchAppOptions options_;
    RemoteModel model_;
    std::unique_ptr<ui::Screens> screens_;
    std::unique_ptr<DriveModel> drive_;            // mode Google Drive (démarré à la première visite)
    std::unique_ptr<ui::Screens> driveScreens_;
    std::thread::id mainThread_;
    std::unique_ptr<ui::Home> home_;
    View view_ = View::Home;
    std::string homeMode_ = "local";  // dernière case choisie à l'accueil (le curseur y revient)
    bool homeRequested_ = false;      // retour à l'accueil demandé pendant l'image (fait par update)
    std::vector<ui::ExtraPage> hostPages_;
    std::unique_ptr<net::TcpStream> agent_;
    std::string pcName_;
    std::string pcIp_;
    std::string lastIp_;
    agent::Hooks hooks_;
    bool inTransfer_ = false;
    std::chrono::steady_clock::time_point lastRender_{};

    secure::Identity me_;
    std::vector<KnownPc> pcs_;

    std::future<Outcome> worker_;
    Plan workerPlan_;
    bool autoRetry_ = false;  // un PC associé : on s'y reconnecte tout seul
    int failures_ = 0;
    std::chrono::steady_clock::time_point nextRetry_{};
    bool askIpPending_ = false;  // saisie de l'IP demandée (faite hors de l'image ImGui)
    int switchBackups_ = 5;      // copies de sécurité gardées par jeu sur la Switch (0 : aucune)
    bool sounds_ = true;         // sons de l'interface
    std::string lang_ = "en";    // langue de l'app (anglais à la première installation)
    bool langPending_ = false;   // choisie sur la Switch : à envoyer au PC à la connexion
    std::string cacheContent_;   // dernier état écrit sur la carte SD (sans la date)
    std::set<std::string> cachedIds_;  // jeux de ce cache (pour effacer les images des jeux retirés)
    uint64_t cacheSeen_ = 0;
    uint64_t gameBackupsSeen_ = ~uint64_t{0};   // état des jeux déjà lu pour les copies par jeu
    std::map<std::string, int> gameBackups_;    // dernier envoi à la console
    std::chrono::steady_clock::time_point nextCacheCheck_{};
    bool checkResume_ = false;   // vérifier la liaison à la prochaine mise à jour
    std::chrono::steady_clock::time_point agentMissingSince_{};  // le PC ne voit plus la liaison de transfert
    int frames_ = 0;  // images dessinées depuis l'entrée dans le mode local
    std::string connectError_;
    std::string lastLogged_;  // dernière erreur écrite au journal (pas de répétition)
    std::deque<std::string> log_;
};

}  // namespace sb::remote
