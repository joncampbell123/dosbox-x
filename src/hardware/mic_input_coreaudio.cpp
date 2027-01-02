/*
 *  Copyright (C) 2024 DOSBox-X Team
 *
 *  Host microphone input for the sound cards that can record - macOS CoreAudio implementation
 *
 *  The device is the default input of the system settings. macOS asks the user for permission at the first
 *  recording; without it there is no error, only silence. The app needs NSMicrophoneUsageDescription in
 *  its Info.plist, or macOS ends it.
 */

#include "dosbox.h"
#include "logging.h"
#include "mic_input.h"

#if defined(MIC_COREAUDIO)

#include <AudioToolbox/AudioToolbox.h>
#include <unistd.h>
#include <vector>

// Frames of a buffer, 10 ms at 48000 Hz, and the number of buffers
#define QUEUE_BUFFER_FRAMES  480u
#define QUEUE_BUFFERS  10u

class MicBackendCoreAudio : public MicBackend {
public:
    bool Open(unsigned int& rate, std::string& error) override;
    bool Capture(std::string& error) override;
    void Close() override;

private:
    AudioQueueRef queue_ = nullptr;
    unsigned int channels_ = 0;
    std::vector<float> out_;
    unsigned int silent_ = 0;  // frames of exact silence since the start, that no real microphone gives
    bool heard_ = false;       // sound came, or the message was given

    OSStatus Create(unsigned int channels, unsigned int rate);
    static void Received(void* user, AudioQueueRef queue, AudioQueueBufferRef buffer, const AudioTimeStamp*,
                         UInt32, const AudioStreamPacketDescription*);
};

MicBackend* MIC_CreateBackend() {
    return new MicBackendCoreAudio();
}

static std::string status_text(const char* what, OSStatus status) {
    return std::string("CoreAudio: ") + what + ": error " + std::to_string((long)status);
}

/* The queue converts from the format of the device. It calls Received() from the run loop of this thread,
 * that is during Capture(). */
OSStatus MicBackendCoreAudio::Create(unsigned int channels, unsigned int rate) {
    AudioStreamBasicDescription format = {};
    format.mSampleRate = rate;
    format.mFormatID = kAudioFormatLinearPCM;
    format.mFormatFlags = kAudioFormatFlagsNativeFloatPacked;
    format.mChannelsPerFrame = channels;
    format.mBitsPerChannel = 32;
    format.mFramesPerPacket = 1;
    format.mBytesPerFrame = format.mBytesPerPacket = channels * (UInt32)sizeof(float);
    channels_ = channels;
    return AudioQueueNewInput(&format, Received, this, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode, 0, &queue_);
}

bool MicBackendCoreAudio::Open(unsigned int& rate, std::string& error) {
    rate = 48000;
    OSStatus status = Create(2, rate);
    if (status == noErr) {
        // a device with one channel: both sides get it, the queue might fill the left one only
        UInt32 inputs = 0, size = sizeof(inputs);
        if (AudioQueueGetProperty(queue_, kAudioQueueDeviceProperty_NumberChannels, &inputs, &size) == noErr && inputs == 1) {
            Close();
            status = Create(1, rate);
        }
    }
    if (status != noErr) {
        queue_ = nullptr;
        error = status_text("no recording device", status);
        return false;
    }

    for (unsigned int i = 0; i < QUEUE_BUFFERS && status == noErr; i++) {
        AudioQueueBufferRef buffer = nullptr;
        status = AudioQueueAllocateBuffer(queue_, QUEUE_BUFFER_FRAMES * channels_ * (UInt32)sizeof(float), &buffer);
        if (status == noErr) status = AudioQueueEnqueueBuffer(queue_, buffer, 0, nullptr);
    }
    if (status == noErr) status = AudioQueueStart(queue_, nullptr);
    if (status != noErr) {
        error = status_text("can not record", status);
        return false;
    }

    LOG_MSG("mic_input: recording from the default input device");
    return true;
}

void MicBackendCoreAudio::Received(void* user, AudioQueueRef queue, AudioQueueBufferRef buffer, const AudioTimeStamp*,
                                   UInt32, const AudioStreamPacketDescription*) {
    MicBackendCoreAudio* self = static_cast<MicBackendCoreAudio*>(user);
    const float* in = static_cast<const float*>(buffer->mAudioData);
    const size_t frames = buffer->mAudioDataByteSize / (self->channels_ * sizeof(float));

    if (frames != 0) {
        self->out_.resize(frames * 2u);
        for (size_t i = 0; i < frames; i++) {
            self->out_[i * 2u] = in[i * self->channels_];
            self->out_[i * 2u + 1u] = in[(i + 1u) * self->channels_ - 1u];
        }
        MIC_Captured(self->out_.data(), frames);

        if (!self->heard_) {
            for (const float x : self->out_) if (x != 0.0f) self->heard_ = true;
            self->silent_ += (unsigned int)frames;
            if (!self->heard_ && self->silent_ >= 48000u * 2u) {
                LOG_MSG("mic_input: only silence so far. Is DOSBox-X (or the terminal it was started from) allowed to use the microphone in the privacy settings of macOS?");
                self->heard_ = true;
            }
        }
    }
    AudioQueueEnqueueBuffer(queue, buffer, 0, nullptr); // fails when the queue is stopped, that is all right
}

bool MicBackendCoreAudio::Capture(std::string& error) {
    if (CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.01, false) == kCFRunLoopRunFinished) usleep(10000);

    // the queue stops when the device goes away
    UInt32 running = 0, size = sizeof(running);
    const OSStatus status = AudioQueueGetProperty(queue_, kAudioQueueProperty_IsRunning, &running, &size);
    if (status != noErr || !running) {
        error = status_text("recording stopped", status);
        return false;
    }
    return true;
}

void MicBackendCoreAudio::Close() {
    if (queue_) AudioQueueDispose(queue_, true);
    queue_ = nullptr;
}

#endif // MIC_COREAUDIO
