#include "home.hpp"

#include <algorithm>
#include <cmath>

#include "i18n.hpp"
#include "imgui_internal.h"

namespace sb::ui {
namespace {

bool sw() { return isSwitch(); }

// Lignes du texte passé à la ligne sur maxWidth, chacune centrée sur cx, la première en haut à y ;
// renvoie la hauteur.
float centeredText(ImDrawList* dl, ImFont* font, float size, float cx, float y, ImU32 color,
                   const std::vector<std::string>& lines) {
    size = std::round(size);
    for (const std::string& l : lines) {
        const char* end = l.c_str() + l.size();
        const float w = font->CalcTextSizeA(size, FLT_MAX, 0.0f, l.c_str(), end).x;
        dl->AddText(font, size, ImVec2(std::floor(cx - w * 0.5f), std::floor(y)), color, l.c_str(), end);
        y += size;
    }
    return size * static_cast<float>(lines.size());
}

}  // namespace

const char* modeKey(AppMode mode) { return mode == AppMode::Cloud ? "cloud" : "local"; }

AppMode modeFromKey(const std::string& key) { return key == "cloud" ? AppMode::Cloud : AppMode::Local; }

Home::~Home() { releaseTextures(); }

void Home::releaseTextures() {
    for (ImTextureID* t : {&logoSmall_, &logoLarge_}) {
        if (*t != ImTextureID_Invalid) platform_.destroyTexture(*t);
        *t = ImTextureID_Invalid;
    }
}

void Home::focus(AppMode mode) {
    focusMode_ = mode;
    focusPending_ = true;
}

void Home::focusConsole(Console console) {
    focusConsole_ = console;
    focusPending_ = true;
}

void Home::beginScreen(const char* id) {
    beginFrame();
    if (logoSmall_ == ImTextureID_Invalid) createLogoTextures(platform_, logoSmall_, logoLarge_);
    setAppLogoTextures(logoSmall_, logoLarge_);
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(vp->Size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin(id, nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
}

// Logo et nom de l'app : le nom au milieu de l'écran (entre les deux cases), le logo à sa
// gauche. Le nom est à l'échelle du logo.
void Home::drawTitle(const ImVec2& min, const ImVec2& max, float logoSize) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float titleSize = std::round(logoSize * 0.72f);
    const ImVec2 ts = boldFont()->CalcTextSizeA(titleSize, FLT_MAX, 0.0f, "MistyFile");
    const float gap = std::round(logoSize * 0.28f);
    const float textX = std::floor((min.x + max.x - ts.x) * 0.5f);
    const float midY = (min.y + max.y) * 0.5f;
    drawAppLogo(dl, ImVec2(textX - gap - logoSize, std::floor(midY - logoSize * 0.5f)), logoSize);
    dl->AddText(boldFont(), titleSize, ImVec2(textX, std::floor(midY - ts.y * 0.5f)), col::kText, "MistyFile");
}

void Home::drawFooter(const ImVec2& min, const ImVec2& max) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float margin = em(1.3f);
    dl->AddLine(ImVec2(min.x + margin, min.y), ImVec2(max.x - margin, min.y), col::kHeaderLine);
    const float y = std::floor((min.y + max.y - ImGui::GetFontSize()) * 0.5f);
    const std::string version = "MistyFile " + version_;
    dl->AddText(ImVec2(min.x + margin, y), col::kTextFaint, version.c_str());
    if (!sw()) return;
    float right = max.x - margin;
    const std::pair<const char*, std::string> hints[] = {{"A", "OK"}, {"+", tr("Exit")}};
    for (const auto& [letter, label] : hints) {
        right -= buttonHintWidth(letter, label);
        drawButtonHint(dl, ImVec2(right, y), letter, label);
        right -= em(1.4f);
    }
}

bool Home::drawCard(const Card& card, const ImVec2& pos, float size) {
    if (focusPending_ && card.focus) focusNext();
    ImGui::SetCursorScreenPos(pos);
    const ItemResult r = item(card.id, size, size);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float rounding = em(0.8f);
    dl->AddRectFilled(r.min, r.max, r.focused ? col::kHighlightBg : IM_COL32(58, 58, 58, 255), rounding);
    if (r.hovered && !r.focused) dl->AddRectFilled(r.min, r.max, col::kHover, rounding);
    if (r.focused) drawHighlight(r.min, r.max, rounding);

    // Le titre et le sous-titre passent à la ligne au besoin, vers le bas (les titres des deux cases
    // restent alignés) ; le contenu ne remonte que s'il sortirait de la case.
    const float inner = size - em(1.6f);
    const float titleSize = std::round(ImGui::GetFontSize() * 1.3f);
    const std::vector<std::string> titleLines = wrapText(card.title, inner, boldFont(), titleSize);
    const std::vector<std::string> subLines = wrapText(card.sub, inner);
    const float textBottom = size * 0.65f + titleSize * static_cast<float>(titleLines.size() - 1) + em(1.9f) +
                             ImGui::GetFontSize() * static_cast<float>(subLines.size());
    const float top = r.min.y - std::max(0.0f, textBottom - (size - em(0.8f)));
    const float cx = (r.min.x + r.max.x) * 0.5f;
    drawGlyph(dl, card.glyph, ImVec2(cx, top + size * 0.38f), size * 0.34f, r.focused ? col::kTeal : col::kText);
    const float titleY = top + size * 0.65f;
    const float titleH = centeredText(dl, boldFont(), titleSize, cx, titleY, r.focused ? col::kTeal : col::kText,
                                      titleLines);
    centeredText(dl, ImGui::GetFont(), ImGui::GetFontSize(), cx, titleY + titleH + em(1.9f) - titleSize, col::kTextDim,
                 subLines);
    return r.pressed;
}

int Home::page(const char* id, const std::string& heading, const std::array<Card, 2>& cards, bool* back) {
    beginScreen(id);
    // B : retour ; sans page d'avant, il ne fait rien (et ne doit pas agir plus tard, dans le mode choisi).
    const bool bPressed = backPressed();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 min = vp->Pos;
    const ImVec2 max(vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y);
    const float footerH = em(sw() ? 3.0f : 2.4f);

    // Logo et nom en grand, puis les deux cases : un seul bloc, centré au-dessus du pied de page
    // (un peu remonté, pour l'œil).
    const float logoSize = std::floor(em(4.0f));
    const float titleGap = em(heading.empty() ? 2.4f : 4.0f);  // entre le nom et les cases
    const float backH = back ? em(4.0f) : 0.0f;                // bouton « Retour » sous les cases
    const float availH = (max.y - footerH) - min.y;
    const float gap = em(2.0f);  // entre les deux cases
    const float size = std::floor(
        std::min({(availH - logoSize - titleGap - backH) * 0.8f, (max.x - min.x - gap) * 0.28f, em(18.0f)}));
    const float blockH = logoSize + titleGap + size + backH;
    const float top = std::floor(min.y + (availH - blockH) * 0.46f);
    const float cx = (min.x + max.x) * 0.5f;
    drawTitle(ImVec2(min.x, top), ImVec2(max.x, top + logoSize), logoSize);
    if (!heading.empty()) {
        const float y = top + logoSize + (titleGap - ImGui::GetFontSize()) * 0.5f;
        centeredText(ImGui::GetWindowDrawList(), ImGui::GetFont(), ImGui::GetFontSize(), cx, y, col::kTextDim,
                     wrapText(heading, (max.x - min.x) * 0.8f));
    }

    const float cardsTop = top + logoSize + titleGap;
    const float left = std::floor(cx - size - gap * 0.5f);
    int picked = -1;
    for (int i = 0; i < 2; ++i) {
        const ImVec2 pos(left + static_cast<float>(i) * (size + gap), cardsTop);
        if (drawCard(cards[static_cast<size_t>(i)], pos, size)) picked = i;
    }
    if (back) {
        const float w = em(9.0f);
        ImGui::SetCursorScreenPos(ImVec2(std::floor(cx - w * 0.5f), cardsTop + size + em(1.4f)));
        if (button(tr("Back"), ButtonStyle::Normal, w) || bPressed) *back = true;
    }
    cancelFocusNext();
    focusPending_ = false;

    drawFooter(ImVec2(min.x, max.y - footerH), max);
    ImGui::End();
    return picked;
}

bool Home::draw(AppMode& chosen) {
    const int picked = page("##home", "",
                            {Card{"##cloud", Glyph::Cloud, "Google Drive", tr("Remote backup"), focusMode_ == AppMode::Cloud},
                             Card{"##local", Glyph::Wifi, tr("Local network"),
                                  sw() ? tr("PC and Switch on the same network") : tr("PC and console on the same network"),
                                  focusMode_ == AppMode::Local}},
                            nullptr);
    if (picked < 0) return false;
    chosen = focusMode_ = picked == 0 ? AppMode::Cloud : AppMode::Local;
    return true;
}

bool Home::drawConsoles(AppMode mode, Console& chosen, bool& back) {
    const std::string name = mode == AppMode::Cloud ? "Google Drive" : tr("Local network");
    const int picked = page("##consoles", name + " · " + tr("Choose the console"),
                            {Card{"##switch", Glyph::Tablet, "Switch", tr("Official games and homebrew"),
                                  focusConsole_ == Console::Switch},
                             Card{"##3ds", Glyph::Clamshell, "3DS / DS", tr("3DS games and DS games"),
                                  focusConsole_ == Console::N3ds}},
                            &back);
    if (picked < 0) return false;
    chosen = focusConsole_ = picked == 0 ? Console::Switch : Console::N3ds;
    return true;
}

}  // namespace sb::ui
