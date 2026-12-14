#include "widgets.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>

#include "imgui_internal.h"
#include "sound.hpp"
#include "texts.hpp"

namespace sb::ui {
namespace {

Device g_device = Device::Pc;
ImFont* g_regular = nullptr;
ImFont* g_bold = nullptr;
Buttons g_buttons;
int g_focusFrom = -1;   // image à partir de laquelle le prochain élément prend le focus
bool g_focusOrDisabled = false;           // faute d'élément actif, un élément grisé le prendra
ImGuiID g_fallbackId = 0;                 // premier élément grisé rencontré pendant la recherche
ImGuiWindow* g_fallbackWindow = nullptr;
bool g_dragScroll = false;
int g_zone = 0;
int g_focusZone = 0;
int g_lastFocusZone = 0;
ImGuiID g_focusId = 0;
int g_focusIdFrame = 0;
void (*g_ellipsizeHook)(const std::string&) = nullptr;  // tests : textes raccourcis

ImU32 withAlpha(ImU32 c, float alpha) {
    const ImU32 a = static_cast<ImU32>(((c >> IM_COL32_A_SHIFT) & 0xFF) * alpha);
    return (c & ~IM_COL32_A_MASK) | (a << IM_COL32_A_SHIFT);
}

ImU32 lerpColor(ImU32 a, ImU32 b, float t) {
    auto ch = [&](int shift) {
        const float x = static_cast<float>((a >> shift) & 0xFF);
        const float y = static_cast<float>((b >> shift) & 0xFF);
        return static_cast<ImU32>(x + (y - x) * t) << shift;
    };
    return ch(IM_COL32_R_SHIFT) | ch(IM_COL32_G_SHIFT) | ch(IM_COL32_B_SHIFT) | ch(IM_COL32_A_SHIFT);
}

void textCenteredIn(ImDrawList* dl, ImFont* font, float size, const ImVec2& min, const ImVec2& max, ImU32 color,
                    const char* text, const char* end = nullptr) {
    size = std::round(size);  // taille entière : texte net (sinon glyphes étirés)
    const ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text, end);
    dl->AddText(font, size, ImVec2(std::floor((min.x + max.x - ts.x) * 0.5f), std::floor((min.y + max.y - ts.y) * 0.5f)),
                color, text, end);
}

float rowHeight() { return em(isSwitch() ? 2.85f : 2.45f); }

float textWidth(const std::string& text) {
    return ImGui::GetFont()->CalcTextSizeA(std::round(ImGui::GetFontSize()), FLT_MAX, 0.0f, text.c_str(),
                                           text.c_str() + text.size()).x;
}

float linesWidth(const std::vector<std::string>& lines) {
    float w = 0.0f;
    for (const std::string& l : lines) w = std::max(w, textWidth(l));
    return w;
}

// Lignes l'une sous l'autre, centrées verticalement sur midY ; alignées à gauche sur x (à droite
// sur x si right).
void drawLines(ImDrawList* dl, const std::vector<std::string>& lines, float x, float midY, ImU32 color,
               bool right = false) {
    const float lineH = ImGui::GetFontSize();
    float y = midY - lineH * static_cast<float>(lines.size()) * 0.5f;
    for (const std::string& l : lines) {
        const float lx = right ? x - textWidth(l) : x;
        dl->AddText(ImVec2(std::floor(lx), std::floor(y)), color, l.c_str(), l.c_str() + l.size());
        y += lineH;
    }
}

// Libellé à gauche, valeur à droite. S'ils ne tiennent pas côte à côte, chacun passe à la ligne
// dans sa colonne ; le libellé garde au moins labelShare de la largeur.
struct PairLines {
    std::vector<std::string> label, value;
    float rows() const { return static_cast<float>(std::max<size_t>(1, std::max(label.size(), value.size()))); }
};

PairLines pairLines(const std::string& label, const std::string& value, float width, float gap, float labelShare) {
    PairLines p;
    if (value.empty()) {
        p.label = wrapText(label, width);
        return p;
    }
    const float vw = textWidth(value);
    if (textWidth(label) + gap + vw <= width) {
        p.label.push_back(label);
        p.value.push_back(value);
        return p;
    }
    p.label = wrapText(label, std::max(width * labelShare, width - vw - gap));
    p.value = wrapText(value, width - linesWidth(p.label) - gap);
    return p;
}

// Ligne à libellé et description (listRowSub, optionRow) : hauteur pour deux lignes, plus une
// ligne par ligne de texte en plus.
float subRowHeight(size_t textLines) {
    const float lineH = ImGui::GetFontSize();
    return lineH * 2.2f + em(isSwitch() ? 1.1f : 0.9f) + lineH * static_cast<float>(std::max<size_t>(textLines, 2) - 2);
}

// Libellé puis description, centrés ensemble sur midY.
void drawLabelSub(ImDrawList* dl, const std::vector<std::string>& label, const std::vector<std::string>& sub, float x,
                  float midY, ImU32 labelColor, ImU32 subColor) {
    const float lineH = ImGui::GetFontSize();
    const float gap = lineH * 0.16f;
    const float labelH = lineH * static_cast<float>(label.size());
    const float top = midY - (labelH + gap + lineH * static_cast<float>(sub.size())) * 0.5f;
    drawLines(dl, label, x, top + labelH * 0.5f, labelColor);
    drawLines(dl, sub, x, top + labelH + gap + lineH * static_cast<float>(sub.size()) * 0.5f, subColor);
}

}  // namespace

