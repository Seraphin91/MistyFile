#pragma once

// App PC avec interface : le contrôleur (jeux, transferts), le serveur "contrôle"
// pour l'app Switch, et les écrans communs façon Switch.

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

constexpr const char* kAppVersion = "0.9.0";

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
    float textScale() const { return controller_.settings().textScale; }

    // ---- ui::Platform
    bool hasFileDialogs() const override { return true; }
    std::string pickPcFolder(const std::string& initial, const std::string& title) override;
    std::string pickImageFile() override;
    bool openFolder(const std::string& path) override;
    ImTextureID createTexture(int width, int height, const uint8_t* rgba) override;
    void destroyTexture(ImTextureID id) override;

private:
    // Écran affiché : l'accueil, ou l'un des deux modes. Le serveur pour la Switch tourne
    // dans tous les cas : une Switch peut se connecter même si l'accueil est affiché.
    enum class View { Home, Local, Cloud };

    void drawLogPage();
    void drawSettingsExtra();
    void drawFolderRows();
    void drawGooglePage();
    void drawCloudSettingsExtra();
    void drawFirewallHelp();
    void watchFirewall();
    void watchPairing();
    void openMode(ui::AppMode mode);
    void goHome();
    ui::Screens& shownScreens();  // écrans du mode affiché (questions, fermeture)

    HWND hwnd_ = nullptr;
    ID3D11Device* device_ = nullptr;
    AppOptions options_;
    pc::Controller controller_;
    pc::ControlServer control_;
    std::unique_ptr<pc::CloudModel> cloud_;  // mode Google Drive : mêmes jeux, avec Google Drive
    std::unique_ptr<ui::Screens> screens_;
    std::unique_ptr<ui::Screens> cloudScreens_;
    std::unique_ptr<ui::Home> home_;
    View view_ = View::Home;
    bool started_ = false;
    bool closeConfirmed_ = false;
    std::string controlError_;
    std::shared_ptr<pc::PairingRequest> shownPairing_;
    int shownTries_ = 0;
    // Pare-feu Windows : vérifié en mode local tant que la Switch n'est pas connectée (hors du
    // thread de l'interface) ; « Autoriser » attend la fin de l'instance en administrateur.
    firewall::State firewall_ = firewall::State::Unknown;
    std::chrono::steady_clock::time_point firewallNext_{};
    std::future<firewall::State> firewallCheck_;
    std::future<std::string> firewallAllow_;  // erreur ("" : fait)
};

}  // namespace sb::gui
