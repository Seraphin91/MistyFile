// MistyFile — app 3DS (.3dsx, ou .cia installé sur le menu HOME), pour toutes les consoles de la famille 3DS et 2DS.
//
//  - la logique et les écrans sont dans compact/ (communs, testés sur le PC) ;
//  - ici, ce qui dépend de la console : boutons, stylet, veille, menu HOME, réseau (ctr_host),
//    dessin (canvas_ctr), saves (backend), HTTPS (https_ctr).

#include <3ds.h>

#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <exception>
#include <memory>
#include <string>

#include "backend.hpp"
#include "canvas_ctr.hpp"
#include "console_app.hpp"
#include "ctr_fs.hpp"
#include "ctr_host.hpp"
#include "ctr_titles.hpp"
#include "http1.hpp"
#include "https_ctr.hpp"
#include "i18n.hpp"
#include "net.hpp"
#include "ui.hpp"
#include "version.hpp"

extern "C" {
u32 __stacksize__ = 256 * 1024;  // pile du programme principal (32 Ko par défaut)
}

namespace {

using sb::compact::ConsoleApp;

bool g_resumed = false, g_woken = false;

void onApt(APT_HookType hook, void* /*param*/) {
    if (hook == APTHOOK_ONWAKEUP) g_woken = true;
    if (hook == APTHOOK_ONRESTORE || hook == APTHOOK_ONWAKEUP) g_resumed = true;
}

uint32_t buttonsOf(u32 keys) {
    static const struct {
        u32 from;
        uint32_t to;
    } kMap[] = {{KEY_UP, sb::compact::kUp},       {KEY_DOWN, sb::compact::kDown}, {KEY_LEFT, sb::compact::kLeft},
                {KEY_RIGHT, sb::compact::kRight}, {KEY_A, sb::compact::kA},       {KEY_B, sb::compact::kB},
                {KEY_X, sb::compact::kX},         {KEY_Y, sb::compact::kY},       {KEY_L, sb::compact::kL},
                {KEY_R, sb::compact::kR},         {KEY_START, sb::compact::kStart}};
    uint32_t out = 0;
    for (const auto& m : kMap) {
        if (keys & m.from) out |= m.to;  // croix et stick circulaire
    }
    return out;
}

sb::compact::Input readInput() {
    hidScanInput();
    sb::compact::Input in;
    in.down = buttonsOf(hidKeysDown());
    in.held = buttonsOf(hidKeysHeld());
    in.touching = (hidKeysHeld() & KEY_TOUCH) != 0;
    if (in.touching) {
        touchPosition at{};
        hidTouchRead(&at);
        in.x = at.px;
        in.y = at.py;
    }
    in.seconds = static_cast<double>(osGetTime()) / 1000.0;
    return in;
}

// Message affiché par la console elle-même : rien de l'app n'est nécessaire.
void showFatal(const std::string& text) {
    auto conf = std::make_unique<errorConf>();
    errorInit(conf.get(), ERROR_TEXT_WORD_WRAP, CFG_LANGUAGE_EN);
    errorText(conf.get(), text.c_str());
    errorDisp(conf.get());
}

void onTerminate() {
    std::string what = "std::terminate";
    try {
        if (std::exception_ptr e = std::current_exception()) std::rethrow_exception(e);
    } catch (const std::exception& e) {
        what = e.what();
    } catch (...) {
        what = "unknown";
    }
    char when[32] = "";
    const time_t now = std::time(nullptr);
    struct tm t {};
    if (localtime_r(&now, &t)) std::strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", &t);
    ctr::writeText(ctr::kAppDir + "/crash.txt",
                   std::string("MistyFile ") + sb::kCtrVersion + ", " + when + "\nUncaught exception: " + what + "\n");
    std::abort();
}

void run() {
    ctr::Services services;
    std::string err;
    sb::i18n::setConsoleName(sb::consoleName(sb::Console::N3ds));
    if (!services.start(err)) return showFatal(err);
    ctr::card().makeDirs(ctr::kBackupDir);
    ctr::card().makeDirs(ctr::kTmpDir);

    ctr::CtrCanvas canvas;
    if (!canvas.init()) return showFatal(sb::tr("3DS services unavailable"));
    ctr::Network network;
    network.start();
    ctr::Titles titles;
    titles.start(services.language());
    ctr::CtrBackend backend(titles);
    ctr::CtrHost host(backend, services.deviceName());

    sb::compact::AppOptions options;
    options.version = sb::kCtrVersion;
    options.http = std::make_shared<sb::http::Http1Client>(std::string("MistyFile/") + sb::kCtrVersion, ctr::tlsConnect);
    ConsoleApp app(host, options);
    if (!app.start()) return showFatal(sb::tr("System random generator unavailable: unable to secure the connection."));
    backend.setProgressHook([&app](const std::string& label) { return app.progressFor(label); });

    {
        sb::compact::Ui ui(app, canvas);
        host.onFrame = [&] { canvas.frame([&ui] { ui.draw(); }); };
        host.onPrompt = [&](const std::string& title, const std::string& text) {
            canvas.frame([&] { ui.drawPrompt(title, text); });
        };
        aptHookCookie hook;
        aptHook(&hook, onApt, nullptr);
        while (!ui.quitRequested() && aptMainLoop()) {
            if (g_resumed) {
                // Retour de veille ou du menu HOME : la liaison avec le PC a pu mourir sans prévenir.
                g_resumed = false;
                if (g_woken) network.restart();
                g_woken = false;
                app.onResume();
                ui.redraw();
            }
            const bool copying = app.copying();
            network.poll(!copying && !app.connecting() && !app.connected());
            // Une copie ne doit pas être coupée au milieu : ni menu HOME, ni veille.
            aptSetHomeAllowed(!copying);
            aptSetSleepAllowed(!copying);
            app.update();
            ui.update(readInput());
            // Fermée pendant un clavier de la console : l'écran n'est plus à nous.
            if (aptShouldClose()) break;
            if (ui.needsDraw()) host.renderFrame();
            else gspWaitForVBlank();
        }
        sb::net::cancelWaits();  // rien ne doit retenir la console : ni connexion, ni réponse attendue
        aptUnhook(&hook);
        host.onFrame = nullptr;
        host.onPrompt = nullptr;
    }
    app.disconnect();
    backend.setProgressHook(nullptr);
    if (aptShouldClose()) return;
    aptSetHomeAllowed(true);
    aptSetSleepAllowed(true);
}

}  // namespace

int main() {
    aptClearChainloader();     // quitter ferme tout : retour au menu HOME, pas au Homebrew Launcher
    osSetSpeedupEnable(true);  // New 3DS / New 2DS : pleine vitesse
    gfxInitDefault();
    std::set_terminate(onTerminate);
    run();
    ctr::tlsExit();
    gfxExit();
    return 0;
}
