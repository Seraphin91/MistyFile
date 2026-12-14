#pragma once

// Écrans de MistyFile, communs au PC et à la Switch :
//   - en haut : titre et état de la connexion ;
//   - à gauche : "Tous les jeux", les jeux avec leur image, "Ajouter un jeu",
//     "Paramètres" et les pages propres à l'app (journal...) ;
//   - à droite : la page de l'entrée choisie (et ses sous-pages) ;
//   - en bas : version, transfert en cours, boutons de la manette.
// Les textes s'adaptent à l'appareil : sur la Switch, "Envoyer" va vers le PC.

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "i18n.hpp"
#include "imgui.h"
#include "texts.hpp"
#include "ui_model.hpp"
#include "widgets.hpp"

struct ImGuiWindow;  // imgui_internal.h

namespace sb::ui {

// Ce que l'app autour des écrans sait faire.
class Platform {
public:
    virtual ~Platform() = default;

    // Clavier de la console (Switch) : bloquant ; false si annulé.
    // Sans clavier (PC), les écrans affichent leur propre fenêtre de saisie.
    virtual bool hasKeyboard() const { return false; }
    virtual bool keyboard(const std::string& title, const std::string& initial, std::string& out) {
        (void)title;
        (void)initial;
        (void)out;
        return false;
    }
    // Fenêtres Windows (PC seulement). Renvoient "" si annulé ou impossible.
    virtual bool hasFileDialogs() const { return false; }
    virtual std::string pickPcFolder(const std::string& initial, const std::string& title) {
        (void)initial;
        (void)title;
        return "";
    }
    // Fichier de save d'un jeu DS (.sav), existant ou à créer ; suggestion : nom proposé.
    virtual std::string pickSaveFile(const std::string& initial, const std::string& suggestion,
                                     const std::string& title) {
        (void)initial;
        (void)suggestion;
        (void)title;
        return "";
    }
    // Dossier de la save d'un jeu 3DS dans l'émulateur installé sur ce PC ("" : pas trouvé) : c'est
    // là que s'ouvre le choix du dossier.
    virtual std::string emulatorSaveDir(const std::string& titleId) {
        (void)titleId;
        return "";
    }
    virtual std::string pickImageFile() { return ""; }
    virtual bool openFolder(const std::string& path) {
        (void)path;
        return false;
    }
    virtual ImTextureID createTexture(int width, int height, const uint8_t* rgba) = 0;
    virtual void destroyTexture(ImTextureID id) = 0;
};

// Fenêtre de question complète (voir Screens::ask).
struct DialogSpec {
    std::string tag;                 // pour la fermer depuis le code (Screens::dismiss)
    std::string title;
    std::string text;
    std::string highlight;           // texte en grand, au centre (code d'association)
    std::string yesLabel;            // vide : pas de bouton "oui"
    std::string noLabel = tr("Cancel");  // vide : pas de bouton "non" (B ne ferme pas)
    bool danger = false;
    std::function<void()> onYes;
    std::function<void()> onNo;
    std::string altLabel;            // troisième choix (entre "non" et "oui") ; vide : aucun
    std::function<void()> onAlt;
};

// Page ajoutée par l'app dans la liste de gauche (journal, connexion...).
struct ExtraPage {
    std::string key;
    const char* title = "";  // texte anglais, traduit à l'affichage : N_("Log")
    Glyph glyph = Glyph::Log;
    std::function<void()> draw;  // contenu de la page de droite
    bool bottom = true;          // après "Paramètres" (sinon avant "Tous les jeux")
};

// Logo de l'app (petit et grand) : crée les images qui manquent encore.
void createLogoTextures(Platform& platform, ImTextureID& small, ImTextureID& large);

// PC, mode local : le pare-feu Windows empêche la Switch de joindre ce PC (sous la note
// « hors ligne »). Blocked : bouton « Autoriser » ; PublicNetwork : « Ouvrir les paramètres réseau ».
enum class FirewallNotice { None, Blocked, PublicNetwork };
enum class FirewallAction { None, Allow, OpenNetworkSettings };
FirewallAction drawFirewallNotice(FirewallNotice notice, bool waiting);

class Screens {
public:
    Screens(Model& model, Platform& platform);
    ~Screens();
    Screens(const Screens&) = delete;
    Screens& operator=(const Screens&) = delete;

