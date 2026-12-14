#pragma once

// Cœur de l'app PC, sans interface : liste des jeux, état de chaque save, travaux
// (vérifier, envoyer, récupérer), images des jeux et réglages.
// L'interface du PC l'utilise directement ; l'app Switch l'utilise à distance
// (ControlServer). Tout se passe sur le thread de l'interface : les autres threads
// passent par invoke().

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "config.hpp"
#include "engine.hpp"
#include "icons.hpp"
#include "model.hpp"
#include "pairings.hpp"
#include "secure.hpp"
#include "sync.hpp"
#include "ui_model.hpp"

namespace sb::pc {

// Demande d'association d'une Switch : le PC affiche un code, l'utilisateur le tape sur la Switch.
struct PairingRequest {
    std::string switchId;
    std::string switchName;
    std::string ip;
    std::string code;                 // 6 chiffres, affiché sur le PC
    std::chrono::steady_clock::time_point expires;
    std::atomic<int> triesLeft{3};    // essais restants pour ce code
    std::atomic<int> decision{-1};    // 0 : refusée sur le PC (bouton Refuser)
    std::atomic<bool> finished{false};
    std::atomic<bool> success{false};
    std::string why;                  // si échec (écrit avant finished)
};

// Un contrôleur par console : jeux, réglages, association et ports à part. Les parties Switch et
// 3DS de l'app PC marchent en même temps sans se toucher.
struct ControllerOptions {
    bool localOnly = false;          // n'écoute que 127.0.0.1 (tests)
    Console console = Console::Switch;
    proto::Ports ports;              // 3DS : proto::Ports::forConsole(Console::N3ds)
    std::filesystem::path dataDir;   // vide : %APPDATA%\MistyFile (3DS : %APPDATA%\MistyFile\3ds)
    bool setLanguage = true;         // applique sa langue à l'app (un seul contrôleur le fait)
    std::function<void()> wake;      // réveille le thread de l'interface (appelée depuis un autre thread)
    // Après 3 codes faux, plus d'association pendant ce délai (doublé à chaque fois, 32 fois au plus).
    std::chrono::milliseconds pairingLockout{30000};
};

// Fichiers ajoutés aux dossiers dans le navigateur de dossiers des consoles (listPcRows).
enum class PcFiles { None, Images, Saves };

class Controller : public ui::Model {
public:
    Controller() = default;
    ~Controller() override;
    Controller(const Controller&) = delete;
    Controller& operator=(const Controller&) = delete;

    bool start(const ControllerOptions& options, std::string& err);
    void stop();  // arrête le réseau et enregistre la configuration

    // Thread de l'interface, plusieurs fois par seconde.
    void tick();
    // Depuis un autre thread : exécute fn sur le thread de l'interface et attend la fin.
    // Si le délai est dépassé, fn peut encore s'exécuter plus tard (ne rien capturer par référence).
    bool invoke(std::function<void()> fn, int timeoutMs = 5000);

    // ---- ui::Model
    bool online() const override { return status_.switchConnected; }
    const model::Status& status() const override { return status_; }
    const model::Settings& settings() const override { return settings_; }
    const std::vector<model::GameInfo>& games() const override { return games_; }
    void sync(const std::string& id, model::SyncMode mode) override;
    void syncAll(model::SyncMode mode) override;
    void check(const std::string& id) override;
    void checkAll() override;
    std::string addGame(const model::NewGame& game, std::string& err) override;
    bool updateGame(const std::string& id, const std::string& key, const std::vector<std::string>& values,
                    std::string& err) override;
    void removeGame(const std::string& id) override;
    bool setSettings(const model::Settings& settings, std::string& err) override;
    void setIcon(const std::string& id, const std::string& source, const std::string& value) override;
    const ui::IconImage* icon(const std::string& id) override { return findIcon(id); }
    const ui::IconImage* findIcon(const std::string& id) const;
    void listSd(const std::string& path, ui::RowsCallback cb) override;
    void listProfiles(ui::RowsCallback cb) override;
    void listTitles(const std::string& userId, ui::RowsCallback cb) override;
    void listApps(ui::RowsCallback cb) override;
    void listPc(const std::string& path, bool withImages, ui::RowsCallback cb) override;

    // ---- Propre au PC
    const std::deque<std::string>& log() const { return log_; }
    void addLog(const std::string& text);
    bool working() const;  // transfert en cours ou en attente
    std::filesystem::path backupDirFor(const std::string& id) const;
    const std::filesystem::path& dataDir() const { return dataDir_; }
    // Dernier mode choisi à l'accueil ("local" ou "cloud") : le curseur y revient.
    const std::string& homeMode() const { return cfg_.app.homeMode; }
    void setHomeMode(const std::string& mode);
    Console homeConsole() const { return cfg_.app.homeConsole; }  // dernière console choisie ensuite
    void setHomeConsole(Console console);
    Console console() const { return options_.console; }
    const char* consoleName() const { return sb::consoleName(options_.console); }
    const std::filesystem::path& backupRoot() const { return backupRoot_; }
    bool localOnly() const { return options_.localOnly; }
    const proto::Ports& ports() const { return options_.ports; }

    // Jeux du mode local, en lecture seule (thread de l'interface) : le mode Google Drive a sa
    // propre liste ; il peut seulement y copier un de ces jeux et emprunter son image.
    const Config& config() const { return cfg_; }

