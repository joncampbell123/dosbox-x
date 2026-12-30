/*
 *  Copyright (C) 2024 DOSBox-X Team
 *
 *  Host microphone input for the sound cards that can record. The interface is the same on every
 *  host; only Windows (WASAPI, 64-bit MinGW and Visual C++ builds) has a microphone so far, the
 *  others record silence.
 */

#ifndef DOSBOX_MIC_INPUT_WIN32_H
#define DOSBOX_MIC_INPUT_WIN32_H

#include <stddef.h>
#include <stdint.h>

#if defined(WIN32) && !defined(HX_DOS) && (defined(_MSC_VER) || defined(__MINGW64__))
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

/* At exit */
void MIC_Shutdown();

#endif // DOSBOX_MIC_INPUT_WIN32_H
