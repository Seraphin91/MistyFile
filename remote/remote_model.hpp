#pragma once

// Modèle de l'app Switch : copie de l'état du PC, tenue à jour par la connexion
// "contrôle", et accès direct à cette Switch (carte SD, profils, jeux installés)
// pour les listes de choix. Les actions (envoyer, ajouter un jeu...) sont des
// requêtes au PC, qui fait le travail.
// Hors ligne (PC éteint ou absent), le modèle garde le dernier état connu : jeux, états,
// dates, réglages et images, relus depuis la carte SD au lancement (voir exportCache).

#include <chrono>
#include <ctime>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "agent.hpp"
#include "net.hpp"
#include "ui_model.hpp"

namespace sb::remote {

class RemoteModel : public ui::Model {
public:
    explicit RemoteModel(agent::Backend& local) : local_(local) {}

    void attach(std::unique_ptr<net::TcpStream> control);
    void detach();
    bool attached() const { return conn_ != nullptr; }
    // Vérifie vite que le PC répond encore (au retour de veille) ; sinon, coupure.
    bool checkAlive(int timeoutMs);
    // Vrai une fois après une coupure détectée par le modèle.
    bool takeLost() {
        const bool lost = lost_;
        lost_ = false;
        return lost;
    }

    // Une fois par image : rappels en attente, état du PC, images.
    void service();

    // Transfert en cours sur cette Switch (affiché en bas de l'écran).
    void setLocalActivity(bool busy, const std::string& text, uint64_t done, uint64_t total);

    std::function<void(const std::string&)> onLog;

    // ---- Hors ligne : dernier état connu
    // Texte du cache (réglages + jeux, sans les états passagers) ; contentOnly : sans la date.
    std::string exportCache(bool contentOnly = false) const;
    // Au lancement (pas encore connecté) ; false si le texte n'est pas un cache valide.
    bool importCache(const std::string& text);
    bool hasState() const { return lastContact_ != 0; }  // un état du PC (reçu ou relu)
    uint64_t stateVersion() const { return stateVersion_; }  // change à chaque nouvel état reçu
    // Images : gardées en 128 x 128 au plus ; saveIcon à chaque nouvelle image reçue du PC,
    // loadIcon pour une image pas encore en mémoire (une fois par jeu).
    std::function<void(const std::string& id, const ui::IconImage& image)> saveIcon;
    std::function<bool(const std::string& id, ui::IconImage& image)> loadIcon;
    static std::string encodeIcon(const ui::IconImage& image);
    static bool decodeIcon(const std::string& data, ui::IconImage& image);

    // ---- ui::Model
    bool online() const override { return conn_ != nullptr && haveState_; }
    const model::Status& status() const override { return shown_; }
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
    const ui::IconImage* icon(const std::string& id) override;
    void listSd(const std::string& path, ui::RowsCallback cb) override;
    void listProfiles(ui::RowsCallback cb) override;
    void listTitles(const std::string& userId, ui::RowsCallback cb) override;
    void listApps(ui::RowsCallback cb) override;
    void listPc(const std::string& path, bool withImages, ui::RowsCallback cb) override;
    std::string offlineSince() const override;
    // Dossier du PC ; files : "" dossiers seulement, "images", "saves" (fichiers .sav, type "save").
    void listPcFiles(const std::string& path, const std::string& files, ui::RowsCallback cb);

private:
    using Clock = std::chrono::steady_clock;

    bool call(proto::Op op, const std::vector<std::string>& args, proto::Response& r, std::string& err,
              std::string* blob = nullptr);
    void simple(proto::Op op, const std::vector<std::string>& args);
    bool pollState();
    void updateShown();
    void remember(const std::vector<model::GameInfo>& games);
    void defer(std::function<void()> fn) { deferred_.push_back(std::move(fn)); }
    void fail(const std::string& why);
    void log(const std::string& text) {
        if (onLog) onLog(text);
    }

    agent::Backend& local_;
    std::unique_ptr<net::TcpStream> conn_;
    bool haveState_ = false;
    bool lost_ = false;
    model::Status status_;  // reçu du PC
    model::Status shown_;   // + transfert local
    model::Settings settings_;
    std::vector<model::GameInfo> games_;
    // Dernier état utile de chaque jeu (gardé hors ligne) : un état « inconnu » reçu du PC
    // (Switch pas encore vue, vérification en cours, PC qui se ferme) n'efface pas ce qu'on savait.
    std::vector<model::GameInfo> known_;
    Clock::time_point nextPoll_{};

    bool localBusy_ = false;
    std::string localText_;
    uint64_t localDone_ = 0, localTotal_ = 0;

    std::map<std::string, ui::IconImage> icons_;
    std::set<std::string> wanted_;
    std::map<std::string, uint32_t> iconTried_;  // id -> version déjà demandée sans succès
    std::set<std::string> iconLoaded_;           // images déjà cherchées sur la carte SD
    std::time_t lastContact_ = 0;                // dernier état reçu avec la Switch vue par le PC (0 : aucun)
    uint64_t stateVersion_ = 0;
    std::vector<std::function<void()>> deferred_;
};

}  // namespace sb::remote
