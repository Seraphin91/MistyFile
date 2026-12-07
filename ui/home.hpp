#pragma once

// Accueil de MistyFile, commun au PC et à la Switch : logo et nom en haut, deux grandes
// cases au centre (Google Drive, réseau local), version en bas.
// Toujours affiché au lancement ; le curseur part de la dernière case choisie.

#include <string>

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
    // Mode Google Drive pas encore prêt : page d'attente. true : retour à l'accueil.
    bool drawCloudSoon();

    void releaseTextures();

private:
    void beginScreen(const char* id);
    void drawTitle(const ImVec2& min, const ImVec2& max, float logoSize);
    void drawFooter(const ImVec2& min, const ImVec2& max);
    bool card(const char* id, AppMode mode, Glyph glyph, const std::string& title, const std::string& sub,
              const ImVec2& pos, float size);

    Platform& platform_;
    std::string version_;
    AppMode focusMode_ = AppMode::Local;
    bool focusPending_ = true;
    bool backFocus_ = true;  // page d'attente : le bouton Retour prend le curseur
    ImTextureID logoSmall_ = ImTextureID_Invalid, logoLarge_ = ImTextureID_Invalid;
};

}  // namespace sb::ui