// ================================================================= Mise en place

void setup(Device device, ImFont* regular, ImFont* bold) {
    g_device = device;
    textView().console = device == Device::Switch;
    g_regular = regular;
    g_bold = bold ? bold : regular;

    ImGuiStyle& s = ImGui::GetStyle();
    const bool sw = device == Device::Switch;
    s.WindowPadding = ImVec2(0, 0);
    s.WindowRounding = 0.0f;
    s.WindowBorderSize = 0.0f;
    s.ChildRounding = 0.0f;
    s.ChildBorderSize = 0.0f;
    s.PopupRounding = 12.0f;
    s.PopupBorderSize = 0.0f;
    s.FramePadding = sw ? ImVec2(14, 10) : ImVec2(10, 7);
    s.FrameRounding = 6.0f;
    s.ItemSpacing = sw ? ImVec2(12, 10) : ImVec2(10, 8);
    s.ItemInnerSpacing = ImVec2(8, 6);
    s.ScrollbarSize = sw ? 8.0f : 12.0f;
    s.ScrollbarRounding = 6.0f;
    s.GrabRounding = 6.0f;
    s.DisabledAlpha = 0.4f;
    s.AntiAliasedLinesUseTex = false;  // rendu logiciel : lignes en triangles simples

    ImVec4* c = s.Colors;
    auto v = [](ImU32 col) { return ImGui::ColorConvertU32ToFloat4(col); };
    c[ImGuiCol_Text] = v(col::kText);
    c[ImGuiCol_TextDisabled] = v(col::kTextDim);
    c[ImGuiCol_WindowBg] = v(col::kBg);
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_PopupBg] = v(IM_COL32(40, 40, 40, 255));
    c[ImGuiCol_Border] = v(col::kLine);
    c[ImGuiCol_FrameBg] = v(IM_COL32(64, 64, 64, 255));
    c[ImGuiCol_FrameBgHovered] = v(IM_COL32(72, 72, 72, 255));
    c[ImGuiCol_FrameBgActive] = v(IM_COL32(78, 78, 78, 255));
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = v(IM_COL32(100, 100, 100, 255));
    c[ImGuiCol_ScrollbarGrabHovered] = v(IM_COL32(120, 120, 120, 255));
    c[ImGuiCol_ScrollbarGrabActive] = v(IM_COL32(140, 140, 140, 255));
    c[ImGuiCol_Separator] = v(col::kLine);
    c[ImGuiCol_Button] = v(col::kButton);
    c[ImGuiCol_ButtonHovered] = v(col::kButtonHover);
    c[ImGuiCol_ButtonActive] = v(col::kButton);
    c[ImGuiCol_CheckMark] = v(col::kTeal);
    c[ImGuiCol_SliderGrab] = v(col::kPrimary);
    c[ImGuiCol_SliderGrabActive] = v(col::kPrimaryHover);
    c[ImGuiCol_TextSelectedBg] = v(IM_COL32(0, 140, 175, 140));
    c[ImGuiCol_NavCursor] = v(col::kTeal);
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0, 0, 0, 0.62f);
    c[ImGuiCol_PlotHistogram] = v(col::kPrimary);

    ImGuiIO& io = ImGui::GetIO();
    io.ConfigNavEscapeClearFocusItem = false;
    io.ConfigNavEscapeClearFocusWindow = false;
}

Device device() { return g_device; }
bool isSwitch() { return g_device == Device::Switch; }
ImFont* boldFont() { return g_bold ? g_bold : ImGui::GetFont(); }
float em(float n) { return ImGui::GetFontSize() * n; }

void beginFrame() {
    g_lastFocusZone = g_focusZone;
    g_focusZone = 0;
    g_zone = 0;
    const ImGuiIO& io = ImGui::GetIO();
    if (!io.MouseDown[0] && !io.MouseReleased[0]) g_dragScroll = false;
    // Demandes de focus périmées : plus de 3 images, ou faites dans un autre contexte ImGui
    // (son compteur d'images repart de 0 : une demande « future » n'existe pas).
    const int frame = ImGui::GetFrameCount();
    if (g_focusFrom >= 0 && (frame > g_focusFrom + 3 || frame < g_focusFrom)) g_focusFrom = -1;
    if (g_focusId != 0 && (frame > g_focusIdFrame + 3 || frame < g_focusIdFrame)) g_focusId = 0;
    cursorSounds();
}

