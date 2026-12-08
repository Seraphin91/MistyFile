#include "google_page.hpp"

#include <algorithm>
#include <chrono>

#include <cmath>

#include "i18n.hpp"
#include "imgui.h"
#include "qr.hpp"
#include "widgets.hpp"

namespace sb::ui {
namespace {

// QR code de l'adresse de la page de Google (calculé une fois par adresse). nullptr : trop longue.
const qr::Code* qrFor(const std::string& text) {
    static std::string cachedText;
    static qr::Code cached;
    static bool ok = false;
    if (text != cachedText) {
        cachedText = text;
        ok = qr::encode(text, cached);
    }
    return ok ? &cached : nullptr;
}

constexpr int kQuietZone = 4;  // marge blanche exigée autour du code, en modules

// Taille d'un module en pixels entiers (code net), pour un code d'environ 8 fois la taille du texte.
float qrModule(const qr::Code& code) {
    return std::max(2.0f, std::floor(em(8.0f) / static_cast<float>(code.size + 2 * kQuietZone) + 0.5f));
}

float qrSide(const qr::Code& code) { return qrModule(code) * static_cast<float>(code.size + 2 * kQuietZone); }

// Modules noirs sur fond blanc (même en thème sombre : c'est ce que lisent les téléphones).
void drawQr(const qr::Code& code) {
    const float module = qrModule(code);
    const float side = qrSide(code);
    ImVec2 p = ImGui::GetCursorScreenPos();
    p.x = std::floor(p.x);
    p.y = std::floor(p.y);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + side, p.y + side), IM_COL32_WHITE, module * 1.5f);
    const float origin = module * kQuietZone;
    for (int y = 0; y < code.size; ++y) {
        for (int x = 0; x < code.size;) {
            if (!code.dark(x, y)) {
                ++x;
                continue;
            }
            int end = x;
            while (end < code.size && code.dark(end, y)) ++end;  // une ligne de modules noirs d'un seul trait
            const ImVec2 a(p.x + origin + module * static_cast<float>(x), p.y + origin + module * static_cast<float>(y));
            dl->AddRectFilled(a, ImVec2(p.x + origin + module * static_cast<float>(end), a.y + module), IM_COL32_BLACK);
            x = end;
        }
    }
    ImGui::Dummy(ImVec2(side, side));
}

// « Ou scannez avec un téléphone » et le QR code de la page.
void qrBlock(const qr::Code& code) {
    textDim(tr("Or scan with a phone:"));
    spacing(0.2f);
    drawQr(code);
}

// Dernier texte copié : son bouton affiche « Copié » pendant 2 secondes.
struct Copied {
    const ImGuiContext* context = nullptr;
    std::string text;
    double until = 0.0;
};
Copied g_copied;

