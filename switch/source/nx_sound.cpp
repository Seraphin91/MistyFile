#include "nx_sound.hpp"

#include <malloc.h>

#include <cstdlib>
#include <cstring>
#include <vector>

namespace nx {

using sb::ui::Sound;

namespace {
size_t alignUp(size_t n, size_t a) { return (n + a - 1) & ~(a - 1); }
}  // namespace

bool SoundPlayer::init() {
    // Les sons l'un après l'autre dans une seule zone, alignée comme le veut le moteur audio.
    std::vector<int16_t> pcm[sb::ui::kSoundCount];
    size_t offsets[sb::ui::kSoundCount] = {};
    size_t total = 0;
    for (int i = 0; i < sb::ui::kSoundCount; ++i) {
        pcm[i] = sb::ui::makeSound(static_cast<Sound>(i), sb::ui::kSoundRate);
        offsets[i] = total;
        total += alignUp(pcm[i].size() * sizeof(int16_t), AUDREN_BUFFER_ALIGNMENT);
    }
    const size_t size = alignUp(total, AUDREN_MEMPOOL_ALIGNMENT);
    pool_ = memalign(AUDREN_MEMPOOL_ALIGNMENT, size);
    if (!pool_) return false;
    std::memset(pool_, 0, size);
    for (int i = 0; i < sb::ui::kSoundCount; ++i) {
        std::memcpy(static_cast<u8*>(pool_) + offsets[i], pcm[i].data(), pcm[i].size() * sizeof(int16_t));
    }
    armDCacheFlush(pool_, size);

    config_.output_rate = AudioRendererOutputRate_48kHz;
    config_.num_voices = sb::ui::kSoundCount;
    config_.num_effects = 0;
    config_.num_sinks = 1;
    config_.num_mix_objs = 1;
    config_.num_mix_buffers = 2;
    if (R_FAILED(audrenInitialize(&config_))) return false;
    audren_ = true;
    if (R_FAILED(audrvCreate(&drv_, &config_, 2))) return false;
    driver_ = true;
    const int pool = audrvMemPoolAdd(&drv_, pool_, size);
    if (pool < 0 || !audrvMemPoolAttach(&drv_, pool)) return false;
    static const u8 kChannels[] = {0, 1};
    if (audrvDeviceSinkAdd(&drv_, AUDREN_DEFAULT_DEVICE_NAME, 2, kChannels) < 0) return false;
    if (R_FAILED(audrvUpdate(&drv_)) || R_FAILED(audrenStartAudioRenderer())) return false;

    // Une voix par son (mono, la même chose à gauche et à droite).
    for (int i = 0; i < sb::ui::kSoundCount; ++i) {
        if (!audrvVoiceInit(&drv_, i, 1, PcmFormat_Int16, sb::ui::kSoundRate)) return false;
        audrvVoiceSetDestinationMix(&drv_, i, AUDREN_FINAL_MIX_ID);
        audrvVoiceSetMixFactor(&drv_, i, 1.0f, 0, 0);
        audrvVoiceSetMixFactor(&drv_, i, 1.0f, 0, 1);
        for (AudioDriverWaveBuf& b : bufs_[i]) {
            b.data_raw = static_cast<u8*>(pool_) + offsets[i];
            b.size = pcm[i].size() * sizeof(int16_t);
            b.start_sample_offset = 0;
            b.end_sample_offset = static_cast<s32>(pcm[i].size());
        }
    }
    ready_ = R_SUCCEEDED(audrvUpdate(&drv_));
    return ready_;
}

SoundPlayer::~SoundPlayer() {
    if (driver_) audrvClose(&drv_);
    if (audren_) audrenExit();
    std::free(pool_);  // après le moteur, qui la lisait
}

void SoundPlayer::play(Sound sound) {
    const int i = static_cast<int>(sound);
    if (!ready_ || i < 0 || i >= sb::ui::kSoundCount) return;
    // On repart du début : le son précédent du même genre s'arrête.
    audrvVoiceStop(&drv_, i);
    auto freeBuf = [&]() -> AudioDriverWaveBuf* {
        for (AudioDriverWaveBuf& b : bufs_[i]) {
            if (b.state == AudioDriverWaveBufState_Free || b.state == AudioDriverWaveBufState_Done) return &b;
        }
        return nullptr;
    };
    AudioDriverWaveBuf* buf = freeBuf();
    if (!buf) {  // états pas encore relus du moteur
        audrvUpdate(&drv_);
        buf = freeBuf();
    }
    if (!buf || !audrvVoiceAddWaveBuf(&drv_, i, buf)) return;
    audrvVoiceStart(&drv_, i);
    audrvUpdate(&drv_);
}

}  // namespace nx