Buttons& buttons() { return g_buttons; }

bool backPressed() {
    bool pressed = g_buttons.back;
    g_buttons.back = false;
    if (!isSwitch() && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) pressed = true;
    return pressed;
}

void focusNext(bool orDisabled) {
    g_focusFrom = ImGui::GetFrameCount();
    g_focusOrDisabled = orDisabled;
    g_fallbackId = 0;
}
void cancelFocusNext() {
    g_focusFrom = -1;
    g_fallbackId = 0;
}
void endFocusNext() {
    if (g_focusFrom >= 0 && ImGui::GetFrameCount() >= g_focusFrom && g_fallbackId != 0) {
        ImGui::SetFocusID(g_fallbackId, g_fallbackWindow);
        ImGui::SetNavCursorVisible(true);
        g_focusZone = g_zone;
    }
    cancelFocusNext();
}
void focusId(ImGuiID id) {
    g_focusId = id;
    g_focusIdFrame = ImGui::GetFrameCount();
}
ImGuiID currentFocusId() { return GImGui->NavCursorVisible ? GImGui->NavId : 0; }
void setZone(int zone) { g_zone = zone; }
int focusZone() { return g_focusZone; }
int lastFocusZone() { return g_lastFocusZone; }

void touchScroll() {
    if (!isSwitch()) return;
    const ImGuiIO& io = ImGui::GetIO();
    ImGuiWindow* w = ImGui::GetCurrentWindow();
    if (!io.MouseDown[0] || !w->InnerRect.Contains(io.MouseClickedPos[0])) return;
    if (!ImGui::IsMouseDragging(ImGuiMouseButton_Left, em(0.5f)) && !g_dragScroll) return;
    if (w->ScrollMax.y <= 0.0f) return;
    ImGui::SetScrollY(std::clamp(w->Scroll.y - io.MouseDelta.y, 0.0f, w->ScrollMax.y));
    g_dragScroll = true;
}

bool dragScrolling() { return g_dragScroll; }

unsigned DirectionFilter::update(unsigned held) {
    blocked_ &= held;  // relâchée : de nouveau utilisable
    if (kept_ & held) {
        blocked_ |= held & ~kept_;
        return kept_;
    }
    kept_ = 0;
    const unsigned fresh = held & ~blocked_;
    for (unsigned d : {kDirUp, kDirDown, kDirLeft, kDirRight}) {
        if (fresh & d) {
            kept_ = d;
            break;
        }
    }
    blocked_ |= held & ~kept_;
    return kept_;
}

// ================================================================= Éléments

ItemResult item(const char* id, float width, float height, bool enabled) {
    ItemResult r;
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems) return r;
    if (width <= 0.0f) width = std::max(1.0f, ImGui::GetContentRegionAvail().x);
    const ImGuiID gid = window->GetID(id);
    const ImVec2 pos = window->DC.CursorPos;
    const ImRect bb(pos, ImVec2(pos.x + width, pos.y + height));
    r.min = bb.Min;
    r.max = bb.Max;
    ImGui::ItemSize(bb.GetSize());
    // Switch : un élément grisé reste accessible au curseur (A n'y fait rien). Sinon, une page
    // où tout est grisé (hors ligne) n'aurait rien pour garder le curseur, qui repartirait à gauche.
    const bool navigable = enabled || isSwitch();
    if (!navigable) ImGui::BeginDisabled();
    if (ImGui::ItemAdd(bb, gid)) {
        bool held = false;
        r.pressed = ImGui::ButtonBehavior(bb, gid, &r.hovered, &held, 0);
        const bool searching = g_focusFrom >= 0 && ImGui::GetFrameCount() >= g_focusFrom;
        if (searching && !enabled && navigable && g_focusOrDisabled && g_fallbackId == 0) {
            g_fallbackId = gid;  // repli, si aucun élément actif ne suit
            g_fallbackWindow = window;
        }
        const bool wantFocus = (searching && enabled) || (g_focusId != 0 && g_focusId == gid);
        if (navigable && wantFocus) {
            ImGui::FocusItem();
            // FocusItem() n'agit qu'à l'image suivante, et ImGui l'annule si l'élément qui a
            // le focus est dessiné plus loin dans une autre fenêtre (la page après la liste).
            ImGui::SetFocusID(gid, window);
            ImGui::SetNavCursorVisible(true);
            cancelFocusNext();
            g_focusId = 0;
        }
        r.focused = ImGui::IsItemFocused() && GImGui->NavCursorVisible;
        if (r.focused) g_focusZone = g_zone;
    }
    if (!navigable) ImGui::EndDisabled();
    const bool tapped = r.pressed && !g_dragScroll;
    if (g_dragScroll || !enabled) {
        r.pressed = false;
        r.hovered = false;
    }
    if (tapped) playSound(enabled ? Sound::Select : Sound::Bump);  // grisé (Switch) : A n'y fait rien
    return r;
}

