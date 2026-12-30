/*
 *  Copyright (C) 2024 DOSBox-X Team
 *
 *  Host microphone input for the sound cards that can record - the part common to all hosts
 */

#define _USE_MATH_DEFINES /* M_PI with Visual C++ */

#include "dosbox.h"
#include "control.h"
#include "logging.h"
#include "menu.h"
#include "mic_input.h"

#include <math.h>
#include <string.h>

// ============================================================================
// The "recording source" setting of the sound cards
// ============================================================================

static const char* const micSourceNames[] = { "silence", "hiss", "1khz tone", "microphone" };

/* the sections with a recording source, and the setting that enables the card (not "none" or "false") */
static const struct { const char* section; const char* enable; } micCards[] = {
    { "sblaster", "sbtype" }, { "sblaster2", "sbtype" }, { "gus", "gus" }, { "wss", "wss" },
    { "sblive", "type" }, { "audiopci", "type" }, { "ac97", "type" }, { "hdaudio", "type" },
    { "pc98", "pc-98 fm board" }
};

unsigned int MIC_SourceFromString(const char* s) {
    for (unsigned int i = 0; i < sizeof(micSourceNames) / sizeof(micSourceNames[0]); i++)
        if (!strcmp(s, micSourceNames[i])) return i;
    return MIC_SOURCE_SILENCE;
}

void MIC_SetSourceOfAllCards(unsigned int source) {
    if (source > MIC_SOURCE_MICROPHONE) return;
    for (const auto& card : micCards)
        SetVal(card.section, "recording source", micSourceNames[source]);
}

int MIC_GetSourceOfAllCards() {
    int all = -1, first = -1;
    for (const auto& card : micCards) {
        const Section_prop* section = static_cast<Section_prop*>(control->GetSection(card.section));
        if (!section) continue;
        const int source = (int)MIC_SourceFromString(section->Get_string("recording source"));
        if (first < 0) first = source;
        const std::string on = section->GetPropValue(card.enable);
        if (on == "none" || on == "false" || on == "off") continue;
        if (!strcmp(card.section, "pc98") && !IS_PC98_ARCH) continue;
        if (all >= 0 && all != source) return -1;
        all = source;
    }
    return all >= 0 ? all : first;
}

void REC_GenerateInput(RecordingInput& in, int16_t* stereo, size_t frames, double sampleRate) {
    switch (in.source) {
        case MIC_SOURCE_HISS:
            for (size_t i = 0; i < frames; i++) {
                in.hiss = in.hiss * 1103515245u + 12345u;
                stereo[i * 2u] = stereo[i * 2u + 1u] = (int16_t)((int)((in.hiss >> 16) & 0x3FFu) - 512);
            }
            break;
        case MIC_SOURCE_1KHZ_TONE:
            for (size_t i = 0; i < frames; i++) {
                stereo[i * 2u] = stereo[i * 2u + 1u] = (int16_t)(16384.0 * sin(2.0 * M_PI * in.tone));
                in.tone += 1000.0 / sampleRate;
                in.tone -= floor(in.tone);
            }
            break;
        case MIC_SOURCE_MICROPHONE:
            MIC_GenerateInput(in.mic, (uint8_t*)stereo, frames * 4u, sampleRate, true, true);
            break;
        default:
            memset(stereo, 0, frames * 4u);
            break;
    }
}

#if defined(C_HOST_MICROPHONE)

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <vector>

// The microphone is closed when no card has asked for sound for this time (host time)
#define CAPTURE_IDLE_CLOSE_MS  3000

// A card starts this far behind the newest sound, as reserve for the uneven timing of both sides, and
// jumps there again when it is more than CAPTURE_MAX_DELAY_MS behind
#define CAPTURE_DELAY_MS  60
#define CAPTURE_MAX_DELAY_MS  200

// Captured sound kept for the cards, in frames (a power of 2, 0.7 s at 96 kHz)
#define CAPTURE_RING_FRAMES  65536u

/* The capture thread does everything with the device: it opens it, moves the sound to the ring, and
 * closes it when no card records any more. The emulation only reads the ring. */
class MicrophoneInput {
public:
    ~MicrophoneInput() { Stop(); }
    void Generate(MicClient& client, uint8_t* buffer, size_t bytes, double sampleRate, bool stereo, bool signed16bit);
    void Write(const float* stereo, size_t frames);

private:
    // used by the emulation thread only
    std::thread thread_;
    int64_t lastStart_ = 0;
    bool started_ = false;

    // Both threads
    std::atomic<int64_t> lastRequest_{0};
    std::atomic<bool> stop_{false};
    std::atomic<bool> threadDone_{true};
    std::mutex mutex_; // for the rest
    std::vector<float> ring_;
    uint64_t written_ = 0;       // frames written since the microphone was opened
    unsigned int session_ = 0;   // number of the opening
    unsigned int rate_ = 0;      // 0: not open

    static int64_t Now(); // host time in milliseconds
    void Start();
    void Stop();
    void Run(MicBackend* backend);
};

static MicrophoneInput* microphone = nullptr;

int64_t MicrophoneInput::Now() {
    return (int64_t)std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

/* called by the emulation when a card records and no thread runs */
void MicrophoneInput::Start() {
    const int64_t now = Now();

    // not again and again when the microphone can not be opened
    if (started_ && now - lastStart_ < CAPTURE_IDLE_CLOSE_MS) return;
    started_ = true;
    lastStart_ = now;

    Stop();
    stop_ = false;
    threadDone_ = false;
    MicBackend* backend = MIC_CreateBackend();
    try {
        thread_ = std::thread(&MicrophoneInput::Run, this, backend);
    }
    catch (const std::exception& e) {
        LOG_MSG("mic_input: no thread: %s", e.what());
        delete backend;
        threadDone_ = true;
    }
}

void MicrophoneInput::Stop() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
}

