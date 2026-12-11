#pragma once

// Petits sons de l'interface (Switch) : curseur déplacé, A, B, bord de liste, copie terminée ou
// ratée. Ils sont calculés ici (aucun fichier son) et joués par le lecteur de l'appareil ; sans
// lecteur (PC), rien n'est joué ni calculé à chaque image.

#include <cstdint>
#include <functional>
#include <vector>

namespace sb::ui {

enum class Sound {
    Move,    // le curseur a bougé
    Select,  // A (ou le doigt) sur un élément
    Back,    // B, ou gauche au bord de la page : retour
    Bump,    // rien ne bouge : bord de liste, élément grisé
    Done,    // copie terminée
    Error,   // copie ratée
};
constexpr int kSoundCount = 6;
constexpr int kSoundRate = 48000;

// Échantillons d'un son : mono, 16 bits, rate par seconde. Courts (0,6 s au plus), doux, qui
// commencent et finissent à zéro (pas de « clic » parasite).
std::vector<int16_t> makeSound(Sound sound, int rate = kSoundRate);

// Lecteur de l'appareil (nullptr : aucun son). Appelé depuis le thread de l'interface.
void setSoundPlayer(std::function<void(Sound)> player);
// Réglage « Sons de l'interface ».
void setSoundsEnabled(bool on);
bool soundsEnabled();
bool soundsActive();  // lecteur présent et sons activés
void playSound(Sound sound);

// Appelé par beginFrame() : « tic » quand une flèche a déplacé le curseur, « bump » quand elle
// n'a rien fait (ni curseur déplacé, ni page défilée).
void cursorSounds();

}  // namespace sb::ui
