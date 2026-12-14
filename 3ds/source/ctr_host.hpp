#pragma once

// Ce que la 3DS fournit à l'app (compact/console_app) : services de la console, réseau, petits
// fichiers de la carte SD, claviers.

#include <3ds.h>

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "backend.hpp"
#include "console_app.hpp"

namespace ctr {

// Réseau de la console. Les connexions ne survivent pas toujours à la veille : il est alors
// redémarré, dès que plus rien ne l'utilise.
class Network {
public:
    ~Network() { stop(); }
    // Rien de réglé pour toute la console (pas de ndm:u) : un réglage resté après l'app empêcherait
    // le menu HOME de fermer la suivante.
    void start() { open(); }
    void poll(bool idle);  // à chaque tour : nouvel essai s'il n'a pas pu démarrer
    void restart() { stale_ = true; }
    static bool connected();  // Wi-Fi

private:
    bool open();
    void stop();

    u32* buffer_ = nullptr;
    bool ready_ = false, stale_ = false;
    u64 nextTry_ = 0;
};

// Services ouverts au lancement et fermés à la fin.
class Services {
public:
    ~Services();
    bool start(std::string& err);
    int language() const { return language_; }  // langue de la console (CFG_Language)
    std::string deviceName() const;             // « 3DS de ... »

private:
    bool am_ = false, cfg_ = false, ac_ = false, ssl_ = false;
    int language_ = 1;
};

class CtrHost : public sb::compact::Host {
public:
    CtrHost(CtrBackend& backend, std::string name) : backend_(backend), name_(std::move(name)) {}

    sb::agent::Backend& backend() override { return backend_; }
    std::string deviceName() override { return name_; }
    std::string loadText(const std::string& name) override;
    bool saveText(const std::string& name, const std::string& text) override;
    bool removeFile(const std::string& name) override;
    std::vector<std::string> broadcastTargets() override;
    bool askIp(const std::string& initial, std::string& out) override;
    bool askCode(const std::string& header, const std::string& guide, std::string& out) override;
    bool keyboard(const std::string& title, const std::string& initial, std::string& out) override;
    void renderFrame() override {
        if (onFrame) onFrame();
    }
    // Sans effet : une 3DS ne s'endort que si on la ferme. Elle se reconnecte au réveil.
    void setKeepAwake(bool) override {}
    void setBackupsToKeep(int n) override { backend_.setBackupsToKeep(n); }
    void setGameBackups(const std::map<std::string, int>& byLocation) override { backend_.setGameBackups(byLocation); }
    std::string tempDir() override;
    bool deviceSecret(std::string& out) override;
    std::vector<BackupSet> listBackups() override { return backend_.listBackups(); }
    bool restoreBackup(const BackupSet& set, const std::string& copy, std::string& note, std::string& err) override {
        return backend_.restoreBackup(set, copy, note, err);
    }
    std::vector<std::string> ndsFolders() override;
    std::string networkProblem() override;
    std::string cartridge() override { return backend_.cartridge(); }
    bool gameIcon(const sb::agent::Location& loc, sb::ui::IconImage& out) override;

    std::function<void()> onFrame;  // dessine une image complète
    // Écran du haut pendant une saisie : ce qu'il faut entrer.
    std::function<void(const std::string& title, const std::string& text)> onPrompt;

private:
    bool input(SwkbdState& kbd, const std::string& title, const std::string& text, size_t bytes, std::string& out);

    CtrBackend& backend_;
    std::string name_;
    bool tempReady_ = false;
};

}  // namespace ctr