void MicrophoneInput::Run(MicBackend* backend) {
    unsigned int rate = 0;
    std::string error;

    if (backend->Open(rate, error)) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            ring_.assign(CAPTURE_RING_FRAMES * 2u, 0.0f);
            written_ = 0;
            session_++;
            rate_ = rate;
        }

        // until stopped, no card records, or unplugged: then opened again at the next request
        while (!stop_ && Now() - lastRequest_ < CAPTURE_IDLE_CLOSE_MS && backend->Capture(error)) { }

        std::lock_guard<std::mutex> lock(mutex_);
        rate_ = 0;
        LOG_MSG("mic_input: microphone closed");
    }
    if (!error.empty()) LOG_MSG("mic_input: %s", error.c_str());

    backend->Close();
    delete backend;
    threadDone_ = true;
}

void MicrophoneInput::Write(const float* stereo, size_t frames) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (size_t i = 0; i < frames; i++) {
        float* out = &ring_[(size_t)(written_++ & (CAPTURE_RING_FRAMES - 1u)) * 2u];
        out[0] = stereo[i * 2u];
        out[1] = stereo[i * 2u + 1u];
    }
}

void MIC_Captured(const float* stereo, size_t frames) {
    microphone->Write(stereo, frames);
}

void MicrophoneInput::Generate(MicClient& client, uint8_t* buffer, size_t bytes,
                               double sampleRate, bool stereo, bool signed16bit) {
    const size_t channels = stereo ? 2 : 1;
    const size_t frames = bytes / (channels * (signed16bit ? 2 : 1));

    lastRequest_ = Now();
    if (threadDone_) Start();

    std::lock_guard<std::mutex> lock(mutex_);
    double step = 1.0;

    if (rate_ == 0 || sampleRate <= 0.0) {
        client.waiting = true;
        client.last[0] = client.last[1] = 0.0f;
    }
    else {
        step = (double)rate_ / sampleRate;
        if (client.session != session_) {
            client = MicClient();
            client.session = session_;
        }

        // the input frames of this call, and how far behind the newest sound to be
        const uint64_t want = (uint64_t)((double)frames * step) + 3u;
        const uint64_t delay = std::min<uint64_t>((uint64_t)rate_ * CAPTURE_DELAY_MS / 1000u + want, CAPTURE_RING_FRAMES);
        const uint64_t most = std::min<uint64_t>((uint64_t)rate_ * CAPTURE_MAX_DELAY_MS / 1000u + want, CAPTURE_RING_FRAMES);
        const uint64_t behind = written_ > client.frame ? written_ - client.frame : 0;
        if (behind > most) {
            // old sound: from before this recording, or the emulation is slower than real time
            client.frame = written_ - delay;
            client.frac = 0.0;
            client.waiting = false;
        }
        else if (client.waiting && behind >= delay) {
            client.waiting = false;
        }
    }

    const uint64_t reach = (uint64_t)step + 2u; // input frames that one of the output can touch
    for (size_t i = 0; i < frames; i++) {
        if (!client.waiting && client.frame + reach > written_) client.waiting = true;
        if (!client.waiting) {
            for (unsigned int c = 0; c < 2; c++) {
                if (step > 1.0) {
                    // a lower rate: the average of the input from frac to frac + step, or high notes come back as low ones
                    double sum = 0.0, from = client.frac;
                    const double to = client.frac + step;
                    for (uint64_t k = 0; from < to; k++) {
                        const double end = std::min((double)k + 1.0, to);
                        if (end <= from) continue;
                        sum += ring_[(size_t)((client.frame + k) & (CAPTURE_RING_FRAMES - 1u)) * 2u + c] * (end - from);
                        from = end;
                    }
                    client.last[c] = (float)(sum / step);
                }
                else {
                    const float a = ring_[(size_t)(client.frame & (CAPTURE_RING_FRAMES - 1u)) * 2u + c];
                    const float b = ring_[(size_t)((client.frame + 1u) & (CAPTURE_RING_FRAMES - 1u)) * 2u + c];
                    client.last[c] = a + (b - a) * (float)client.frac;
                }
            }
            client.frac += step;
            const uint64_t skip = (uint64_t)client.frac;
            client.frame += skip;
            client.frac -= (double)skip;
        }

        // else the last sample goes on, that makes no click
        const float v[2] = { stereo ? client.last[0] : (client.last[0] + client.last[1]) * 0.5f, client.last[1] };
        for (size_t c = 0; c < channels; c++) {
            const float x = std::max(-1.0f, std::min(1.0f, v[c]));
            if (signed16bit) {
                const int16_t w = (int16_t)(x * 32767.0f);
                memcpy(buffer + (i * channels + c) * 2u, &w, 2);
            }
            else buffer[i * channels + c] = (uint8_t)(x * 127.0f + 128.0f);
        }
    }
}

void MIC_GenerateInput(MicClient& client, uint8_t* buffer, size_t bytes,
                       double sampleRate, bool stereo, bool signed16bit) {
    if (!microphone) microphone = new MicrophoneInput();
    microphone->Generate(client, buffer, bytes, sampleRate, stereo, signed16bit);
}

void MIC_Shutdown() {
    delete microphone;
    microphone = nullptr;
}

#else // no microphone on this host

void MIC_GenerateInput(MicClient&, uint8_t* buffer, size_t bytes, double, bool, bool signed16bit) {
    memset(buffer, signed16bit ? 0 : 0x80, bytes);
}

void MIC_Shutdown() {
}

#endif // C_HOST_MICROPHONE