void drawHighlight(const ImVec2& min, const ImVec2& max, float rounding) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float t = 0.5f + 0.5f * std::sin(static_cast<float>(ImGui::GetTime()) * 4.2f);
    const ImU32 border = lerpColor(IM_COL32(0, 170, 235, 255), IM_COL32(110, 245, 250, 255), t);
    const float th = std::max(2.0f, em(0.16f));
    dl->AddRect(ImVec2(min.x - th * 0.5f, min.y - th * 0.5f), ImVec2(max.x + th * 0.5f, max.y + th * 0.5f), border,
                rounding + th * 0.5f, th);
}

bool listRow(const char* id, const std::string& label, const std::string& value, ImU32 valueColor, bool enabled,
             ImU32 labelColor) {
    const float pad = em(0.9f);
    const float width = std::max(1.0f, ImGui::GetContentRegionAvail().x) - pad * 2.0f;
    const PairLines lines = pairLines(label, value, width, pad, 0.45f);
    const float lineH = ImGui::GetFontSize();
    const ItemResult r = item(id, 0.0f, rowHeight() + lineH * (lines.rows() - 1.0f), enabled);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float alpha = enabled ? 1.0f : 0.4f;
    if (r.focused) {
        dl->AddRectFilled(r.min, r.max, col::kHighlightBg, 4.0f);
        drawHighlight(r.min, r.max);
    } else {
        if (r.hovered && enabled) dl->AddRectFilled(r.min, r.max, col::kHover, 4.0f);
        dl->AddLine(ImVec2(r.min.x + pad * 0.4f, r.max.y - 0.5f), ImVec2(r.max.x - pad * 0.4f, r.max.y - 0.5f), col::kLine);
    }
    const float midY = (r.min.y + r.max.y) * 0.5f;
    drawLines(dl, lines.label, r.min.x + pad, midY, withAlpha(labelColor, alpha));
    drawLines(dl, lines.value, r.max.x - pad, midY, withAlpha(valueColor, alpha), true);
    return r.pressed;
}

void infoRow(const std::string& label, const std::string& value, ImU32 valueColor) {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = std::max(1.0f, ImGui::GetContentRegionAvail().x);
    const float pad = em(0.9f);
    const PairLines lines = pairLines(label, value, w - pad * 2.0f, pad, 0.5f);
    const float h = rowHeight() + ImGui::GetFontSize() * (lines.rows() - 1.0f);
    ImGui::Dummy(ImVec2(w, h));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddLine(ImVec2(p.x + pad * 0.4f, p.y + h - 0.5f), ImVec2(p.x + w - pad * 0.4f, p.y + h - 0.5f), col::kLine);
    const float midY = p.y + h * 0.5f;
    drawLines(dl, lines.label, p.x + pad, midY, col::kTextDim);
    drawLines(dl, lines.value, p.x + w - pad, midY, valueColor, true);
}

bool listRowSub(const char* id, const std::string& label, const std::string& sub, const std::string& value,
                ImU32 valueColor, bool enabled) {
    const float pad = em(0.9f);
    const float width = std::max(1.0f, ImGui::GetContentRegionAvail().x) - pad * 2.0f;
    std::vector<std::string> valueLines;
    float valueW = 0.0f;
    if (!value.empty()) {
        valueLines = wrapText(value, width * 0.5f);
        valueW = linesWidth(valueLines) + pad;
    }
    const std::vector<std::string> labelLines = wrapText(label, width - valueW);
    const std::vector<std::string> subLines = wrapText(sub, width - valueW);
    const ItemResult r =
        item(id, 0.0f, subRowHeight(std::max(labelLines.size() + subLines.size(), valueLines.size())), enabled);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float alpha = enabled ? 1.0f : 0.4f;
    if (r.focused) {
        dl->AddRectFilled(r.min, r.max, col::kHighlightBg, 4.0f);
        drawHighlight(r.min, r.max);
    } else {
        if (r.hovered && enabled) dl->AddRectFilled(r.min, r.max, col::kHover, 4.0f);
        dl->AddLine(ImVec2(r.min.x + pad * 0.4f, r.max.y - 0.5f), ImVec2(r.max.x - pad * 0.4f, r.max.y - 0.5f), col::kLine);
    }
    const float midY = (r.min.y + r.max.y) * 0.5f;
    drawLines(dl, valueLines, r.max.x - pad, midY, withAlpha(valueColor, alpha), true);
    drawLabelSub(dl, labelLines, subLines, r.min.x + pad, midY, withAlpha(col::kText, alpha),
                 withAlpha(col::kTextDim, alpha));
    return r.pressed;
}

