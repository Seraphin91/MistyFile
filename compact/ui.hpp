#pragma once

// Écrans des petites consoles (3DS) : en haut, les détails de ce qui est choisi ; en bas (écran
// tactile), des listes. Tout se fait aux boutons comme au stylet. Aucun texte n'est coupé : les
// lignes passent à la ligne suivante, et les textes du haut rapetissent s'ils sont trop longs.
//  - update() : boutons et stylet, puis les actions, toujours hors du dessin ;
//  - needsDraw() : rien n'est redessiné tant que rien ne change (batterie, et Wi-Fi plus rapide) ;
//  - draw() : les deux écrans, avec les fonctions de Canvas seulement.

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "canvas.hpp"
#include "console_app.hpp"
#include "i18n.hpp"
#include "qr.hpp"

namespace sb::compact {

enum Button : uint32_t {
    kUp = 1u << 0,
    kDown = 1u << 1,
    kLeft = 1u << 2,
    kRight = 1u << 3,
    kA = 1u << 4,
    kB = 1u << 5,
    kX = 1u << 6,
    kY = 1u << 7,
    kL = 1u << 8,
    kR = 1u << 9,
    kStart = 1u << 10,
};

struct Input {
    uint32_t down = 0;      // boutons qui viennent d'être appuyés
    uint32_t held = 0;      // boutons tenus
    bool touching = false;  // stylet posé sur l'écran du bas
    float x = 0.0f, y = 0.0f;
    double seconds = 0.0;   // horloge de la console (défilement continu)
};

class Ui {
public:
    Ui(ConsoleApp& app, Canvas& canvas);
    ~Ui();
    Ui(const Ui&) = delete;
    Ui& operator=(const Ui&) = delete;

    void update(const Input& in);
    bool needsDraw() const { return dirty_; }
    void redraw() { dirty_ = true; }  // écran perdu (retour du menu HOME)
    void draw();
    bool quitRequested() const { return quit_; }
    void message(const std::string& title, const std::string& text);
    // Écran du haut pendant que le clavier de la console occupe celui du bas : ce qu'il faut saisir.
    void drawPrompt(const std::string& title, const std::string& text);

    // ---- Pour les tests
    struct RowView {
        std::string id, label, value, sub;
        bool enabled = false;
    };
    std::vector<RowView> rows() const;
    const std::string& selected() const { return stack_.back().selected; }
    bool select(const std::string& id);  // false : pas de ligne de ce nom
    std::string title() const;
    bool dialogOpen() const { return !dialogs_.empty(); }
    bool overflowed() const { return overflowed_; }  // un texte n'a pas tenu, même rapetissé

private:
    enum class Kind {
        Home,
        Games,       // onglets
        Add,
        Link,        // PC, ou compte Google
        More,
        Game,        // pages ouvertes par-dessus
        Draft,       // nouveau jeu du mode local : son dossier sur le PC
        SdBrowser,   // fichier .sav d'un jeu DS
        PcBrowser,
        Options,
        Settings,
        Log,
        Backups,
        BackupCopies,
    };

    struct Row {
        std::string id, label, value, sub;
        std::string help;        // écran du haut, quand la ligne est choisie
        std::string icon;        // clé d'image ("" : pas de place pour une image, "-" : image par défaut)
        Color valueColor = 0;    // 0 : couleur normale
        Color labelColor = 0;
        Color dot = 0;           // pastille d'état devant sub
        bool enabled = true;
        bool heading = false;    // titre de section : le curseur le saute
        bool primary = false;    // action principale de la page
        bool check = false;      // choix unique : rond à gauche
        bool checked = false;
        bool chevron = false;    // ouvre une page
        std::function<void()> pick;
        // Mise en page (layout)
        float y = 0, h = 0;
        bool valueBelow = false;
        std::vector<std::string> labelLines, valueLines, subLines;
    };

    struct Page {
        Kind kind = Kind::Home;
        std::string id;     // jeu
        std::string title;
        std::string intro;  // écran du haut
        std::string selected;
        float scroll = 0;
        bool follow = true;  // garde la ligne choisie visible (pas pendant un défilement au stylet)
        // Dossiers
        std::string path;
        ui::Rows entries;
        std::string error;
        bool loading = false;
        uint64_t token = 0;
        int set = -1;  // copies de sécurité
        // Choix
        std::vector<std::pair<std::string, std::string>> options;
        int current = -1;
        std::function<void(int)> onPick;
    };

    struct DialogButton {
        std::string label;
        bool danger = false, primary = false;
        std::function<void()> pick;
    };
    struct Dialog {
        std::string title, text;
        std::vector<DialogButton> buttons;  // le dernier : annuler (touche B)
        int focus = 0;
    };

    struct Para {
        std::string text;
        float size = 14.0f;
        Color color = 0;
        float gap = 0.0f;  // espace au-dessus
    };

    struct Candidate {  // jeu trouvé sur la console, proposé dans « Ajouter »
        agent::Location loc;
        std::string name, sub;
    };

    // ---- Navigation
    Page& page() { return stack_.back(); }
    const Page& page() const { return stack_.back(); }
    bool atRoot() const { return stack_.size() == 1; }
    static const std::array<Kind, 4>& tabOrder();
    void root(Kind kind);
    void push(Page p);
    void pop();
    void back();
    void enterMode(ConsoleApp::View mode);
    void leaveMode();
    void openGame(const std::string& id);
    void tab(int step);
    Page* findPage(uint64_t token);
    void touched(const Input& in);
    void tap(float x, float y);
    void buttons(uint32_t down, bool fresh);
    void activate(int index);
    void answer(size_t button);  // dialogue affiché
    void moveCursor(int step, bool wrapAround);
    int indexOf(const std::string& id) const;  // -1 : pas de ligne de ce nom
    void later(std::function<void()> fn);      // une fois l'écran affiché
    void requestQuit();

