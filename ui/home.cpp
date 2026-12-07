#include "home.hpp"

#include <algorithm>
#include <cmath>

#include "i18n.hpp"
#include "imgui_internal.h"

namespace sb::ui {
namespace {

bool sw() { return isSwitch(); }

// Texte centré horizontalement sur cx, en haut à y ; renvoie sa hauteur.
float centeredText(ImDrawList* dl, ImFont* font, float size, float cx, float y, ImU32 color, const std::string& text,
                   float maxWidth) {
    size = std::round(size);
    const std::string shown = ellipsize(text, maxWidth, font, size);
    const ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0.0f, shown.c_str());
    dl->AddText(font, size, ImVec2(std::floor(cx - ts.x * 0.5f), std::floor(y)), color, shown.c_str());
    return ts.y;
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
    backFocus_ = true;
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

// Logo et nom de l'app, centrés.
void Home::drawTitle(const ImVec2& min, const ImVec2& max, float logoSize) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float titleSize = std::round(ImGui::GetFontSize() * 2.0f);
    const ImVec2 ts = boldFont()->CalcTextSizeA(titleSize, FLT_MAX, 0.0f, "MistyFile");
    const float gap = em(0.8f);
    const float width = logoSize + gap + ts.x;
    const float x = std::floor((min.x + max.x - width) * 0.5f);
    const float midY = (min.y + max.y) * 0.5f;
    drawAppLogo(dl, ImVec2(x, std::floor(midY - logoSize * 0.5f)), logoSize);
    dl->AddText(boldFont(), titleSize, ImVec2(x + logoSize + gap, std::floor(midY - ts.y * 0.5f)), col::kText,
                "MistyFile");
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

bool Home::card(const char* id, AppMode mode, Glyph glyph, const std::string& title, const std::string& sub,
                const ImVec2& pos, float size) {
    if (focusPending_ && mode == focusMode_) focusNext();
    ImGui::SetCursorScreenPos(pos);
    const ItemResult r = item(id, size, size);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float rounding = em(0.8f);
    dl->AddRectFilled(r.min, r.max, r.focused ? col::kHighlightBg : IM_COL32(58, 58, 58, 255), rounding);
    if (r.hovered && !r.focused) dl->AddRectFilled(r.min, r.max, col::kHover, rounding);
    if (r.focused) drawHighlight(r.min, r.max, rounding);

    const float cx = (r.min.x + r.max.x) * 0.5f;
    drawGlyph(dl, glyph, ImVec2(cx, r.min.y + size * 0.38f), size * 0.34f, r.focused ? col::kTeal : col::kText);
    const float inner = size - em(1.6f);
    centeredText(dl, boldFont(), ImGui::GetFontSize() * 1.3f, cx, r.min.y + size * 0.65f,
                 r.focused ? col::kTeal : col::kText, title, inner);
    centeredText(dl, ImGui::GetFont(), ImGui::GetFontSize(), cx, r.min.y + size * 0.65f + em(1.9f), col::kTextDim,
                 sub, inner);
    return r.pressed;
}

bool Home::draw(AppMode& chosen) {
    beginScreen("##home");
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 min = vp->Pos;
    const ImVec2 max(vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y);
    const float headerH = em(sw() ? 6.5f : 6.0f);
    const float footerH = em(sw() ? 3.0f : 2.4f);
    drawTitle(min, ImVec2(max.x, min.y + headerH), em(2.6f));

    // Question, puis les deux cases, centrées dans la place qui reste.
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float questionH = em(2.2f);
    const float midTop = min.y + headerH;
    const float midH = (max.y - footerH) - midTop;
    const float gap = em(2.0f);
    const float size = std::floor(std::min({(midH - questionH) * 0.82f, (max.x - min.x - gap) * 0.28f, em(18.0f)}));
    const float blockH = questionH + size;
    const float top = std::floor(midTop + (midH - blockH) * 0.5f);
    const float cx = (min.x + max.x) * 0.5f;
    centeredText(dl, ImGui::GetFont(), ImGui::GetFontSize(), cx, top, col::kTextDim,
                 tr("How do you want to sync your save data?"), max.x - min.x);

    const float left = std::floor(cx - size - gap * 0.5f);
    bool picked = false;
    if (card("##cloud", AppMode::Cloud, Glyph::Cloud, "Google Drive", tr("Remote backup"), ImVec2(left, top + questionH),
             size)) {
        chosen = AppMode::Cloud;
        picked = true;
    }
    if (card("##local", AppMode::Local, Glyph::Wifi, tr("Local network"), tr("PC and Switch on the same network"),
             ImVec2(left + size + gap, top + questionH), size)) {
        chosen = AppMode::Local;
        picked = true;
    }
    cancelFocusNext();
    focusPending_ = false;

    drawFooter(ImVec2(min.x, max.y - footerH), max);
    ImGui::End();
    if (picked) {
        focusMode_ = chosen;
        backFocus_ = true;
    }
    return picked;
}

bool Home::drawCloudSoon() {
    beginScreen("##cloudsoon");
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 min = vp->Pos;
    const ImVec2 max(vp->Pos.x + vp->Size.x, vp->Pos.y + vp->Size.y);
    const float headerH = em(sw() ? 6.5f : 6.0f);
    const float footerH = em(sw() ? 3.0f : 2.4f);
    drawTitle(min, ImVec2(max.x, min.y + headerH), em(2.6f));

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float cx = (min.x + max.x) * 0.5f;
    const float width = std::min(max.x - min.x - em(4.0f), em(30.0f));
    float y = min.y + headerH + em(2.0f);
    drawGlyph(dl, Glyph::Cloud, ImVec2(cx, y + em(2.5f)), em(5.0f), col::kText);
    y += em(5.5f);
    y += centeredText(dl, boldFont(), ImGui::GetFontSize() * 1.45f, cx, y, col::kText, tr("Coming soon"), width);
    y += em(0.8f);
    // Texte centré : bloc aussi large que le texte (au plus width), retour à la ligne au besoin.
    const char* text = tr("Syncing with Google Drive is being built: it arrives in a coming version.");
    const float blockW = std::min(width, ImGui::CalcTextSize(text).x);
    ImGui::SetCursorScreenPos(ImVec2(std::floor(cx - blockW * 0.5f), y));
    ImGui::PushTextWrapPos(ImGui::GetCursorPos().x + blockW + 1.0f);
    ImGui::PushStyleColor(ImGuiCol_Text, col::kTextDim);
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
    ImGui::PopTextWrapPos();

    const std::string label = tr("Back to home");
    ImGui::SetCursorScreenPos(ImVec2(std::floor(cx - buttonWidth(label.c_str()) * 0.5f), ImGui::GetCursorScreenPos().y + em(1.5f)));
    if (backFocus_) focusNext();
    bool back = button(label.c_str(), ButtonStyle::Primary);
    cancelFocusNext();
    backFocus_ = false;
    back = back || backPressed();

    // Pied de page : version, et B pour revenir.
    const ImVec2 fmin(min.x, max.y - footerH);
    const float margin = em(1.3f);
    dl->AddLine(ImVec2(fmin.x + margin, fmin.y), ImVec2(max.x - margin, fmin.y), col::kHeaderLine);
    const float fy = std::floor((fmin.y + max.y - ImGui::GetFontSize()) * 0.5f);
    dl->AddText(ImVec2(fmin.x + margin, fy), col::kTextFaint, ("MistyFile " + version_).c_str());
    if (sw()) {
        float right = max.x - margin;
        const std::pair<const char*, std::string> hints[] = {{"A", "OK"}, {"B", tr("Back")}};
        for (const auto& [letter, hint] : hints) {
            right -= buttonHintWidth(letter, hint);
            drawButtonHint(dl, ImVec2(right, fy), letter, hint);
            right -= em(1.4f);
        }
    }
    ImGui::End();
    if (back) focusPending_ = true;  // de retour sur l'accueil : curseur sur la case Drive
    return back;
}

}  // namespace sb::ui