bool optionRow(const char* id, const std::string& label, const std::string& sub, bool checked, bool enabled) {
    const float pad = em(0.9f);
    const float width = std::max(1.0f, ImGui::GetContentRegionAvail().x) - pad * 3.0f - em(1.2f);
    const std::vector<std::string> labelLines = wrapText(label, width);
    std::vector<std::string> subLines;
    if (!sub.empty()) subLines = wrapText(sub, width);
    const float lineH = ImGui::GetFontSize();
    const float h = sub.empty() ? rowHeight() + lineH * static_cast<float>(labelLines.size() - 1)
                                : subRowHeight(labelLines.size() + subLines.size());
    const ItemResult r = item(id, 0.0f, h, enabled);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float alpha = enabled ? 1.0f : 0.4f;
    if (r.focused) {
        dl->AddRectFilled(r.min, r.max, col::kHighlightBg, 4.0f);
        drawHighlight(r.min, r.max);
    } else {
        if (r.hovered && enabled) dl->AddRectFilled(r.min, r.max, col::kHover, 4.0f);
        dl->AddLine(ImVec2(r.min.x + pad * 0.4f, r.max.y - 0.5f), ImVec2(r.max.x - pad * 0.4f, r.max.y - 0.5f), col::kLine);
    }
    const float midY = (r.min.y + r.max.y) * 0.5f;
    const ImU32 labelColor = checked ? col::kTeal : col::kText;
    if (sub.empty()) {
        drawLines(dl, labelLines, r.min.x + pad, midY, withAlpha(labelColor, alpha));
    } else {
        drawLabelSub(dl, labelLines, subLines, r.min.x + pad, midY, withAlpha(labelColor, alpha),
                     withAlpha(col::kTextDim, alpha));
    }
    if (checked) {
        // Coche turquoise à droite.
        const float s = em(0.55f);
        const ImVec2 c(r.max.x - pad - s, midY);
        const ImVec2 pts[3] = {ImVec2(c.x - s * 0.9f, c.y), ImVec2(c.x - s * 0.25f, c.y + s * 0.65f),
                               ImVec2(c.x + s * 0.95f, c.y - s * 0.7f)};
        dl->AddPolyline(pts, 3, withAlpha(col::kTeal, alpha), std::max(2.0f, em(0.14f)));
    }
    return r.pressed;
}

float buttonWidth(const char* label) {
    const char* end = ImGui::FindRenderedTextEnd(label);
    return ImGui::CalcTextSize(label, end).x + em(isSwitch() ? 2.0f : 1.6f);
}

float buttonHeight() { return em(isSwitch() ? 2.25f : 1.95f); }

bool button(const char* label, ButtonStyle style, float width, bool enabled) {
    const float h = buttonHeight();
    if (width <= 0.0f) width = buttonWidth(label);
    const ItemResult r = item(label, width, h, enabled);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImU32 bg = style == ButtonStyle::Primary  ? (r.hovered ? col::kPrimaryHover : col::kPrimary)
               : style == ButtonStyle::Danger ? (r.hovered ? IM_COL32(150, 52, 52, 255) : IM_COL32(122, 42, 42, 255))
                                              : (r.hovered ? col::kButtonHover : col::kButton);
    const float alpha = enabled ? 1.0f : 0.4f;
    const float rounding = h * 0.5f;
    dl->AddRectFilled(r.min, r.max, withAlpha(bg, alpha), rounding);
    if (r.focused) drawHighlight(r.min, r.max, rounding);
    const char* end = ImGui::FindRenderedTextEnd(label);
    textCenteredIn(dl, ImGui::GetFont(), ImGui::GetFontSize(), r.min, r.max, withAlpha(col::kText, alpha), label, end);
    return r.pressed;
}

