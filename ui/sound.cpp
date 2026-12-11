#include "sound.hpp"

#include <algorithm>
#include <cmath>

#include "imgui.h"
#include "imgui_internal.h"

namespace sb::ui {
namespace {

// ================================================================= Calcul des sons
// Mélange choisi le 2026-12-10 parmi trois styles écoutés sur le PC : curseur « clics doux »,
// A et B « mécanique », bord « bois », fin de copie « mécanique ». Deux sortes de morceaux :
//  - une note qui s'éteint vite (fréquence f0, qui peut glisser vers f1) ;
//  - un souffle très court (bruit filtré autour de fc) : le « clic ».
// Bruit tiré d'une suite fixe : le même son à chaque lancement, sur chaque appareil.

struct Part {
    bool noise;
    double t, len;    // début et durée (s)
    double f0, f1;    // note : fréquence de départ et d'arrivée (Hz)
    double glide;     // note : vitesse du glissement (s)
    double decay;     // extinction : volume divisé par e toutes les « decay » secondes
    double gain;
    double fc, q;     // souffle : fréquence centrale et finesse du filtre
};

Part note(double t, double f, double decay, double gain) {
    return {false, t, std::min(0.6 - t, 6.0 * decay), f, f, 1.0, decay, gain, 0.0, 0.0};
}
Part puff(double t, double len, double decay, double fc, double q, double gain) {
    return {true, t, len, 0.0, 0.0, 1.0, decay, gain, fc, q};
}

std::vector<Part> parts(Sound sound) {
    switch (sound) {
        case Sound::Move:  // petit clic net, une touche de ton
            return {puff(0, 0.012, 0.0015, 4500, 2.5, 1), note(0, 3100, 0.004, 0.5)};
        case Sound::Select:  // clic feutré, enfoncé puis relâché
            return {puff(0, 0.010, 0.0018, 3500, 1.5, 1), puff(0.018, 0.008, 0.0015, 5000, 1.5, 0.55)};
        case Sound::Back:  // clic feutré plus sourd
            return {puff(0, 0.010, 0.0018, 2000, 1.5, 1)};
        case Sound::Bump:  // petit coup sur du bois
            return {note(0, 300, 0.025, 1), note(0, 1170, 0.0055, 0.35), puff(0, 0.008, 0.0015, 600, 2, 0.25),
                    puff(0, 0.020, 0.004, 500, 1, 0.5)};
        case Sound::Done:  // deux notes claires qui montent, avec leur clic
            return {note(0, 1319, 0.12, 1), puff(0, 0.006, 0.0012, 3500, 1.5, 0.5), note(0.07, 1760, 0.15, 1),
                    puff(0.07, 0.006, 0.0012, 4500, 1.5, 0.5)};
        case Sound::Error:  // deux coups sourds
            return {puff(0, 0.030, 0.006, 300, 1, 1), note(0, 200, 0.03, 0.6), puff(0.09, 0.030, 0.006, 250, 1, 1),
                    note(0.09, 170, 0.03, 0.6)};
    }
    return {};
}

// Hauteur du point le plus fort de chaque son (1 = le maximum) : le volume de chacun.
double peakOf(Sound sound) {
    switch (sound) {
        case Sound::Move: return 0.18;
        case Sound::Select:
        case Sound::Back: return 0.26;
        case Sound::Bump: return 0.30;
        case Sound::Done:
        case Sound::Error: return 0.28;
    }
    return 0.2;
}

constexpr double kPi = 3.14159265358979323846;

void render(const Part& p, size_t index, std::vector<double>& out, int rate) {
    const double sr = static_cast<double>(rate);
    const size_t first = static_cast<size_t>(std::floor(p.t * sr));
    const size_t count = static_cast<size_t>(std::floor(p.len * sr));
    if (!p.noise) {
        double phase = 0.0;
        for (size_t i = 0; i < count && first + i < out.size(); ++i) {
            const double x = static_cast<double>(i) / sr;
            const double f = p.f1 + (p.f0 - p.f1) * std::exp(-x / p.glide);
            phase += 2.0 * kPi * f / sr;
            const double env = std::exp(-x / p.decay) * std::min(1.0, x / 0.0002) * std::min(1.0, (p.len - x) / 0.003);
            out[first + i] += p.gain * env * std::sin(phase);
        }
        return;
    }
    // Bruit (xorshift32) passé dans un filtre passe-bande (biquad, gain 1 au centre).
    uint32_t r = 0x9E3779B9u ^ (static_cast<uint32_t>(index + 1) * 0x85EBCA6Bu);
    if (r == 0) r = 1;
    const double w = 2.0 * kPi * p.fc / sr;
    const double alpha = std::sin(w) / (2.0 * p.q);
    const double a0 = 1.0 + alpha;
    const double b0 = alpha / a0, b2 = -alpha / a0, a1 = -2.0 * std::cos(w) / a0, a2 = (1.0 - alpha) / a0;
    double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;
    for (size_t i = 0; i < count && first + i < out.size(); ++i) {
        const double x = static_cast<double>(i) / sr;
        r ^= r << 13;
        r ^= r >> 17;
        r ^= r << 5;
        const double v = static_cast<double>(r) / 2147483648.0 - 1.0;
        const double y = b0 * v + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1;
        x1 = v;
        y2 = y1;
        y1 = y;
        const double env = std::exp(-x / p.decay) * std::min(1.0, x / 0.0003) * std::min(1.0, (p.len - x) / 0.002);
        out[first + i] += p.gain * env * y;
    }
}

// ================================================================= Lecture

std::function<void(Sound)> g_player;
bool g_enabled = true;

// Dernière flèche appuyée, en attente de savoir si elle a fait quelque chose.
struct Arrow {
    int frame = -1;      // image de l'appui (-1 : rien en attente)
    ImGuiID nav = 0;     // élément choisi à ce moment-là
    ImGuiID window = 0;  // sa fenêtre : son défilement (et celui des fenêtres qui la contiennent)
    float scroll = 0.0f;
};
Arrow g_arrow;
const ImGuiContext* g_context = nullptr;  // contexte où la flèche a été vue
double g_lastBump = -1.0;

bool active() { return g_enabled && g_player != nullptr; }

float scrollOf(ImGuiID id) {
    float sum = 0.0f;
    for (const ImGuiWindow* w = id ? ImGui::FindWindowByID(id) : nullptr; w; w = w->ParentWindow) sum += w->Scroll.y;
    return sum;
}

bool arrowPressed() {
    static const ImGuiKey kKeys[] = {
        ImGuiKey_GamepadDpadUp,    ImGuiKey_GamepadDpadDown,   ImGuiKey_GamepadDpadLeft,  ImGuiKey_GamepadDpadRight,
        ImGuiKey_GamepadLStickUp,  ImGuiKey_GamepadLStickDown, ImGuiKey_GamepadLStickLeft, ImGuiKey_GamepadLStickRight,
        ImGuiKey_UpArrow,          ImGuiKey_DownArrow,         ImGuiKey_LeftArrow,        ImGuiKey_RightArrow};
    for (ImGuiKey k : kKeys) {
        if (ImGui::IsKeyPressed(k, true)) return true;
    }
    return false;
}

}  // namespace

std::vector<int16_t> makeSound(Sound sound, int rate) {
    if (rate < 8000 || rate > 192000) rate = kSoundRate;
    const std::vector<Part> list = parts(sound);
    double end = 0.0;
    for (const Part& p : list) end = std::max(end, p.t + p.len);
    std::vector<double> mix(static_cast<size_t>(std::ceil(end * static_cast<double>(rate))) + 1, 0.0);
    for (size_t k = 0; k < list.size(); ++k) render(list[k], k, mix, rate);
    double peak = 0.0;
    for (double v : mix) peak = std::max(peak, std::fabs(v));
    const double scale = peak > 0.0 ? peakOf(sound) / peak : 0.0;
    std::vector<int16_t> out(mix.size());
    for (size_t i = 0; i < mix.size(); ++i) {
        out[i] = static_cast<int16_t>(std::lround(std::clamp(mix[i] * scale, -1.0, 1.0) * 32767.0));
    }
    return out;
}

void setSoundPlayer(std::function<void(Sound)> player) {
    g_player = std::move(player);
    g_arrow.frame = -1;
}

void setSoundsEnabled(bool on) { g_enabled = on; }
bool soundsEnabled() { return g_enabled; }
bool soundsActive() { return active(); }

void playSound(Sound sound) {
    // A ou B : le curseur va bouger de lui-même (page ouverte, retour), sans « tic » en plus.
    if (sound == Sound::Select || sound == Sound::Back) g_arrow.frame = -1;
    if (active()) g_player(sound);
}

void cursorSounds() {
    if (!active()) {
        g_arrow.frame = -1;
        return;
    }
    const ImGuiContext& g = *GImGui;
    const int frame = ImGui::GetFrameCount();
    if (g_context != &g || frame < g_arrow.frame) g_arrow.frame = -1;  // autre contexte (tests)
    g_context = &g;
    const ImGuiID nav = g.NavCursorVisible ? g.NavId : 0;
    // ImGui déplace le curseur à l'image qui suit la flèche ; une flèche au bord de la page la
    // fait défiler (Screens::pageEdgeNav) dans les images qui suivent.
    if (g_arrow.frame >= 0) {
        if (nav != g_arrow.nav) {
            g_arrow.frame = -1;
            if (nav != 0) playSound(Sound::Move);
        } else if (frame - g_arrow.frame >= 3) {
            g_arrow.frame = -1;
            const double now = ImGui::GetTime();
            const bool still = std::fabs(scrollOf(g_arrow.window) - g_arrow.scroll) < 0.5f;
            // Flèche tenue contre le bord : un « bump » toutes les 0,2 s, pas à chaque répétition.
            if (still && (g_lastBump < 0.0 || now < g_lastBump || now - g_lastBump >= 0.2)) {
                g_lastBump = now;
                playSound(Sound::Bump);
            }
        }
    }
    if (arrowPressed()) {
        g_arrow.frame = frame;
        g_arrow.nav = nav;
        g_arrow.window = g.NavWindow ? g.NavWindow->ID : 0;
        g_arrow.scroll = scrollOf(g_arrow.window);
    }
}

}  // namespace sb::ui
