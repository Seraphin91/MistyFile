// Essai de la fermeture du vrai programme (`make TEST=start`, `make TEST=home`) -> MistyFileTest.3dsx.
// start : START pendant une connexion à un PC qui ne répond pas.
// home  : fermeture demandée par la console (menu HOME, extinction). Elle a alors repris l'écran et
//         ne le rend pas ; la bibliothèque graphique ne compte plus les images affichées.
// Journal : sdmc:/essai/sortie.txt, « FIN » quand le programme rend la main.

#include <3ds.h>

#include <sys/socket.h>

#include <atomic>
#include <string>

#include "ctr_fs.hpp"

extern "C" {

#ifdef EXIT_HOME
constexpr bool kHome = true;
#else
constexpr bool kHome = false;
#endif

bool __real_aptMainLoop(void);
bool __real_aptShouldClose(void);
u32 __real_hidKeysDown(void);
void __real_gfxExit(void);
int __real_connect(int fd, const struct sockaddr* to, socklen_t len);

static std::atomic<int> g_connects{0};  // essais de connexion faits avant la fermeture
static int g_frames = 0;
static bool g_closing = false;
static u64 g_since = 0;
static std::string g_text;

static void note(const std::string& line) {
    g_text += line + "\n";
    ctr::Volume& sd = ctr::card();
    const bool reopened = !sd.isDir("/");
    if (reopened) ctr::openCard();
    sd.makeDirs("/essai");
    ctr::writeText("/essai/sortie.txt", g_text);
    if (reopened) sd.close();
}

bool __wrap_aptMainLoop(void) {
    const bool go = __real_aptMainLoop();
    if (++g_frames == 1) note("demarre");
    if (kHome && g_frames == 200) {
        note("fermeture demandee par la console, connexions : " + std::to_string(g_connects));
        g_since = osGetTime();
        gspWaitForVBlank();
        gspSetEventCallback(GSPGPU_EVENT_VBlank0, nullptr, nullptr, false);
        gspSetEventCallback(GSPGPU_EVENT_VBlank1, nullptr, nullptr, false);
        GSPGPU_ReleaseRight();
        g_closing = true;
    }
    return go && !g_closing;
}

bool __wrap_aptShouldClose(void) { return g_closing || __real_aptShouldClose(); }

int __wrap_connect(int fd, const struct sockaddr* to, socklen_t len) {
    ++g_connects;
    return __real_connect(fd, to, len);
}

u32 __wrap_hidKeysDown(void) {
    if (g_frames == 60) return KEY_RIGHT;  // accueil : réseau local
    if (g_frames == 80) return KEY_A;
    if (!kHome && g_frames == 200) {
        note("START, connexions : " + std::to_string(g_connects));
        g_since = osGetTime();
        return KEY_START;
    }
    return 0;
}

void __wrap_gfxExit(void) {
    note("FIN en " + std::to_string(osGetTime() - g_since) + " ms");
    if (!kHome) __real_gfxExit();
}

}  // extern "C"
