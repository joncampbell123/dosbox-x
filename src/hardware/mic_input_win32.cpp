/*
 *  Copyright (C) 2024 DOSBox-X Team
 *
 *  Host microphone input for the sound cards that can record - Windows WASAPI implementation
 */

#include "dosbox.h"
#include "control.h"
#include "logging.h"
#include "menu.h"
#include "mic_input_win32.h"

#include <string.h>

// ============================================================================
// The "recording source" setting of the sound cards
// ============================================================================

static const char* const micSourceNames[] = { "silence", "hiss", "1khz tone", "microphone" };

/* the sections with a recording source, and the setting that enables the card (not "none" or "false") */
static const struct { const char* section; const char* enable; } micCards[] = {
    { "sblaster", "sbtype" }, { "sblaster2", "sbtype" }, { "gus", "gus" }, { "wss", "wss" },
    { "sblive", "type" }, { "ac97", "type" }, { "hdaudio", "type" }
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
        if (on == "none" || on == "false") continue;
        if (all >= 0 && all != source) return -1;
        all = source;
    }
    return all >= 0 ? all : first;
}

#if defined(C_HOST_MICROPHONE)

// Prevent Windows min/max macros from conflicting with std::min/std::max
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <algorithm>
#include <atomic>
#include <mutex>
#include <string>
#include <vector>
#include <cstdarg>
#include <cstdio>

#if defined(_MSC_VER)
// Link required libraries
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")
#endif

// Define KSDATAFORMAT_SUBTYPE_IEEE_FLOAT GUID locally
// {00000003-0000-0010-8000-00aa00389b71}
static const GUID LOCAL_KSDATAFORMAT_SUBTYPE_IEEE_FLOAT =
    { 0x00000003, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };

// Reference time units (100-nanosecond intervals)
#define REFTIMES_PER_MILLISEC  10000

// WASAPI buffer duration in milliseconds
#define CAPTURE_BUFFER_DURATION_MS  100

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
    void Stop();

private:
    enum SampleType { SAMPLE_FLOAT, SAMPLE_S16, SAMPLE_S24, SAMPLE_S32 };

    // WASAPI interfaces, used by the capture thread only
    IMMDeviceEnumerator* deviceEnumerator_ = nullptr;
    IMMDevice* device_ = nullptr;
    IAudioClient* audioClient_ = nullptr;
    IAudioCaptureClient* captureClient_ = nullptr;
    WAVEFORMATEX* mixFormat_ = nullptr;
    SampleType sampleType_ = SAMPLE_FLOAT;
    char lastError_[256] = {};
    bool preferHFP_ = false;

    // Capture thread, used by the emulation thread only
    HANDLE thread_ = nullptr;
    HANDLE stopEvent_ = nullptr;
    DWORD lastStart_ = 0;

    // Both threads
    std::atomic<DWORD> lastRequest_{0};
    std::atomic<bool> threadDone_{true};
    std::mutex mutex_; // for the rest
    std::vector<float> ring_;
    uint64_t written_ = 0;       // frames written since the microphone was opened
    unsigned int session_ = 0;   // number of the opening
    unsigned int rate_ = 0;      // 0: not open

    void Start();
    static DWORD WINAPI ThreadProc(LPVOID param);
    void Run();
    void CaptureLoop();
    void Write(const BYTE* data, size_t frames, bool silent);
    bool InitializeDevice();
    void ReleaseDevice();
    void SetError(const char* format, ...);
};

static MicrophoneInput* microphone = nullptr;

void MicrophoneInput::SetError(const char* format, ...) {
    va_list args;
    va_start(args, format);
    vsnprintf(lastError_, sizeof(lastError_), format, args);
    va_end(args);
}