// Valeur à recopier (adresse de la page ou code), en gras, à la taille scale. Avec copyText (PC), un
// bouton « Copier » la suit : à sa droite, ou dessous s'il n'y a pas la place. link : la valeur est
// aussi un lien (souris, clavier, manette), souligné. Renvoie true quand le lien est activé.
bool copyableValue(const char* id, const std::string& shown, const std::string& copied, float scale, ImU32 color,
                   bool link, const std::function<bool(const std::string&)>& copyText) {
    const float fontSize = ImGui::GetStyle().FontSizeBase * scale;
    if (!link && !copyText) {  // Switch : la valeur seule
        ImGui::PushFont(boldFont(), fontSize);
        textColored(color, shown);
        ImGui::PopFont();
        return false;
    }
    ImGui::PushFont(boldFont(), fontSize);
    const ImVec2 size = ImGui::CalcTextSize(shown.c_str());
    ImGui::PopFont();
    const std::string copyLabel = tr("Copy");
    const std::string doneLabel = tr("Copied");
    const float bw = copyText ? std::max(buttonWidth(copyLabel.c_str()), buttonWidth(doneLabel.c_str())) : 0.0f;
    const float bh = copyText ? buttonHeight() : 0.0f;
    const float gap = em(0.8f);
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const bool sameLine = !copyText || size.x + gap + bw <= ImGui::GetContentRegionAvail().x;
    const float lineH = sameLine ? std::max(size.y, bh) : size.y;

    // La valeur, centrée sur la hauteur de la ligne.
    ImGui::SetCursorScreenPos(ImVec2(start.x, start.y + (lineH - size.y) * 0.5f));
    ItemResult r;
    ImGui::PushFont(boldFont(), fontSize);
    if (link) {
        r = item(id, size.x, size.y);
        const ImU32 c = r.hovered || r.focused ? col::kTeal : color;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddText(r.min, c, shown.c_str());
        const float thick = std::max(1.0f, fontSize * 0.07f);
        const float y = r.max.y - fontSize * 0.12f;
        dl->AddLine(ImVec2(r.min.x, y), ImVec2(r.max.x, y), c, thick);
        if (r.hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    } else {
        textColored(color, shown, false);
    }
    ImGui::PopFont();
    if (r.focused) {
        const float pad = em(0.3f);
        drawHighlight(ImVec2(r.min.x - pad, r.min.y - pad * 0.5f), ImVec2(r.max.x + pad, r.max.y + pad * 0.5f));
    }

    if (copyText) {
        ImGui::SetCursorScreenPos(sameLine ? ImVec2(start.x + size.x + gap, start.y + (lineH - bh) * 0.5f)
                                           : ImVec2(start.x, start.y + size.y + em(0.3f)));
        const bool done = g_copied.context == ImGui::GetCurrentContext() && g_copied.text == copied &&
                          ImGui::GetTime() < g_copied.until;
        // « ### » : même identifiant pour « Copier » et « Copié », le curseur reste sur le bouton.
        const std::string label = (done ? doneLabel : copyLabel) + "###copy-" + id;
        if (button(label.c_str(), ButtonStyle::Normal, bw) && copyText(copied)) {
            g_copied = {ImGui::GetCurrentContext(), copied, ImGui::GetTime() + 2.0};
        }
    }
    // La suite de la page sous la valeur et son bouton.
    ImGui::SetCursorScreenPos(ImVec2(start.x, start.y + (sameLine ? lineH : size.y + em(0.3f) + bh)));
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
    return r.pressed;
}

}  // namespace