    // Dossiers du PC, pour la Switch : path vide = raccourcis (Bureau, Documents...) et disques.
    // Lignes [nom, chemin complet, "place" / "drive" / "dir"]. Utilisable depuis n'importe quel thread.
    // Images (PNG, JPG, BMP, GIF) du dossier : type "image" ; saves de jeux DS (.sav) : type "save".
    static bool listPcRows(const std::string& path, PcFiles files, ui::Rows& rows, std::string& err);

    // ---- Association des Switch (voir secure.hpp)
    secure::Identity identity() const;  // n'importe quel thread
    EngineStatus engineStatus() const { return engine_.status(); }
    bool pairingKey(const std::string& switchId, crypto::Key& key) const;
    std::vector<PairedSwitch> pairedSwitches() const { return pairings_.list(); }
    // Déconnecte une Switch : elle est oubliée et ses connexions sont coupées. Pour revenir,
    // elle devra taper un nouveau code.
    void forgetSwitch(const std::string& switchId);
    // Thread "contrôle" : nouvelle demande avec son code (nullptr si une autre attend déjà, ou si
    // l'association est bloquée après des codes faux ; why dit pourquoi).
    // Le code reste le même pendant 5 minutes, quelle que soit la Switch qui demande, avec ses
    // essais restants : se reconnecter ou changer d'identité ne redonne pas d'essais.
    std::shared_ptr<PairingRequest> requestPairing(const std::string& switchId, const std::string& name,
                                                   const std::string& ip, std::string* why = nullptr);
    // Thread "contrôle" : mauvais code tapé ; renvoie les essais restants (0 : code abandonné).
    // lockedSeconds : durée du blocage si le code est abandonné.
    int pairingCodeWrong(const std::shared_ptr<PairingRequest>& request, long long* lockedSeconds = nullptr);
    // Thread "contrôle" : fin de la demande (clé enregistrée si ok).
    void finishPairing(const std::shared_ptr<PairingRequest>& request, bool ok, const crypto::Key& key,
                       const std::string& why);
    std::shared_ptr<PairingRequest> pendingPairing() const;
    void answerPairing(bool accept);  // thread de l'interface
    void logAsync(const std::string& text) { engine_.log(text); }  // n'importe quel thread

    // Dernier état complet (lignes [état], [réglages], puis les jeux), lisible depuis n'importe quel
    // thread : la Switch le demande souvent, sans attendre le thread de l'interface.
    std::shared_ptr<const ui::Rows> publishedState(uint64_t& revision) const;

private:
    using Mode = model::SyncMode;

    struct Snapshot {
        bool pcKnown = false;
        LocalInfo pc;
        std::string pcError;
        bool swKnown = false;
        agent::SaveInfo sw;
        std::string swError;
        bool swBusy = false;
    };

    struct Invocation {
        std::function<void()> fn;
        std::shared_ptr<std::promise<void>> done;
    };

    void touch() { dirty_ = true; }
    void rebuild();
    void later(std::function<void()> fn);
    void saveConfig();
    void gameChanged(const std::string& id);
    void syncGame(const std::string& id, Mode mode);
    bool configuredForSync(const GameConfig& game) const;
    void agentList(const std::string& label, proto::Op op, std::vector<std::string> args, ui::RowsCallback cb);

    // Images
    std::filesystem::path iconFile(const std::string& id) const;
    void loadIcons();
    void storeIcon(const std::string& id, const Image& image, const std::string& source);
    void fetchIcon(const std::string& id, const std::string& kind, const std::string& arg, const std::string& source);
    void autoIcon(const std::string& id);
    void setIconSource(const std::string& id, const std::string& source);

    // Thread réseau
    static Snapshot takeSnapshot(JobContext& ctx, const GameConfig& game);
    void runSync(JobContext& ctx, const GameConfig& game, const std::filesystem::path& backupDir, int keep, Mode mode);

    // Retour sur le thread de l'interface
    void applySnapshot(const std::string& id, const Snapshot& snap);
    void finishJob(const std::string& id, bool ok, const std::string& message);
    void recordSync(const std::string& id, const std::string& hash, const std::string& from);

    ControllerOptions options_;
    bool started_ = false;
    std::filesystem::path dataDir_;
    std::filesystem::path configFile_;
    std::filesystem::path backupRoot_;
    std::filesystem::path iconDir_;
    Config cfg_;
    Engine engine_;
    std::map<std::string, GameState> states_;
    std::map<std::string, ui::IconImage> icons_;

    model::Status status_;
    model::Settings settings_;
    std::vector<model::GameInfo> games_;
    bool dirty_ = true;
    uint64_t revision_ = 0;

    std::deque<std::string> log_;
    uint64_t seenConnection_ = 0;
    bool wasConnected_ = false;

    PairingStore pairings_;
    mutable std::mutex pairingMutex_;
    std::shared_ptr<PairingRequest> pendingPairing_;
    struct CodeSlot {
        std::string code;
        std::chrono::steady_clock::time_point expires;
        int triesLeft = 0;
    } codeSlot_;  // sous pairingMutex_
    // Codes faux d'affilée (toutes Switch confondues) et blocage qui en découle ; sous pairingMutex_.
    int wrongStreak_ = 0;
    std::chrono::steady_clock::time_point lastWrong_, lockedUntil_;

    mutable std::mutex publishMutex_;
    std::shared_ptr<const ui::Rows> published_;
    uint64_t publishedRevision_ = 0;

    std::vector<std::function<void()>> later_;
    std::mutex invokeMutex_;
    std::vector<Invocation> invocations_;
};

}  // namespace sb::pc