bool MicrophoneInput::InitializeDevice() {
    HRESULT hr;


    IMMDeviceCollection* collection = nullptr;
    IMMDevice* defaultDevice = nullptr;
    IMMDevice* selectedDevice = nullptr;

    bool is_defaultDevice = false;

    // Get the default capture device
    hr = deviceEnumerator_->GetDefaultAudioEndpoint(
        eCapture, eConsole, &defaultDevice);

    // Enumerate all active capture devices
    hr = deviceEnumerator_->EnumAudioEndpoints(
        eCapture, DEVICE_STATE_ACTIVE, &collection);

    if(FAILED(hr) || !collection) {
        if(!defaultDevice) {
            SetError("Failed to enumerate capture devices: 0x%08X", hr);
            return false;
        }
    }

    // Check whether a device is likely to use HFP
    auto isLikelyHFP = [](IMMDevice* dev) -> bool {
        IAudioClient* client = nullptr;
        WAVEFORMATEX* fmt = nullptr;
        bool result = false;

        HRESULT hr = dev->Activate(
            __uuidof(IAudioClient),
            CLSCTX_ALL, nullptr,
            (void**)&client);

        if(SUCCEEDED(hr)) {
            if(SUCCEEDED(client->GetMixFormat(&fmt))) {
                result = (fmt->nSamplesPerSec <= 16000) &&
                    (fmt->nChannels == 1);

                CoTaskMemFree(fmt);
            }

            client->Release();
        }

        return result;
        };

    // Prefer the default device if it is not likely to use HFP or allow HFP
    if(defaultDevice && (!isLikelyHFP(defaultDevice) || preferHFP_)) {
        selectedDevice = defaultDevice;
        selectedDevice->AddRef();
        is_defaultDevice = true;
    }

    // If the default device is likely HFP, look for a non-HFP device
    if(!selectedDevice && !preferHFP_) {
        UINT count = 0;
        collection->GetCount(&count);

        for(UINT i = 0; i < count; i++) {
            IMMDevice* dev = nullptr;

            if(FAILED(collection->Item(i, &dev)))
                continue;

            if(!isLikelyHFP(dev)) {
                selectedDevice = dev;
                break;
            }

            dev->Release();
        }
    }

    // Fall back to the default device if no non-HFP device is found
    if(!selectedDevice && defaultDevice) {
        selectedDevice = defaultDevice;
        selectedDevice->AddRef();
        is_defaultDevice = true;
    }

    if(defaultDevice)
        defaultDevice->Release();

    if(collection) collection->Release();

    if(!selectedDevice) {
        SetError("No usable capture device found");
        return false;
    }

    device_ = selectedDevice;

    // Get device friendly name
    std::string acpname = "(unknown)";
    IPropertyStore* props = nullptr;

    if(SUCCEEDED(device_->OpenPropertyStore(STGM_READ, &props))) {
        PROPVARIANT varName;
        PropVariantInit(&varName);

        if(SUCCEEDED(props->GetValue(
            PKEY_Device_FriendlyName, &varName))) {
            if(varName.vt == VT_LPWSTR && varName.pwszVal) {
                int size = WideCharToMultiByte(
                    CP_ACP, 0, varName.pwszVal, -1,
                    nullptr, 0, nullptr, nullptr);

                if(size > 0) {
                    std::string temp(size, '\0');

                    WideCharToMultiByte(
                        CP_ACP, 0, varName.pwszVal, -1,
                        &temp[0], size, nullptr, nullptr);

                    acpname = temp.c_str();
                }
            }
        }

        PropVariantClear(&varName);
        props->Release();
    }

    LOG_MSG("mic_input: Selected microphone device: %s%s", acpname.c_str(), is_defaultDevice ? " (default)" : "");

    // Activate audio client
    hr = device_->Activate(
        __uuidof(IAudioClient),
        CLSCTX_ALL,
        nullptr,
        (void**)&audioClient_
    );

    if (FAILED(hr)) {
        SetError("Failed to activate audio client: 0x%08X", hr);
        ReleaseDevice();
        return false;
    }

    // Get default format
    hr = audioClient_->GetMixFormat(&mixFormat_);
    if (FAILED(hr)) {
        SetError("Failed to get mix format: 0x%08X", hr);
        ReleaseDevice();
        return false;
    }

    // Sample format
    bool isFloat = (mixFormat_->wFormatTag == WAVE_FORMAT_IEEE_FLOAT);
    if (mixFormat_->wFormatTag == WAVE_FORMAT_EXTENSIBLE)
        isFloat = IsEqualGUID(((WAVEFORMATEXTENSIBLE*)mixFormat_)->SubFormat, LOCAL_KSDATAFORMAT_SUBTYPE_IEEE_FLOAT);

    if (isFloat && mixFormat_->wBitsPerSample == 32) sampleType_ = SAMPLE_FLOAT;
    else if (!isFloat && mixFormat_->wBitsPerSample == 16) sampleType_ = SAMPLE_S16;
    else if (!isFloat && mixFormat_->wBitsPerSample == 24) sampleType_ = SAMPLE_S24;
    else if (!isFloat && mixFormat_->wBitsPerSample == 32) sampleType_ = SAMPLE_S32;
    else {
        SetError("Unsupported sample format, %u bits", (unsigned int)mixFormat_->wBitsPerSample);
        ReleaseDevice();
        return false;
    }

    // Initialize audio client for capture
    REFERENCE_TIME bufferDuration = CAPTURE_BUFFER_DURATION_MS * REFTIMES_PER_MILLISEC;
    hr = audioClient_->Initialize(
        AUDCLNT_SHAREMODE_SHARED,
        0,
        bufferDuration,
        0,
        mixFormat_,
        nullptr
    );

    if (FAILED(hr)) {
        SetError("Failed to initialize audio client: 0x%08X", hr);
        ReleaseDevice();
        return false;
    }

    // Get capture client
    hr = audioClient_->GetService(
        __uuidof(IAudioCaptureClient),
        (void**)&captureClient_
    );

    if (FAILED(hr)) {
        SetError("Failed to get capture client: 0x%08X", hr);
        ReleaseDevice();
        return false;
    }

    return true;
}

