/*
 *  Copyright (C) 2024 DOSBox-X Team
 *
 *  Host microphone input for the sound cards that can record - Windows WASAPI implementation
 */

#include "dosbox.h"
#include "control.h"
#include "logging.h"
#include "mic_input.h"

#if defined(MIC_WASAPI)

// Prevent Windows min/max macros from conflicting with std::min/std::max
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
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

// PKEY_Device_FriendlyName, defined locally as well: the libraries of MinGW-w64 do not have it
static const PROPERTYKEY LOCAL_PKEY_Device_FriendlyName =
    { { 0xa45c254e, 0xdf1c, 0x4efd, { 0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0 } }, 14 };

// Reference time units (100-nanosecond intervals)
#define REFTIMES_PER_MILLISEC  10000

// WASAPI buffer duration in milliseconds
#define CAPTURE_BUFFER_DURATION_MS  100

class MicBackendWASAPI : public MicBackend {
public:
    MicBackendWASAPI() {
        preferHFP_ = static_cast<Section_prop*>(control->GetSection("sblaster"))->Get_bool("prefer hfp");
    }
    bool Open(unsigned int& rate, std::string& error) override;
    bool Capture(std::string& error) override;
    void Close() override;

private:
    enum SampleType { SAMPLE_FLOAT, SAMPLE_S16, SAMPLE_S24, SAMPLE_S32 };

    IMMDeviceEnumerator* deviceEnumerator_ = nullptr;
    IMMDevice* device_ = nullptr;
    IAudioClient* audioClient_ = nullptr;
    IAudioCaptureClient* captureClient_ = nullptr;
    WAVEFORMATEX* mixFormat_ = nullptr;
    SampleType sampleType_ = SAMPLE_FLOAT;
    std::vector<float> out_;
    char lastError_[256] = {};
    bool preferHFP_ = false;
    bool com_ = false;

    void Write(const BYTE* data, size_t frames, bool silent);
    bool InitializeDevice();
    void ReleaseDevice();
    void SetError(const char* format, ...);
};

MicBackend* MIC_CreateBackend() {
    return new MicBackendWASAPI();
}

void MicBackendWASAPI::SetError(const char* format, ...) {
    va_list args;
    va_start(args, format);
    vsnprintf(lastError_, sizeof(lastError_), format, args);
    va_end(args);
}

bool MicBackendWASAPI::InitializeDevice() {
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
            LOCAL_PKEY_Device_FriendlyName, &varName))) {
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

void MicBackendWASAPI::ReleaseDevice() {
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

bool MicBackendWASAPI::Open(unsigned int& rate, std::string& error) {
    com_ = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));

    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
        __uuidof(IMMDeviceEnumerator), (void**)&deviceEnumerator_);
    if (FAILED(hr)) {
        SetError("Failed to create device enumerator: 0x%08X", (unsigned int)hr);
    }
    else if (InitializeDevice()) {
        hr = audioClient_->Start();
        if (SUCCEEDED(hr)) {
            rate = mixFormat_->nSamplesPerSec;
            return true;
        }
        SetError("Failed to start audio client: 0x%08X", (unsigned int)hr);
    }
    error = lastError_;
    return false;
}

void MicBackendWASAPI::Close() {
    if (audioClient_) audioClient_->Stop();
    ReleaseDevice();
    if (deviceEnumerator_) {
        deviceEnumerator_->Release();
        deviceEnumerator_ = nullptr;
    }
    if (com_) CoUninitialize();
}

bool MicBackendWASAPI::Capture(std::string& error) {
    Sleep(10);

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

    if (FAILED(hr)) { // unplugged, or its format was changed
        SetError("Capture failed: 0x%08X", (unsigned int)hr);
        error = lastError_;
        return false;
    }
    return true;
}

/* frames of the device's format as float stereo */
void MicBackendWASAPI::Write(const BYTE* data, size_t frames, bool silent) {
    const size_t align = mixFormat_->nBlockAlign;
    const size_t size = mixFormat_->wBitsPerSample / 8u;
    unsigned int channels = mixFormat_->nChannels >= 2 ? 2 : 1;

    out_.assign(frames * 2u, 0.0f);
    if (silent) channels = 0;
    for (size_t i = 0; i < frames; i++) {
        float* out = &out_[i * 2u];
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
    MIC_Captured(out_.data(), frames);
}

#endif // MIC_WASAPI