void sectionTitle(const std::string& text) {
    spacing(0.9f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float pad = em(0.9f);
    dl->AddText(ImVec2(p.x + pad * 0.4f, p.y), col::kTextDim, text.c_str());
    ImGui::Dummy(ImVec2(1.0f, ImGui::GetFontSize() + em(0.45f)));
    const ImVec2 q = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    dl->AddLine(ImVec2(q.x + pad * 0.4f, q.y - em(0.2f)), ImVec2(q.x + w - pad * 0.4f, q.y - em(0.2f)), col::kLine);
}

void textDim(const std::string& text, bool wrap) { textColored(col::kTextDim, text, wrap); }

void textColored(ImU32 color, const std::string& text, bool wrap) {
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    if (wrap) {
        // Passage à la ligne fait ici : il garde chaque signe avec son mot (« Conflit : »).
        std::string shown;
        for (const std::string& l : wrapText(text, std::max(1.0f, ImGui::GetContentRegionAvail().x))) {
            shown += l;
            shown += '\n';
        }
        shown.pop_back();  // wrapText renvoie toujours au moins une ligne
        ImGui::TextUnformatted(shown.c_str(), shown.c_str() + shown.size());
    } else {
        ImGui::TextUnformatted(text.c_str());
    }
    ImGui::PopStyleColor();
}

void bigTitle(const std::string& text, float scale) {
    ImGui::PushFont(boldFont(), ImGui::GetStyle().FontSizeBase * scale);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopFont();
}

void separator() {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    dl->AddLine(ImVec2(p.x, p.y), ImVec2(p.x + w, p.y), col::kLine);
    ImGui::Dummy(ImVec2(1.0f, 1.0f));
}

void spacing(float ems) { ImGui::Dummy(ImVec2(1.0f, em(ems))); }

void drawGameIcon(ImDrawList* dl, ImTextureID tex, const std::string& name, const ImVec2& min, float size) {
    const ImVec2 max(min.x + size, min.y + size);
    const float rounding = size * 0.08f;
    if (tex != ImTextureID_Invalid) {
        dl->AddImageRounded(tex, min, max, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, rounding);
        return;
    }
    // Pas d'image (homebrew sans icône...) : le logo de l'app.
    (void)name;
    drawAppLogo(dl, min, size);
}

namespace {
ImTextureID g_logoSmall = ImTextureID_Invalid;
ImTextureID g_logoLarge = ImTextureID_Invalid;
}  // namespace

void setAppLogoTextures(ImTextureID small, ImTextureID large) {
    g_logoSmall = small;
    g_logoLarge = large;
}

void drawAppLogo(ImDrawList* dl, const ImVec2& min, float size) {
    const ImVec2 max(min.x + size, min.y + size);
    // Le logo en image (tools/logo.png) ; la petite version pour les petites tailles (plus net).
    ImTextureID tex = size <= 80.0f ? g_logoSmall : g_logoLarge;
    if (tex == ImTextureID_Invalid) tex = g_logoSmall != ImTextureID_Invalid ? g_logoSmall : g_logoLarge;
    if (tex != ImTextureID_Invalid) {
        dl->AddImageRounded(tex, min, max, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, size * 0.18f);
        return;
    }
    // Pas encore d'image (avant la première image de l'écran) : nuage dessiné.
    const float rounding = size * 0.2f;
    const ImU32 top = IM_COL32(24, 160, 214, 255);
    const ImU32 bottom = IM_COL32(18, 104, 176, 255);
    dl->AddRectFilled(min, max, top, rounding);
    dl->AddRectFilled(ImVec2(min.x, min.y + size * 0.5f), max, bottom, rounding, ImDrawFlags_RoundCornersBottom);
    drawGlyph(dl, Glyph::Cloud, ImVec2(min.x + size * 0.5f, min.y + size * 0.5f), size * 0.62f,
              IM_COL32(255, 255, 255, 255));
}

void drawGlyph(ImDrawList* dl, Glyph glyph, const ImVec2& c, float size, ImU32 color) {
    const float s = size * 0.5f;
    const float th = std::max(1.5f, size * 0.07f);
    switch (glyph) {
        case Glyph::AllGames: {
            const float g = s * 0.12f;
            const float w = (s * 1.5f - g) * 0.5f;
            const ImVec2 o(c.x - s * 0.75f, c.y - s * 0.75f);
            for (int i = 0; i < 4; ++i) {
                const float x = o.x + (i % 2) * (w + g);
                const float y = o.y + (i / 2) * (w + g);
                dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + w), color, w * 0.2f);
            }
            break;
        }
        case Glyph::Add:
            dl->AddCircle(c, s * 0.8f, color, 0, th);
            dl->AddLine(ImVec2(c.x - s * 0.4f, c.y), ImVec2(c.x + s * 0.4f, c.y), color, th);
            dl->AddLine(ImVec2(c.x, c.y - s * 0.4f), ImVec2(c.x, c.y + s * 0.4f), color, th);
            break;
        case Glyph::Settings: {
            for (int i = 0; i < 8; ++i) {
                const float a = static_cast<float>(i) * 3.14159265f / 4.0f;
                const ImVec2 d(std::cos(a), std::sin(a));
                dl->AddLine(ImVec2(c.x + d.x * s * 0.45f, c.y + d.y * s * 0.45f),
                            ImVec2(c.x + d.x * s * 0.85f, c.y + d.y * s * 0.85f), color, th * 1.6f);
            }
            dl->AddCircle(c, s * 0.52f, color, 0, th * 1.4f);
            dl->AddCircleFilled(c, s * 0.2f, color);
            break;
        }
        case Glyph::Log:
            for (int i = 0; i < 4; ++i) {
                const float y = c.y - s * 0.6f + i * s * 0.4f;
                dl->AddLine(ImVec2(c.x - s * 0.75f, y), ImVec2(c.x + (i == 3 ? s * 0.2f : s * 0.75f), y), color, th);
            }
            break;
        case Glyph::Backup:
            dl->AddCircle(c, s * 0.8f, color, 0, th);
            dl->AddLine(c, ImVec2(c.x, c.y - s * 0.5f), color, th);
            dl->AddLine(c, ImVec2(c.x + s * 0.35f, c.y + s * 0.2f), color, th);
            break;
        case Glyph::Connect:
            dl->AddCircle(ImVec2(c.x - s * 0.3f, c.y), s * 0.45f, color, 0, th);
            dl->AddCircle(ImVec2(c.x + s * 0.3f, c.y), s * 0.45f, color, 0, th);
            break;
        case Glyph::Cloud: {
            // Nuage : trois bosses posées sur une base arrondie.
            const float h = s * 0.62f;
            dl->AddRectFilled(ImVec2(c.x - s * 0.85f, c.y + s * 0.02f), ImVec2(c.x + s * 0.85f, c.y + s * 0.02f + h),
                              color, h * 0.5f);
            dl->AddCircleFilled(ImVec2(c.x - s * 0.42f, c.y + s * 0.12f), s * 0.38f, color);
            dl->AddCircleFilled(ImVec2(c.x + s * 0.1f, c.y - s * 0.14f), s * 0.52f, color);
            dl->AddCircleFilled(ImVec2(c.x + s * 0.55f, c.y + s * 0.2f), s * 0.32f, color);
            break;
        }
        case Glyph::Wifi: {
            // Réseau sans fil : un point et trois arcs au-dessus.
            const ImVec2 o(c.x, c.y + s * 0.62f);
            const float a0 = -3.14159265f * 0.75f, a1 = -3.14159265f * 0.25f;
            for (int i = 1; i <= 3; ++i) {
                dl->PathArcTo(o, s * 0.42f * static_cast<float>(i), a0, a1, 24);
                dl->PathStroke(color, th * 1.5f);
            }
            dl->AddCircleFilled(o, th * 1.8f, color);
            break;
        }
        case Glyph::Home: {
            // Maison : toit en pointe, murs, porte.
            const float top = c.y - s * 0.8f, eave = c.y - s * 0.1f, bottom = c.y + s * 0.75f;
            dl->AddLine(ImVec2(c.x - s * 0.9f, eave + s * 0.08f), ImVec2(c.x, top), color, th);
            dl->AddLine(ImVec2(c.x, top), ImVec2(c.x + s * 0.9f, eave + s * 0.08f), color, th);
            dl->AddLine(ImVec2(c.x - s * 0.62f, eave - s * 0.15f), ImVec2(c.x - s * 0.62f, bottom), color, th);
            dl->AddLine(ImVec2(c.x + s * 0.62f, eave - s * 0.15f), ImVec2(c.x + s * 0.62f, bottom), color, th);
            dl->AddLine(ImVec2(c.x - s * 0.62f, bottom), ImVec2(c.x + s * 0.62f, bottom), color, th);
            dl->AddRectFilled(ImVec2(c.x - s * 0.18f, c.y + s * 0.2f), ImVec2(c.x + s * 0.18f, bottom), color);
            break;
        }
        case Glyph::Tablet: {
            // Écran au milieu (vide), poignées pleines arrondies vers l'extérieur.
            const float w = s * 0.98f, h = s * 0.52f, grip = s * 0.36f, r = s * 0.2f;
            dl->AddRectFilled(ImVec2(c.x - w, c.y - h), ImVec2(c.x - w + grip, c.y + h), color, r,
                              ImDrawFlags_RoundCornersLeft);
            dl->AddRectFilled(ImVec2(c.x + w - grip, c.y - h), ImVec2(c.x + w, c.y + h), color, r,
                              ImDrawFlags_RoundCornersRight);
            dl->AddRect(ImVec2(c.x - w + grip, c.y - h + th * 0.5f), ImVec2(c.x + w - grip, c.y + h - th * 0.5f), color,
                        0.0f, th);
            break;
        }
        case Glyph::Clamshell: {
            // Deux moitiés réunies par la charnière ; écran du haut plus large que celui du bas.
            const float w = s * 0.78f, h = s * 0.78f, r = s * 0.14f, hinge = s * 0.07f;
            dl->AddRect(ImVec2(c.x - w, c.y - h - hinge), ImVec2(c.x + w, c.y - hinge), color, r, th);
            dl->AddRect(ImVec2(c.x - w, c.y + hinge), ImVec2(c.x + w, c.y + h + hinge), color, r, th);
            dl->AddRectFilled(ImVec2(c.x - w * 0.42f, c.y - hinge), ImVec2(c.x + w * 0.42f, c.y + hinge), color);
            dl->AddRectFilled(ImVec2(c.x - w * 0.68f, c.y - h * 0.78f - hinge), ImVec2(c.x + w * 0.68f, c.y - h * 0.24f - hinge),
                              color);
            dl->AddRectFilled(ImVec2(c.x - w * 0.48f, c.y + h * 0.24f + hinge), ImVec2(c.x + w * 0.48f, c.y + h * 0.78f + hinge),
                              color);
            break;
        }
    }
}