void MicrophoneInput::ReleaseDevice() {
    if (captureClient_) {
        captureClient_->Release();
        captureClient_ = nullptr;
    }

    if (audioClient_) {
        audioClient_->Release();
        audioClient_ = nullptr;
    }

    if (device_) {
        device_->Release();
        device_ = nullptr;
    }

    if (mixFormat_) {
        CoTaskMemFree(mixFormat_);
        mixFormat_ = nullptr;
    }
}

/* called by the emulation when a card records and no thread runs */
void MicrophoneInput::Start() {
    const DWORD now = GetTickCount();

    // not again and again when the microphone can not be opened
    if (lastStart_ != 0 && now - lastStart_ < CAPTURE_IDLE_CLOSE_MS) return;
    lastStart_ = now ? now : 1;

    Stop();
    preferHFP_ = static_cast<Section_prop*>(control->GetSection("sblaster"))->Get_bool("prefer hfp");
    stopEvent_ = CreateEvent(nullptr, TRUE, FALSE, nullptr);
    if (!stopEvent_) return;
    threadDone_ = false;
    thread_ = CreateThread(nullptr, 0, ThreadProc, this, 0, nullptr);
    if (!thread_) threadDone_ = true;
}

void MicrophoneInput::Stop() {
    if (thread_) {
        SetEvent(stopEvent_);
        WaitForSingleObject(thread_, INFINITE);
        CloseHandle(thread_);
        thread_ = nullptr;
    }
    if (stopEvent_) {
        CloseHandle(stopEvent_);
        stopEvent_ = nullptr;
    }
}

DWORD WINAPI MicrophoneInput::ThreadProc(LPVOID param) {
    static_cast<MicrophoneInput*>(param)->Run();
    return 0;
}