void drawGooglePage(CloudAccount& cloud, Screens& screens,
                    const std::function<bool(const std::string& url)>& openUrl,
                    const std::function<bool(const std::string& text)>& copyText) {
    using State = GoogleAccount::State;
    const GoogleAccount& a = cloud.account();
    const bool onSwitch = isSwitch();
    bigTitle(tr("Google account"), 1.45f);
    textDim(tr("MistyFile keeps your save data in a \"MistyFile\" folder of your Google Drive. It only sees the files it created itself, nothing else."));
    spacing(0.6f);
    if (!cloud.hasClient()) {
        textColored(col::kOrange, tr("This copy of MistyFile was built without a Google Cloud identifier, so it cannot use Google Drive. To build it with one, follow docs/GOOGLE_CLOUD.md."));
        return;
    }
    switch (a.state) {
        case State::SignedOut:
            if (!a.error.empty()) {
                textColored(col::kRed, a.error);
                spacing(0.4f);
            }
            if (button(tr("Sign in to Google"), ButtonStyle::Primary)) cloud.signIn();
            spacing(0.4f);
            textDim(tr("A code appears here: enter it on Google's page with a phone or a computer, then allow MistyFile to use the files it creates on your Google Drive."));
            break;
        case State::Starting:
            textDim(tr("Asking Google for a code…"));
            spacing(0.4f);
            if (button(tr("Cancel"))) cloud.cancelSignIn();
            break;
        case State::Waiting: {
            const size_t scheme = a.url.find("://");
            const std::string shownUrl = scheme == std::string::npos ? a.url : a.url.substr(scheme + 3);
            // QR code de la page à droite des étapes ; dessous si la place manque.
            const qr::Code* code = qrFor(a.url);
            const float qrW = code ? qrSide(*code) : 0.0f;
            bool beside = code && ImGui::GetContentRegionAvail().x >= qrW + em(20.0f);
            if (beside) {
                ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(em(0.8f), 0.0f));
                beside = ImGui::BeginTable("##signin", 2, ImGuiTableFlags_NoSavedSettings | ImGuiTableFlags_NoPadOuterX);
                ImGui::PopStyleVar();
            }
            if (beside) {
                ImGui::TableSetupColumn("steps", ImGuiTableColumnFlags_WidthStretch | ImGuiTableColumnFlags_NoClip);
                ImGui::TableSetupColumn("qr", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoClip, qrW);
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
            }
            textDim(tr("1. On a phone or a computer, open this page:"));
            if (copyableValue("url", shownUrl, a.url, 1.3f, col::kValue, static_cast<bool>(openUrl), copyText)) {
                openUrl(a.url);
            }
            if (code && !beside) {
                spacing(0.3f);
                qrBlock(*code);
            }
            spacing(0.3f);
            textDim(tr("2. Sign in with your Google account and enter this code:"));
            copyableValue("code", a.userCode, a.userCode, 2.2f, col::kTeal, false, copyText);
            spacing(0.3f);
            textDim(tr("3. Allow MistyFile to use its files on your Google Drive. This page updates by itself."));
            const auto left = std::chrono::duration_cast<std::chrono::seconds>(a.expires - std::chrono::steady_clock::now());
            const long long minutes = std::max<long long>(1, (left.count() + 59) / 60);
            textDim(trn("The code is valid for {0} more minute.", "The code is valid for {0} more minutes.", minutes));
            if (beside) {
                ImGui::TableSetColumnIndex(1);
                qrBlock(*code);
                ImGui::EndTable();
            }
            spacing(0.6f);
            if (openUrl) {
                if (button(tr("Open the page"), ButtonStyle::Primary)) openUrl(a.url);
                ImGui::SameLine(0.0f, em(0.6f));
            }
            if (button(tr("Cancel"))) cloud.cancelSignIn();
            break;
        }
        case State::SignedIn:
            infoRow(tr("Signed in as"), a.email.empty() ? std::string(tr("Google account")) : a.email, col::kValue);
            if (!a.error.empty()) {
                spacing(0.3f);
                textColored(col::kOrange, a.error);
            }
            spacing(0.6f);
            if (button(tr("Sign out"))) {
                screens.confirm(tr("Sign out of Google?"),
                                onSwitch ? tr("MistyFile will no longer have access to your Google Drive. Your save data stays on Google Drive and on this Switch.")
                                         : tr("MistyFile will no longer have access to your Google Drive. Your save data stays on Google Drive and on the PC."),
                                tr("Sign out"), [&cloud] { cloud.signOut(); }, true);
            }
            spacing(0.4f);
            textDim(onSwitch ? tr("Games sent to Google Drive by another device appear here. This Switch's own games are added with \"Add a game\".")
                             : tr("Google Drive mode works with the games of this PC: add them in local network mode. Games sent by another device appear here too."));
            break;
    }
}

void drawGoogleSettingsRows(const CloudAccount& cloud, Screens& screens) {
    const GoogleAccount& a = cloud.account();
    const std::string value = a.state != GoogleAccount::State::SignedIn ? std::string(tr("Not signed in"))
                              : a.email.empty()                         ? std::string(tr("Signed in"))
                                                                        : a.email;
    sectionTitle(tr("Google account"));
    if (listRow("##google", tr("Account"), value)) screens.select("x:google", true);
}

}  // namespace sb::ui