    void setVersion(const std::string& version) { version_ = version; }
    void setExtras(std::vector<ExtraPage> extras) { extras_ = std::move(extras); }

    // Lignes ajoutées par l'app en bas de la page "Paramètres".
    void setSettingsExtra(std::function<void()> fn) { settingsExtra_ = std::move(fn); }
    // Aide sous la note « hors ligne » de la page des jeux (PC, mode local : pare-feu Windows).
    void setOfflineHelp(std::function<void()> fn) { offlineHelp_ = std::move(fn); }
    // Choix de la langue dans "Paramètres". Sans gestionnaire : réglage du modèle (PC).
    void setLanguageHandler(std::function<void(const std::string& code)> fn) { languageHandler_ = std::move(fn); }
    // Switch : copies de sécurité gardées sur cette console (-1 : inconnu), pour les messages.
    void setLocalBackups(int n) { localBackups_ = n; }
    // Retour à l'accueil (choix du mode) : entrée « Accueil » à gauche, et B depuis la liste.
    // Appelé après l'image en cours, jamais pendant le dessin.
    void setHomeHandler(std::function<void()> fn) { homeHandler_ = std::move(fn); }
    // Mode Google Drive (PC et Switch) : l'autre côté est Google Drive (textes, pages), avec la
    // liste de jeux de ce mode (séparée de celle du mode local).
    void setCloud(bool cloud) { cloud_ = cloud; }
    bool isCloud() const { return cloud_; }
    // PC : partie montrée par ces écrans (Switch au départ). Les textes suivent i18n::ConsoleScope.
    void setConsole(Console console);

    // Mode Google Drive, page "Paramètres" : anciennes versions gardées sur le Drive, réglage
    // partagé par tous les appareils (sous celui de l'appareil ; la Switch l'appelle elle-même).
    void driveBackupsRow();

    // Dessine tout dans la fenêtre plein écran de l'app.
    void draw();

    // Entrée de gauche : "all", "add", "settings", "game:<id>", "x:<clé d'une ExtraPage>".
    void select(const std::string& key, bool focusPage = false);
    const std::string& selected() const { return selected_; }
    size_t depth() const { return stack_.size(); }  // sous-pages ouvertes (0 : page principale)
    bool pageAtTop() const;     // page de droite tout en haut (tests)
    bool pageAtBottom() const;  // page de droite tout en bas (tests)
    float pageScroll() const;   // défilement de la page de droite, en pixels (tests)

    // Fenêtres de dialogue (affichées au-dessus de tout).
    void message(const std::string& title, const std::string& text);
    void confirm(const std::string& title, const std::string& text, const std::string& yesLabel,
                 std::function<void()> onYes, bool danger = false);
    void ask(DialogSpec spec);
    // Ferme la fenêtre qui porte ce tag (affichée ou en attente), sans rien appeler.
    void dismiss(const std::string& tag);
    // Change le texte d'une fenêtre ouverte (ou en attente) sans la refermer.
    void setDialogText(const std::string& tag, const std::string& text);
    bool dialogShown(const std::string& tag) const;
    bool dialogOpen() const { return dialog_ != nullptr; }
    std::string dialogTitle() const { return dialog_ ? dialog_->title : std::string(); }  // (tests)
    // Saisie de texte : clavier de la Switch, ou fenêtre de saisie sur le PC.
    void editText(const std::string& title, const std::string& initial, std::function<void(const std::string&)> onDone);
    // Sous-page de choix (comme « Taille du texte ») : onPick reçoit l'indice choisi.
    void chooseOption(const std::string& title, std::vector<std::pair<std::string, std::string>> options, int current,
                      std::function<void(int)> onPick);

