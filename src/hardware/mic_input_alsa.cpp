/*
 *  Copyright (C) 2024 DOSBox-X Team
 *
 *  Host microphone input for the sound cards that can record - ALSA implementation
 *
 *  The device is "default", on a desktop normally that of PulseAudio or PipeWire: the user chooses the
 *  microphone in the sound settings of the desktop.
 */

#include "dosbox.h"
#include "logging.h"
#include "mic_input.h"

#if defined(MIC_ALSA)

#include <alsa/asoundlib.h>

class MicBackendALSA : public MicBackend {
public:
    bool Open(unsigned int& rate, std::string& error) override;
    bool Capture(std::string& error) override;
    void Close() override;

private:
    snd_pcm_t* pcm_ = nullptr;
};

MicBackend* MIC_CreateBackend() {
    return new MicBackendALSA();
}

bool MicBackendALSA::Open(unsigned int& rate, std::string& error) {
    int err = snd_pcm_open(&pcm_, "default", SND_PCM_STREAM_CAPTURE, SND_PCM_NONBLOCK);
    if (err < 0) {
        pcm_ = nullptr;
        error = std::string("ALSA: no default recording device: ") + snd_strerror(err);
        return false;
    }

    // ALSA converts if the device has another format; 100 ms of buffer
    rate = 48000;
    err = snd_pcm_set_params(pcm_, SND_PCM_FORMAT_S16, SND_PCM_ACCESS_RW_INTERLEAVED, 2, rate, 1, 100000);
    if (err >= 0) err = snd_pcm_start(pcm_);
    if (err < 0) {
        error = std::string("ALSA: can not record: ") + snd_strerror(err);
        return false;
    }

    LOG_MSG("mic_input: recording from the default ALSA device");
    return true;
}

bool MicBackendALSA::Capture(std::string& error) {
    const snd_pcm_uframes_t most = 1024;
    int16_t in[most * 2];
    float out[most * 2];

    // at most 20 ms, so that the thread ends soon when it has to; the rest is read below
    snd_pcm_wait(pcm_, 20);
    for (;;) {
        const snd_pcm_sframes_t got = snd_pcm_readi(pcm_, in, most);
        if (got == -EAGAIN || got == 0) return true;
        if (got < 0) {
            // overrun (the host was busy) or suspended; everything else is the end, as when it is unplugged
            int err = snd_pcm_recover(pcm_, (int)got, 1);
            if (err >= 0) err = snd_pcm_start(pcm_);
            if (err >= 0) return true;
            error = std::string("ALSA: recording failed: ") + snd_strerror(err);
            return false;
        }
        for (snd_pcm_sframes_t i = 0; i < got * 2; i++) out[i] = (float)in[i] / 32768.0f;
        MIC_Captured(out, (size_t)got);
    }
}

void MicBackendALSA::Close() {
    if (pcm_) snd_pcm_close(pcm_);
    pcm_ = nullptr;
}

#endif // MIC_ALSA
