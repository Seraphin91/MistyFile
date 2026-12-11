#pragma once

// Sons de l'interface sur la console : moteur audio du système (audren), une voix par son.
// Les sons sont calculés au lancement (ui/sound) et rangés dans une zone partagée avec le moteur.
// Le volume est celui de la console. Appelé depuis le thread de l'interface seulement.

#include <switch.h>

#include "sound.hpp"

namespace nx {

class SoundPlayer {
public:
    SoundPlayer() = default;
    SoundPlayer(const SoundPlayer&) = delete;
    SoundPlayer& operator=(const SoundPlayer&) = delete;
    ~SoundPlayer();

    // false : pas de son (service audio indisponible) ; l'app marche pareil, en silence.
    bool init();
    void play(sb::ui::Sound sound);

private:
    static constexpr int kCopies = 3;  // le même son relancé avant la fin du précédent

    AudioRendererConfig config_{};  // gardée : le pilote s'y réfère
    AudioDriver drv_{};
    bool audren_ = false, driver_ = false, ready_ = false;
    void* pool_ = nullptr;
    AudioDriverWaveBuf bufs_[sb::ui::kSoundCount][kCopies]{};
};

}  // namespace nx