    // Libère les images (avant de détruire le rendu).
    void releaseTextures();

    // Textes selon l'appareil.
    static std::string verdictText(const model::GameInfo& g, bool online, bool shortText);
    static ImU32 verdictColor(const model::GameInfo& g, bool online);

private:
    enum class PageKind { Root, SdBrowser, TitlePicker, AppPicker, PcBrowser, IconChoice, Options, Game };
    enum class Purpose { GameSd, GameNds, GameTitle, GamePc, IconNro, IconApp, IconFile, Forwarder, Value };

    struct Page {
        PageKind kind = PageKind::Root;
        Purpose purpose = Purpose::Value;
        std::string title;
        std::string gameId;  // "" = formulaire "Ajouter un jeu"
        std::string path;
        Rows rows;
        Rows titles;
        std::string profileId, profileName;
        bool loading = false;
        bool titlesLoading = false;
        std::string error;
        uint64_t token = 0;
        ImGuiID returnFocus = 0;
        // Options
        std::vector<std::pair<std::string, std::string>> options;  // [libellé, description]
        int current = -1;
        std::function<void(int)> onPick;
    };

    struct Dialog {
        enum class Kind { Message, Confirm, Text, Ask } kind = Kind::Message;
        std::string tag;
        std::string highlight;
        std::string noLabel = "Annuler";
        std::function<void()> onNo;
        std::string altLabel;
        std::function<void()> onAlt;
        bool dismissed = false;  // fermée depuis le code
        std::string title;
        std::string text;
        std::string yesLabel;
        bool danger = false;
        std::function<void()> onYes;
        std::function<void(const std::string&)> onText;
        char buffer[1024] = {};
        bool opened = false;
        int focusFrames = 3;  // la 1re image d'une fenêtre qui se dimensionne est cachée : on insiste
    };

    struct IconTex {
        ImTextureID tex = ImTextureID_Invalid;
        uint32_t version = 0;
    };

    // Mise en page
    void drawHeader(const ImVec2& min, const ImVec2& max);
    void drawSidebar(const ImVec2& min, const ImVec2& max);
    void drawPage(const ImVec2& min, const ImVec2& max);
    void drawFooter(const ImVec2& min, const ImVec2& max);
    void drawDialog();

    // Liste de gauche
    ItemResult gameRow(const model::GameInfo& g, bool selected, bool wide);
    ItemResult specialRow(const char* id, const std::string& label, Glyph glyph, bool selected);
    void sidebarFocus(const std::string& key, const ItemResult& r);
    void followCursor(const std::string& key);  // l'entrée sous le curseur de gauche devient la page

    // Pages
    void pageAll();
    void pageGame(const model::GameInfo& g);
    void pageAdd();
    void pageSettings();
    void pageHome();
    void changeLanguage(const std::string& code);
    // Ce que devient l'ancienne save (confirmations) ; g : nombre propre au jeu s'il en a un.
    std::string backupNote(bool onPc, const model::GameInfo* g = nullptr) const;
    std::string offlineNote() const;          // pas connecté : quoi faire (et date de l'état affiché)
    void pageSdBrowser(Page& p);
    void pageTitlePicker(Page& p);
    void pageAppPicker(Page& p);
    void pagePcBrowser(Page& p);
    void pageIconChoice(Page& p);
    void pageOptions(Page& p);

    // Navigation entre pages
    Page& push(PageKind kind, Purpose purpose, const std::string& title, const std::string& gameId);
    void pop();
    Page* findPage(uint64_t token);
    void loadSd(uint64_t token, const std::string& path);
    void loadPc(uint64_t token, const std::string& path);
    void loadTitles(uint64_t token, const std::string& userId);