float buttonHintWidth(const char* letter, const std::string& label) {
    (void)letter;
    return em(1.25f) + em(0.35f) + ImGui::CalcTextSize(label.c_str()).x;
}

void drawButtonHint(ImDrawList* dl, const ImVec2& pos, const char* letter, const std::string& label) {
    const float r = em(0.62f);
    const float lineH = ImGui::GetFontSize();
    const ImVec2 c(pos.x + r, pos.y + lineH * 0.5f);
    dl->AddCircleFilled(c, r, col::kText);
    textCenteredIn(dl, boldFont(), lineH * 0.78f, ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r),
                   IM_COL32(45, 45, 45, 255), letter);
    dl->AddText(ImVec2(pos.x + r * 2.0f + em(0.35f), pos.y), col::kText, label.c_str());
}

void dot(ImDrawList* dl, const ImVec2& center, float radius, ImU32 color) { dl->AddCircleFilled(center, radius, color); }

void setEllipsizeHook(void (*hook)(const std::string& text)) { g_ellipsizeHook = hook; }

std::string ellipsize(const std::string& text, float width, ImFont* font, float size) {
    if (!font) font = ImGui::GetFont();
    if (size <= 0.0f) size = ImGui::GetFontSize();
    size = std::round(size);
    if (font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str(), text.c_str() + text.size()).x <= width) return text;
    if (g_ellipsizeHook) g_ellipsizeHook(text);
    const char* dots = "\xE2\x80\xA6";  // …
    const float limit = width - font->CalcTextSizeA(size, FLT_MAX, 0.0f, dots).x;
    float used = 0.0f;
    size_t keep = 0;
    size_t i = 0;
    while (i < text.size()) {
        size_t n = i + 1;
        while (n < text.size() && (static_cast<unsigned char>(text[n]) & 0xC0) == 0x80) ++n;
        used += font->CalcTextSizeA(size, FLT_MAX, 0.0f, text.c_str() + i, text.c_str() + n).x;
        if (used > limit) break;
        keep = n;
        i = n;
    }
    return text.substr(0, keep) + dots;
}

