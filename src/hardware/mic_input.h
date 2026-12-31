/*
 *  Copyright (C) 2024 DOSBox-X Team
 *
 *  Host microphone input for the sound cards that can record. The interface is the same on every
 *  host. mic_input.cpp has what is common to all, and one of the others (or none) records:
 *  mic_input_win32.cpp (WASAPI), mic_input_alsa.cpp or mic_input_coreaudio.cpp. Without one the cards record silence.
 */

#ifndef DOSBOX_MIC_INPUT_H
#define DOSBOX_MIC_INPUT_H

#include <stddef.h>
#include <stdint.h>

#include "config.h"

/* __MINGW64_VERSION_MAJOR: MinGW-w64, for 32-bit Windows as well (__MINGW64__ is 64-bit only). Not the old MinGW of
 * the HX-DOS build, it has no headers for WASAPI. _WIN32_WINDOWS: a build for Windows 9x. */
#if defined(WIN32) && !defined(HX_DOS) && !defined(_WIN32_WINDOWS) && (defined(_MSC_VER) || defined(__MINGW64_VERSION_MAJOR))
# define MIC_WASAPI 1
#elif defined(LINUX) && defined(HAVE_ALSA)
# define MIC_ALSA 1
#elif defined(MACOSX)
# define MIC_COREAUDIO 1
#endif

#if defined(MIC_WASAPI) || defined(MIC_ALSA) || defined(MIC_COREAUDIO)
# define C_HOST_MICROPHONE 1
#endif

/* The "recording source" settings of the sound cards, in the order of their own constants */
enum MicRecordingSource {
    MIC_SOURCE_SILENCE = 0,
    MIC_SOURCE_HISS,
    MIC_SOURCE_1KHZ_TONE,
    MIC_SOURCE_MICROPHONE
};
unsigned int MIC_SourceFromString(const char* s);

/* The setting of all sound cards at once, for the menu. Get returns the source of the cards that are
 * enabled, -1 if they differ. */
void MIC_SetSourceOfAllCards(unsigned int source);
int MIC_GetSourceOfAllCards();

/* Where a sound card is in the captured sound. Each has its own, so two can record at once. */
struct MicClient {
    uint64_t frame = 0;       /* next input frame */
    double frac = 0.0;        /* and the part of a frame after it */
    unsigned int session = 0; /* the opening of the microphone these belong to */
    bool waiting = true;      /* no sound yet, or it ran out: waits for some reserve */
    float last[2] = { 0.0f, 0.0f };
};

/* Fills buffer with whole sample frames at sampleRate: 16-bit signed or 8-bit unsigned, stereo or mono
 * (both sides mixed). The first call opens the microphone, a few seconds without one close it. */
void MIC_GenerateInput(MicClient& client, uint8_t* buffer, size_t bytes,
                       double sampleRate, bool stereo, bool signed16bit);

/* What a sound card records, for the cards that have nothing special: any source of the enum above */
struct RecordingInput {
    unsigned int source = MIC_SOURCE_SILENCE;
    MicClient mic;
    double tone = 0.0;        /* phase of the 1 kHz tone, 0 to 1 */
    uint32_t hiss = 1;
};
void REC_GenerateInput(RecordingInput& in, int16_t* stereo, size_t frames, double sampleRate);

/* At exit */
void MIC_Shutdown();

#if defined(C_HOST_MICROPHONE)
#include <string>

/* What the host has to do. The capture thread calls all of it but the constructor. */
class MicBackend {
public:
    virtual ~MicBackend() {}

    /* Opens the microphone and starts it. rate is that of the frames it will give. */
    virtual bool Open(unsigned int& rate, std::string& error) = 0;

    /* Waits about 10 ms and gives the new sound to MIC_Captured(). False: it does not work any more. */
    virtual bool Capture(std::string& error) = 0;

    /* Also after Open() has failed */
    virtual void Close() = 0;
};

MicBackend* MIC_CreateBackend();
void MIC_Captured(const float* stereo, size_t frames);
#endif

#endif // DOSBOX_MIC_INPUT_H