    // Actions
    void askSync(const std::string& id, model::SyncMode mode);
    void askSyncAll(model::SyncMode mode);
    void applyLocation(const std::string& gameId, Purpose purpose, const std::vector<std::string>& values);
    void chooseSdFolder(const std::string& gameId);
    void choosePcFolder(const std::string& gameId);
    void chooseTitle(const std::string& gameId);
    void showError(const std::string& text);
    void pageEdgeNav();  // flèches au bord de la page : défilement, ou retour
    void smoothScroll(ImGuiWindow* w);  // avant le Begin de la page : y va en douceur
    void copySounds();   // son « terminé » ou « erreur » quand une copie finit
    void resetDraft();
    void chooseForwarder();  // homebrew : forwarder installé, pour son image

    // Images
    ImTextureID iconTexture(const model::GameInfo& g);
    void gameIcon(const model::GameInfo& g, const ImVec2& pos, float size);

    // Petits éléments
    void pageTitle(const std::string& title, const std::string& subtitle = "");

    Model& model_;
    Platform& platform_;
    std::string version_;
    std::vector<ExtraPage> extras_;

    std::string selected_ = "all";
    std::vector<Page> stack_;  // sous-pages ouvertes à droite
    uint64_t nextToken_ = 1;
    bool focusPage_ = false;       // le premier élément de la page prend le focus
    bool focusPageAny_ = false;    // ... même grisé, faute de mieux (page ouverte par l'utilisateur)
    bool focusSidebar_ = false;    // l'entrée choisie à gauche reprend le focus
    bool focusGames_ = false;      // Switch : le premier jeu de la liste prend le focus
    int selectFrame_ = -100;       // image du dernier select() : le curseur de gauche ne l'annule pas
    ImGuiID restoreFocus_ = 0;
    // Sortie de la page par les flèches : haut/bas au bord restent dans la page, gauche revient
    // sur la rubrique choisie (jamais sur sa voisine, qui changerait de rubrique).
    int navDir_ = 0;               // 1 : gauche, 2 : haut ou bas, 3 : droite
    int navDirFrame_ = -100;
    ImGuiID lastPageFocus_ = 0;    // dernier élément choisi dans la page
    ImGuiID selectedRowId_ = 0;    // entrée choisie dans la liste de gauche
    int holdSidebar_ = -1;         // jusqu'à cette image, le curseur de gauche ne change pas de rubrique
    bool leftBack_ = false;        // gauche au bord de la page : « retour » à l'image suivante
    ImGuiWindow* pageWindow_ = nullptr;  // fenêtre de la page de droite (image en cours)
    // Défilement doux de la page (Switch) : voir smoothScroll().
    std::string scrollPage_;       // page suivie (rubrique et profondeur)
    float scrollGoal_ = -1.0f;     // position visée (-1 : aucune)
    float scrollSpeed_ = 0.0f;     // élan après un glissé du doigt (pixels par seconde)
    // Sons de fin de copie : dernier message vu sous chaque jeu, et image où on l'a regardé.
    std::map<std::string, std::string> heardMessages_;
    int heardFrame_ = -100;
    ImTextureID logoSmall_ = ImTextureID_Invalid, logoLarge_ = ImTextureID_Invalid;  // logo de l'app
    int sidebarAskFrame_ = -100;   // image où l'on a nous-mêmes mis le curseur à gauche (B, gauche)
    std::function<void()> settingsExtra_;
    std::function<void()> offlineHelp_;
    std::function<void(const std::string&)> languageHandler_;
    std::function<void()> homeHandler_;
    bool goHome_ = false;  // retour à l'accueil demandé pendant l'image
    bool cloud_ = false;
    Console console_ = Console::Switch;
    int localBackups_ = -1;

    model::NewGame draft_;
    bool draftNameEdited_ = false;
    std::string draftForwarderId_, draftForwarderName_;  // forwarder choisi (homebrew) : son image

    std::unique_ptr<Dialog> dialog_;
    std::vector<std::unique_ptr<Dialog>> queued_;
    std::map<std::string, IconTex> icons_;
};

}  // namespace sb::ui