namespace {

// Peut-on passer à la ligne sur les espaces [sp, after) ? Pas devant un signe qui reste avec le mot
// d'avant (« Conflit : … »), ni après « « ».
bool canBreakAt(const std::string& text, size_t sp, size_t after) {
    static const char* const kGlued[] = {":", ";", "!", "?", ")", "\xC2\xBB" /* » */, "\xC2\xB7" /* · */,
                                         "\xE2\x80\xA6" /* … */};
    for (const char* g : kGlued) {
        if (text.compare(after, std::char_traits<char>::length(g), g) == 0) return false;
    }
    return !(sp >= 2 && text.compare(sp - 2, 2, "\xC2\xAB") == 0);
}

}  // namespace

std::vector<std::string> wrapText(const std::string& text, float width, ImFont* font, float size, int maxLines) {
    if (!font) font = ImGui::GetFont();
    if (size <= 0.0f) size = ImGui::GetFontSize();
    size = std::round(size);
    const char* s = text.c_str();
    auto widthOf = [&](size_t a, size_t b) { return font->CalcTextSizeA(size, FLT_MAX, 0.0f, s + a, s + b).x; };
    std::vector<std::string> lines;
    size_t start = 0;
    for (;;) {
        if (maxLines > 0 && static_cast<int>(lines.size()) == maxLines - 1) {
            std::string rest = text.substr(start);
            std::replace(rest.begin(), rest.end(), '\n', ' ');
            lines.push_back(ellipsize(rest, width, font, size));
            break;
        }
        const size_t stop = std::min(text.find('\n', start), text.size());  // fin du paragraphe
        if (stop == start || widthOf(start, stop) <= width) {
            lines.emplace_back(text, start, stop - start);
            if (stop == text.size()) break;
            start = stop + 1;
            continue;
        }
        // Plus longue ligne qui tient, coupée à un espace permis (à défaut, à n'importe quel espace).
        size_t end = std::string::npos, next = 0, looseEnd = std::string::npos, looseNext = 0;
        for (size_t sp = text.find(' ', start); sp < stop;) {
            size_t after = sp;
            while (after < stop && text[after] == ' ') ++after;
            if (sp > start) {
                if (widthOf(start, sp) > width) break;
                looseEnd = sp;
                looseNext = after;
                if (canBreakAt(text, sp, after)) {
                    end = sp;
                    next = after;
                }
            }
            sp = text.find(' ', after);
        }
        if (end == std::string::npos) {
            end = looseEnd;
            next = looseNext;
        }
        if (end == std::string::npos) {
            // Premier mot trop long : coupé entre deux lettres (au moins une par ligne).
            end = start;
            while (end < stop) {
                size_t n = end + 1;
                while (n < stop && (static_cast<unsigned char>(text[n]) & 0xC0) == 0x80) ++n;
                if (end > start && widthOf(start, n) > width) break;
                end = n;
            }
            next = end;
        }
        lines.emplace_back(text, start, end - start);
        start = next;
    }
    return lines;
}

}  // namespace sb::ui