    // ---- Lignes de chaque page (ui_pages.cpp)
    void rebuild();
    void layout();
    std::vector<Row> build();
    static Row heading(const std::string& label);
    static Row note(const std::string& id, const std::string& text);  // texte seul
    static Row info(const std::string& id, const std::string& label, const std::string& value);
    static Row action(const std::string& id, const std::string& label, const std::string& value,
                      std::function<void()> pick, bool enabled = true);
    void buildHome(std::vector<Row>& out);
    void buildGames(std::vector<Row>& out);
    void buildAdd(std::vector<Row>& out);
    void buildPc(std::vector<Row>& out);
    void buildGoogle(std::vector<Row>& out);
    void buildMore(std::vector<Row>& out);
    void buildGame(std::vector<Row>& out);
    void buildDraft(std::vector<Row>& out);
    void buildSdBrowser(std::vector<Row>& out);
    void buildPcBrowser(std::vector<Row>& out);
    void buildOptions(std::vector<Row>& out);
    void buildSettings(std::vector<Row>& out);
    void buildLog(std::vector<Row>& out);
    void buildBackups(std::vector<Row>& out);
    void buildBackupCopies(std::vector<Row>& out);

    // ---- Actions (ui_pages.cpp)
    void ask(Dialog d) { dialogs_.push_back(std::move(d)); }
    void confirm(const std::string& title, const std::string& text, const std::string& yes, std::function<void()> fn,
                 bool danger);
    void error(const std::string& text) { message(tr("Error"), text); }
    void askSync(const std::string& id, model::SyncMode mode);
    void askSyncAll(model::SyncMode mode);
    void askRemove(const model::GameInfo& g);
    void chooseOption(const std::string& title, std::vector<std::pair<std::string, std::string>> options, int current,
                      std::function<void(int)> onPick);
    void chooseKeep(const std::string& title, const std::vector<int>& values, int current,
                    const std::string& defaultText, std::function<void(int)> onPick);
    void apply(const model::Settings& next);
    void change(const std::string& id, const std::string& key, const std::vector<std::string>& values);
    void editName(const std::string& id, const std::string& current);
    void loadCandidates();
    void pickCandidate(const Candidate& c);
    void addDraft();
    void openSdBrowser(const std::string& gameId);
    void loadSd(uint64_t token, const std::string& path);
    void openPcBrowser(const std::string& gameId);
    void loadPc(uint64_t token, const std::string& path);
    Page* startLoading(uint64_t token, const std::string& path);
    void loaded(uint64_t token, bool ok, const std::string& err, const ui::Rows& rows);
    void usePcPath(const std::string& gameId, const std::string& path);
    void openBackups();
    void restore(int set, const std::string& copy);

    // ---- Dessin
    std::vector<std::string> wrap(const std::string& text, float size, float width);
    void drawTop();
    void drawHeader();
    void drawHints(float y);
    void drawProgress(float y);
    void drawHomeTop(float y0, float y1);
    void drawGameTop(const model::GameInfo& g, float y0, float y1);
    void drawGoogleTop(float y0, float y1);
    void drawBottom();
    void drawHomeCards();
    void drawList();
    void drawRow(const Row& r, float y, bool focused);
    void drawDialogButtons();
    float paragraphs(float x, float y, float w, float h, const std::vector<Para>& list, bool centerX = false,
                     bool centerY = false);
    void fitLine(float x, float cy, float w, float size, Color color, const std::string& text, bool center);
    float textHeight(const Row& r) const;
    int image(const std::string& key);  // -1 : pas (encore) d'image
    void loadWantedImages();
    Color verdictColor(const model::GameInfo& g) const;
    std::string offlineNote() const;
    std::string gamesSummary() const;
    float viewTop() const;
    float viewBottom() const;
    float dialogTop() const;

    ConsoleApp& app_;
    Canvas& canvas_;
    std::vector<Page> stack_;
    std::map<Kind, Page> tabs_;  // curseur et défilement de chaque onglet
    std::vector<Dialog> dialogs_;
    std::vector<Row> rows_;
    float contentH_ = 0;
    bool dirty_ = true;
    bool rebuild_ = true;
    bool quit_ = false;
    bool overflowed_ = false;
    uint64_t seenChanges_ = ~uint64_t{0};
    long long seenSecond_ = -1;
    uint64_t nextToken_ = 1;
    std::vector<std::pair<int, std::function<void()>>> later_;

    // Stylet et répétition des boutons
    bool touching_ = false, dragging_ = false;
    float touchX_ = 0, touchY_ = 0, touchLastX_ = 0, touchLastY_ = 0, touchScroll_ = 0;
    std::string pressed_;  // ligne sous le stylet
    double repeatAt_ = 0;
    uint32_t repeating_ = 0;

    // Ajouter un jeu
    std::vector<Candidate> candidates_;
    std::string scanCartridge_;  // cartouche insérée au moment de la recherche
    std::string candidatesError_;
    enum class Scan { None, Running, Done } scan_ = Scan::None;
    model::NewGame draft_;
    std::string awaited_;  // jeu ajouté : sa page s'ouvre dès qu'il est dans la liste

    std::vector<Host::BackupSet> backups_;

    // Images
    struct Texture {
        int id = -1;
        uint64_t used = 0;
    };
    std::map<std::string, Texture> images_;
    std::vector<std::string> wanted_;  // visibles et pas encore chargées
    std::map<std::string, agent::Location> iconOf_;
    uint64_t useCounter_ = 0;
    int logoSmall_ = -1, logoLarge_ = -1;
    std::string qrText_;
    qr::Code qr_;
    bool qrOk_ = false;
};

}  // namespace sb::compact
