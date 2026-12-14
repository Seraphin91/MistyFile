#pragma once

// Accueil de MistyFile, commun au PC et à la Switch : logo et nom en haut, deux grandes
// cases au centre (Google Drive, réseau local), version en bas.
// Toujours affiché au lancement ; le curseur part de la dernière case choisie.
// Sur le PC, une seconde page choisit la console (Switch, 3DS / DS) : même mise en page. Les apps
// des consoles n'ont pas ce choix, elles ne s'occupent que de la leur.

#include <array>
#include <string>

#include "platform.hpp"
#include "screens.hpp"

namespace sb::ui {

enum class AppMode { Cloud, Local };

// Nom du mode dans les fichiers de réglages : "cloud" / "local" (inconnu : Local).
const char* modeKey(AppMode mode);
AppMode modeFromKey(const std::string& key);

class Home {
public:
    explicit Home(Platform& platform) : platform_(platform) {}
    ~Home();
    Home(const Home&) = delete;
    Home& operator=(const Home&) = delete;

    void setVersion(const std::string& version) { version_ = version; }
    // Case qui prend le curseur à la prochaine image (la dernière choisie).
    void focus(AppMode mode);

    // Dessine l'accueil. true l'image où une case est choisie (A, clic ou doigt) : chosen.
    bool draw(AppMode& chosen);

    // Dessine le choix de la console pour ce mode (PC). true l'image où une case est choisie ; back :
    // retour à l'accueil demandé.
    bool drawConsoles(AppMode mode, Console& chosen, bool& back);
    void focusConsole(Console console);

    void releaseTextures();

private:
    void beginScreen(const char* id);
    void drawTitle(const ImVec2& min, const ImVec2& max, float logoSize);
    void drawFooter(const ImVec2& min, const ImVec2& max);
    struct Card {
        const char* id;
        Glyph glyph;
        std::string title;
        std::string sub;
        bool focus;  // prend le curseur si un curseur est attendu
    };
    // Une page : logo et nom, ligne d'explication (heading, "" : aucune), deux cases et, si back
    // n'est pas nul, un bouton « Retour ». Renvoie la case choisie, -1 sinon.
    int page(const char* id, const std::string& heading, const std::array<Card, 2>& cards, bool* back);
    bool drawCard(const Card& card, const ImVec2& pos, float size);

    Platform& platform_;
    std::string version_;
    AppMode focusMode_ = AppMode::Local;
    Console focusConsole_ = Console::Switch;
    bool focusPending_ = true;
    ImTextureID logoSmall_ = ImTextureID_Invalid, logoLarge_ = ImTextureID_Invalid;
};

}  // namespace sb::ui
