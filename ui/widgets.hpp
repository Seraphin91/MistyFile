#pragma once

// Éléments d'interface "façon Switch", communs au PC et à la Switch (Dear ImGui) :
// fond gris foncé, listes séparées par des traits fins, élément choisi entouré
// d'un cadre cyan animé, valeurs en turquoise.

#include <string>
#include <vector>

#include "imgui.h"

namespace sb::ui {

// ---------------------------------------------------------------- Couleurs
namespace col {
constexpr ImU32 kBg = IM_COL32(45, 45, 45, 255);
constexpr ImU32 kSidebar = IM_COL32(51, 51, 51, 255);
constexpr ImU32 kText = IM_COL32(255, 255, 255, 255);
constexpr ImU32 kTextDim = IM_COL32(165, 165, 165, 255);
constexpr ImU32 kTextFaint = IM_COL32(120, 120, 120, 255);
constexpr ImU32 kLine = IM_COL32(78, 78, 78, 255);
constexpr ImU32 kHeaderLine = IM_COL32(200, 200, 200, 255);
constexpr ImU32 kTeal = IM_COL32(0, 255, 204, 255);       // élément choisi
constexpr ImU32 kValue = IM_COL32(88, 205, 185, 255);     // valeurs des réglages
constexpr ImU32 kHighlightBg = IM_COL32(33, 37, 43, 255);
constexpr ImU32 kHover = IM_COL32(255, 255, 255, 14);
constexpr ImU32 kButton = IM_COL32(72, 72, 72, 255);
constexpr ImU32 kButtonHover = IM_COL32(88, 88, 88, 255);
constexpr ImU32 kPrimary = IM_COL32(0, 140, 175, 255);
constexpr ImU32 kPrimaryHover = IM_COL32(0, 162, 200, 255);
constexpr ImU32 kGreen = IM_COL32(94, 208, 117, 255);
constexpr ImU32 kBlue = IM_COL32(90, 172, 255, 255);
constexpr ImU32 kOrange = IM_COL32(255, 172, 64, 255);
constexpr ImU32 kRed = IM_COL32(255, 96, 92, 255);
constexpr ImU32 kGray = IM_COL32(150, 150, 150, 255);
}  // namespace col

// ---------------------------------------------------------------- Mise en place

enum class Device { Pc, Switch };

// Style ImGui + polices (bold peut être égale à regular).
void setup(Device device, ImFont* regular, ImFont* bold);
Device device();
bool isSwitch();
ImFont* boldFont();
float em(float n);  // n fois la taille du texte

// À appeler au début de chaque image (après ImGui::NewFrame).
void beginFrame();

// Boutons de la manette qui ne servent pas à naviguer (rempli par l'app Switch).
struct Buttons {
    bool back = false;   // B (Échap sur PC)
    bool x = false;
    bool y = false;
    bool plus = false;
    bool minus = false;
};
Buttons& buttons();
bool backPressed();

// Le prochain élément actif prend le focus (navigation à la manette). orDisabled : faute
// d'élément actif, le premier élément grisé le prend à endFocusNext() (Switch seulement).
void focusNext(bool orDisabled = false);
// Annule focusNext() si aucun élément ne l'a pris.
void cancelFocusNext();
// Fin de la zone où focusNext() cherchait : comme cancelFocusNext(), après le repli sur un élément grisé.
void endFocusNext();
// L'élément qui a cet identifiant prend le focus quand il est dessiné.
void focusId(ImGuiID id);
// Élément choisi à la manette (0 si le curseur est caché).
ImGuiID currentFocusId();
// Zone en cours de dessin (liste, page, fenêtre...) ; on retient celle de l'élément choisi.
void setZone(int zone);
int focusZone();      // image en cours (0 = aucun élément choisi)
int lastFocusZone();  // image précédente
// Glisser au doigt dans la fenêtre en cours la fait défiler (écran tactile de la Switch).
void touchScroll();
bool dragScrolling();

// Croix et stick : une seule direction à la fois (bits kDirUp, kDirDown, kDirLeft, kDirRight).
// Une direction ajoutée pendant qu'une autre est tenue est ignorée jusqu'à ce qu'on la relâche :
// le stick poussé vers le haut glisse souvent un peu sur le côté, et « gauche » ramènerait à la
// liste de gauche, que la suite du « haut » ferait remonter jusqu'à « Jeux ».
// Deux directions appuyées en même temps : la verticale l'emporte.
enum : unsigned { kDirUp = 1, kDirDown = 2, kDirLeft = 4, kDirRight = 8 };
class DirectionFilter {
public:
    unsigned update(unsigned held);

private:
    unsigned kept_ = 0;     // direction retenue
    unsigned blocked_ = 0;  // tenues en plus : ignorées jusqu'au relâchement
};

// ---------------------------------------------------------------- Éléments

struct ItemResult {
    bool pressed = false;
    bool hovered = false;
    bool focused = false;  // choisi à la manette / au clavier
    ImVec2 min, max;
};

// Zone interactive de la taille donnée (largeur 0 = toute la place).
ItemResult item(const char* id, float width, float height, bool enabled = true);

// Cadre cyan animé autour de l'élément choisi.
void drawHighlight(const ImVec2& min, const ImVec2& max, float rounding = 4.0f);

// Ligne de liste : libellé à gauche, valeur à droite (turquoise par défaut).
bool listRow(const char* id, const std::string& label, const std::string& value = "", ImU32 valueColor = col::kValue,
             bool enabled = true, ImU32 labelColor = col::kText);

// Ligne d'information (non cliquable) : libellé gris, valeur à droite.
void infoRow(const std::string& label, const std::string& value, ImU32 valueColor = col::kText);

// Ligne avec une description sous le libellé.
bool listRowSub(const char* id, const std::string& label, const std::string& sub, const std::string& value = "",
                ImU32 valueColor = col::kValue, bool enabled = true);

// Ligne "case à cocher" (choix parmi plusieurs).
bool optionRow(const char* id, const std::string& label, const std::string& sub, bool checked, bool enabled = true);

enum class ButtonStyle { Normal, Primary, Danger };
bool button(const char* label, ButtonStyle style = ButtonStyle::Normal, float width = 0.0f, bool enabled = true);
float buttonWidth(const char* label);
float buttonHeight();

// Titre de section, texte gris, trait.
void sectionTitle(const std::string& text);
void textDim(const std::string& text, bool wrap = true);
void textColored(ImU32 color, const std::string& text, bool wrap = true);
void bigTitle(const std::string& text, float scale = 1.45f);
void separator();
void spacing(float ems = 0.6f);

// Image d'un jeu (carré arrondi) ; tex == 0 : image par défaut (initiales sur fond coloré).
void drawGameIcon(ImDrawList* dl, ImTextureID tex, const std::string& name, const ImVec2& min, float size);

// Petit pictogramme pour les entrées spéciales de la liste.
// Tablet : console d'un bloc, une poignée de chaque côté (Switch) ; Clamshell : deux écrans (3DS, DS).
enum class Glyph { AllGames, Add, Settings, Log, Backup, Connect, Cloud, Wifi, Home, Tablet, Clamshell };
void drawGlyph(ImDrawList* dl, Glyph glyph, const ImVec2& center, float size, ImU32 color);
// Logo de MistyFile (tools/logo.png, coins arrondis), aussi image par défaut des jeux.
// Les images sont créées par Screens (setAppLogoTextures) ; sans elles, un nuage dessiné.
void setAppLogoTextures(ImTextureID small, ImTextureID large);
void drawAppLogo(ImDrawList* dl, const ImVec2& min, float size);

// Bouton de manette dessiné (rond avec la lettre) suivi d'un libellé ; renvoie la largeur.
float buttonHintWidth(const char* letter, const std::string& label);
void drawButtonHint(ImDrawList* dl, const ImVec2& pos, const char* letter, const std::string& label);

// Pastille de couleur.
void dot(ImDrawList* dl, const ImVec2& center, float radius, ImU32 color);

// Raccourcit le texte avec "…" pour tenir dans width.
std::string ellipsize(const std::string& text, float width, ImFont* font = nullptr, float size = 0.0f);
// Coupe le texte en lignes de largeur width au plus : aux espaces (jamais devant « : ; ! ? » · »,
// ni après « « ») et aux "\n". Un mot trop long est coupé entre deux lettres. Au-delà de maxLines
// (0 : sans limite), la dernière ligne est raccourcie avec "…".
std::vector<std::string> wrapText(const std::string& text, float width, ImFont* font = nullptr, float size = 0.0f,
                                  int maxLines = 0);
// Tests : appelé avec chaque texte raccourci (nullptr : rien).
void setEllipsizeHook(void (*hook)(const std::string& text));

}  // namespace sb::ui
