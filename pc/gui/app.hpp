#pragma once

// App PC avec interface. Une partie par console (Switch, 3DS / DS), chacune avec son contrôleur
// (jeux et transferts du mode local), son serveur "contrôle" pour l'app de la console et ses
// écrans ; le mode Google Drive est commun (un seul compte), et montre les jeux de la partie ouverte.

#include <array>
#include <chrono>
#include <future>
#include <memory>
#include <string>

#include "cloud_model.hpp"
#include "control_server.hpp"
#include "controller.hpp"
#include "firewall_win.hpp"
#include "home.hpp"
#include "screens.hpp"
#include "win_dialogs.hpp"

struct ID3D11Device;
struct ImFont;

namespace sb::gui {

constexpr const char* kAppVersion = "1.1.0";

struct AppOptions {
    bool localOnly = false;  // n'écoute que 127.0.0.1 (tests avec la fausse Switch)
};

class App : public ui::Platform {
public:
    App() = default;
    ~App() override;

    bool init(HWND hwnd, ID3D11Device* device, const AppOptions& options, std::string& err);
    void shutdown();

    void tick();   // à chaque tour de boucle, même fenêtre réduite
    void frame();  // dessine une image (entre NewFrame et Render)

    // Fermeture demandée : true si on peut fermer tout de suite, sinon une
    // confirmation s'affiche (transfert en cours).
    bool requestClose();
    bool closeConfirmed() const { return closeConfirmed_; }
    bool isActive() const;  // transfert en cours : on redessine en continu
    float textScale() const { return main().settings().textScale; }

    // ---- ui::Platform
    bool hasFileDialogs() const override { return true; }
    std::string pickPcFolder(const std::string& initial, const std::string& title) override;
    std::string pickImageFile() override;
    std::string pickSaveFile(const std::string& initial, const std::string& suggestion, const std::string& title) override;
    std::string emulatorSaveDir(const std::string& titleId) override;
    bool openFolder(const std::string& path) override;
    ImTextureID createTexture(int width, int height, const uint8_t* rgba) override;
    void destroyTexture(ImTextureID id) override;

private:
    // Écran affiché : l'accueil (le mode), le choix de la console, ou la partie choisie dans ce
    // mode. Les serveurs pour les consoles tournent dans tous les cas : une console peut se
    // connecter quel que soit l'écran affiché.
    enum class View { Home, Consoles, Local, Cloud };

    struct Part {
        Console console = Console::Switch;
        pc::Controller controller;
        pc::ControlServer control;
        bool started = false;
        std::string startError;    // mode local de cette console indisponible
        std::string controlError;  // commandes depuis la console indisponibles
        std::unique_ptr<ui::Screens> local;
        std::unique_ptr<ui::Screens> cloud;
        std::shared_ptr<pc::PairingRequest> shownPairing;
        int shownTries = 0;
    };
    // Réglages de l'app, les mêmes dans les deux parties.
    struct Shared {
        std::string pcName, language;
        int backups = 0;
        float textScale = 1.0f;
        bool operator==(const Shared& o) const {
            return pcName == o.pcName && language == o.language && backups == o.backups && textScale == o.textScale;
        }
    };

    bool startPart(Console console, const AppOptions& options, const std::function<void()>& wake, std::string& err);
    void makeScreens(Part& part);
    void shareSettings();
    static Shared sharedOf(const Part& part);
    static void applyShared(Part& part, const Shared& shared);

    void drawLogPage(const pc::Controller& controller);
    void drawSettingsExtra(Part& part);
    void drawFolderRows(const pc::Controller& controller);
    void drawGooglePage(Part& part);
    void drawCloudSettingsExtra(Part& part);
    void drawFirewallHelp();
    void watchFirewall();
    void watchPairing(Part& part);
    void openConsole(Console console);
    void goHome();
    Part& part(Console c) { return parts_[c == Console::N3ds ? 1 : 0]; }
    const pc::Controller& main() const { return parts_[0].controller; }  // réglages de l'app
    pc::Controller& main() { return parts_[0].controller; }
    ui::Screens& shownScreens();  // écrans du mode affiché (questions, fermeture)

    HWND hwnd_ = nullptr;
    ID3D11Device* device_ = nullptr;
    AppOptions options_;
    std::array<Part, 2> parts_;              // Switch, puis 3DS / DS
    std::unique_ptr<pc::CloudModel> cloud_;  // mode Google Drive, pour les deux parties
    std::unique_ptr<ui::Home> home_;
    View view_ = View::Home;
    ui::AppMode mode_ = ui::AppMode::Local;  // mode choisi à l'accueil
    Console console_ = Console::Switch;      // partie ouverte (View::Local et View::Cloud)
    Shared shared_;
    bool closeConfirmed_ = false;
    // Pare-feu Windows : vérifié en mode local tant que la console n'est pas connectée (hors du
    // thread de l'interface) ; « Autoriser » attend la fin de l'instance en administrateur.
    firewall::State firewall_ = firewall::State::Unknown;
    std::chrono::steady_clock::time_point firewallNext_{};
    std::future<firewall::State> firewallCheck_;
    std::future<std::string> firewallAllow_;  // erreur ("" : fait)
};

}  // namespace sb::gui