void MicrophoneInput::Run() {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    lastError_[0] = 0;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
        __uuidof(IMMDeviceEnumerator), (void**)&deviceEnumerator_);
    if (FAILED(hr)) {
        SetError("Failed to create device enumerator: 0x%08X", (unsigned int)hr);
    }
    else if (InitializeDevice()) {
        hr = audioClient_->Start();
        if (FAILED(hr)) {
            SetError("Failed to start audio client: 0x%08X", (unsigned int)hr);
        }
        else {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                ring_.assign(CAPTURE_RING_FRAMES * 2u, 0.0f);
                written_ = 0;
                session_++;
                rate_ = mixFormat_->nSamplesPerSec;
            }
            CaptureLoop();
            {
                std::lock_guard<std::mutex> lock(mutex_);
                rate_ = 0;
            }
            audioClient_->Stop();
            LOG_MSG("mic_input: microphone closed");
        }
    }
    if (lastError_[0]) LOG_MSG("mic_input: %s", lastError_);

    ReleaseDevice();
    if (deviceEnumerator_) {
        deviceEnumerator_->Release();
        deviceEnumerator_ = nullptr;
    }
    if (SUCCEEDED(com)) CoUninitialize();
    threadDone_ = true;
}

void MicrophoneInput::CaptureLoop() {
    // process every 10 ms, until stopped or no card records
    while (WaitForSingleObject(stopEvent_, 10) != WAIT_OBJECT_0 &&
           GetTickCount() - lastRequest_ < CAPTURE_IDLE_CLOSE_MS) {
        UINT32 packetLength = 0;
        HRESULT hr = captureClient_->GetNextPacketSize(&packetLength);

        while (SUCCEEDED(hr) && packetLength > 0) {
            BYTE* data = nullptr;
            UINT32 numFrames = 0;
            DWORD flags = 0;

            hr = captureClient_->GetBuffer(&data, &numFrames, &flags, nullptr, nullptr);
            if (FAILED(hr)) break;
            Write(data, numFrames, (flags & AUDCLNT_BUFFERFLAGS_SILENT) || !data);
            captureClient_->ReleaseBuffer(numFrames);
            hr = captureClient_->GetNextPacketSize(&packetLength);
        }

        if (FAILED(hr)) { // unplugged, or its format was changed: opened again at the next request
            SetError("Capture failed: 0x%08X", (unsigned int)hr);
            break;
        }
    }
}

/* frames of the device's format to the ring, as float stereo */
void MicrophoneInput::Write(const BYTE* data, size_t frames, bool silent) {
    const size_t align = mixFormat_->nBlockAlign;
    const size_t size = mixFormat_->wBitsPerSample / 8u;
    const unsigned int channels = mixFormat_->nChannels >= 2 ? 2 : 1;

    std::lock_guard<std::mutex> lock(mutex_);
    for (size_t i = 0; i < frames; i++) {
        float* out = &ring_[(size_t)(written_++ & (CAPTURE_RING_FRAMES - 1u)) * 2u];
        out[0] = out[1] = 0.0f;
        if (silent) continue;
        for (unsigned int c = 0; c < channels; c++) {
            const BYTE* p = data + i * align + c * size;
            int32_t v = 0;
            switch (sampleType_) {
                case SAMPLE_FLOAT: memcpy(&out[c], p, 4); continue;
                case SAMPLE_S16:   v = (int32_t)(((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 24)); break;
                case SAMPLE_S24:   v = (int32_t)(((uint32_t)p[0] << 8) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 24)); break;
                case SAMPLE_S32:   memcpy(&v, p, 4); break;
            }
            out[c] = (float)((double)v / 2147483648.0);
        }
        if (channels == 1) out[1] = out[0];
    }
}

void MicrophoneInput::Generate(MicClient& client, uint8_t* buffer, size_t bytes,
                               double sampleRate, bool stereo, bool signed16bit) {
    const size_t channels = stereo ? 2 : 1;
    const size_t frames = bytes / (channels * (signed16bit ? 2 : 1));

    lastRequest_ = GetTickCount();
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
