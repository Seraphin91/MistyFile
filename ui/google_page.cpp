#include "google_page.hpp"

#include <algorithm>
#include <chrono>

#include "i18n.hpp"
#include "imgui.h"
#include "widgets.hpp"

namespace sb::ui {

void drawGooglePage(CloudAccount& cloud, Screens& screens,
                    const std::function<bool(const std::string& url)>& openUrl) {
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
            textDim(tr("1. On a phone or a computer, open this page:"));
            ImGui::PushFont(boldFont(), ImGui::GetStyle().FontSizeBase * 1.3f);
            textColored(col::kValue, shownUrl);
            ImGui::PopFont();
            spacing(0.3f);
            textDim(tr("2. Sign in with your Google account and enter this code:"));
            ImGui::PushFont(boldFont(), ImGui::GetStyle().FontSizeBase * 2.2f);
            textColored(col::kTeal, a.userCode);
            ImGui::PopFont();
            spacing(0.3f);
            textDim(tr("3. Allow MistyFile to use its files on your Google Drive. This page updates by itself."));
            const auto left = std::chrono::duration_cast<std::chrono::seconds>(a.expires - std::chrono::steady_clock::now());
            const long long minutes = std::max<long long>(1, (left.count() + 59) / 60);
            textDim(trn("The code is valid for {0} more minute.", "The code is valid for {0} more minutes.", minutes));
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
