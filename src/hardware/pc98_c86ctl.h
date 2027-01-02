#pragma once

#include <windows.h>
#include <unknwn.h>
#include <cstdint>
#include <string>

// C86CTL 1.x ABI subset from https://github.com/honet/c86ctl/blob/b2464909/c86ctl/src/c86ctl.h
// Copyright (c) 2009-2012, honet. All rights reserved.
/*
Copyright (c) 2014, KIICHIRO KOTAJIMA
All rights reserved.

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are met:

* Redistributions of source code must retain the above copyright notice, this
  list of conditions and the following disclaimer.

* Redistributions in binary form must reproduce the above copyright notice,
  this list of conditions and the following disclaimer in the documentation
  and/or other materials provided with the distribution.

* Neither the name of c86ctl nor the names of its
  contributors may be used to endorse or promote products derived from
  this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
*/

class C86Ctl {
    struct IRealChipBase : IUnknown {
        virtual int STDMETHODCALLTYPE initialize() = 0;
        virtual int STDMETHODCALLTYPE deinitialize() = 0;
        virtual int STDMETHODCALLTYPE getNumberOfChip() = 0;
        virtual HRESULT STDMETHODCALLTYPE getChipInterface(int, REFIID, void **) = 0;
    };

    struct IRealChip : IUnknown {
        virtual int STDMETHODCALLTYPE reset() = 0;
        virtual void STDMETHODCALLTYPE out(UINT, UCHAR) = 0;
        virtual UCHAR STDMETHODCALLTYPE in(UINT) = 0;
    };

    enum ChipType { Unknown = 0, Opna = 1, Opm = 2, Opn3l = 3, Opl3 = 4 };
    struct Devinfo;
    struct IGimic2 : IUnknown {
        virtual int STDMETHODCALLTYPE getFWVer(UINT *, UINT *, UINT *, UINT *) = 0;
        virtual int STDMETHODCALLTYPE getMBInfo(Devinfo *) = 0;
        virtual int STDMETHODCALLTYPE getModuleInfo(Devinfo *) = 0;
        virtual int STDMETHODCALLTYPE setSSGVolume(UCHAR) = 0;
        virtual int STDMETHODCALLTYPE getSSGVolume(UCHAR *) = 0;
        virtual int STDMETHODCALLTYPE setPLLClock(UINT) = 0;
        virtual int STDMETHODCALLTYPE getPLLClock(UINT *) = 0;
        virtual int STDMETHODCALLTYPE getModuleType(ChipType *) = 0;
    };

    HMODULE library = nullptr;
    IRealChipBase *base = nullptr;
    IRealChip *chip = nullptr;
    int timer_control = -1;

    bool select_chip()
    {
        constexpr GUID iid_gimic = {0x47141a01, 0x15f5, 0x4bf5, {0x95,0x54,0xca,0x7a,0xac,0xd5,0x4b,0xb8}};
        constexpr GUID iid_chip = {0xf959c007, 0x6b4d, 0x46f3, {0xbb,0x60,0x9b,0x08,0x97,0xc7,0xe6,0x42}};

        const int count = base->getNumberOfChip();
        for (int i = 0; i < count; ++i) {
            void *ptr = nullptr;
            if (base->getChipInterface(i, iid_gimic, &ptr) != S_OK || !ptr)
                continue;
            auto *info = static_cast<IGimic2 *>(ptr);
            ChipType type = Unknown;
            int result = info->getModuleType(&type);
            // OPN3L has a fixed clock. Override C86CTL's saved PLL setting on OPNA.
            if (result == 0 && type == Opna)
                result = info->setPLLClock(7987200);
            info->Release();
            if (result != 0 || (type != Opna && type != Opn3l))
                continue;
            ptr = nullptr;
            if (base->getChipInterface(i, iid_chip, &ptr) == S_OK && ptr) {
                chip = static_cast<IRealChip *>(ptr);
                return true;
            }
        }
        return false;
    }

public:
    C86Ctl() = default;
    C86Ctl(const C86Ctl &) = delete;
    C86Ctl &operator=(const C86Ctl &) = delete;
    ~C86Ctl() { close(); }

    bool open()
    {
        close();
        // Only load a DLL next to the emulator, regardless of the current directory.
        wchar_t path[MAX_PATH];
        const DWORD len = GetModuleFileNameW(nullptr, path, MAX_PATH);
        if (!len || len >= MAX_PATH)
            return false;
        std::wstring dll(path, len);
        const auto slash = dll.rfind(L'\\');
        if (slash == std::wstring::npos)
            return false;
        dll.replace(slash + 1, std::wstring::npos, L"c86ctl.dll");
        library = LoadLibraryExW(dll.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!library)
            return false;

        constexpr GUID iid_base = {0x5c457918, 0xe66d, 0x4ac1, {0x8c,0xb5,0xb9,0x1c,0x47,0x04,0xdf,0x79}};
        using Factory = HRESULT (WINAPI *)(REFIID, void **);
        void *proc = reinterpret_cast<void *>(GetProcAddress(library, "CreateInstance"));
        const auto create = reinterpret_cast<Factory>(proc);
        void *ptr = nullptr;
        if (create && create(iid_base, &ptr) == S_OK && ptr) {
            auto *instance = static_cast<IRealChipBase *>(ptr);
            if (instance->initialize() == 0)
                base = instance;
            else
                instance->Release();
        }
        if (!base || !select_chip()) {
            close();
            return false;
        }
        reset();
        return true;
    }

    void close()
    {
        if (chip) {
            chip->reset();
            chip->Release();
            chip = nullptr;
        }
        if (base) {
            base->deinitialize();
            base->Release();
            base = nullptr;
        }
        if (library) {
            FreeLibrary(library);
            library = nullptr;
        }
    }

    void reset()
    {
        timer_control = -1;
        chip->reset();
    }

    void write(unsigned addr, uint8_t data)
    {
        // Keep GPIO, ADPCM, test and standby registers local.
        const unsigned reg = addr & 0xff;
        const bool rhythm = addr == 0x10 || addr == 0x11 || (addr >= 0x18 && addr <= 0x1d);
        const bool control = addr == 0x22 || (addr >= 0x24 && addr <= 0x29);
        const bool fm = reg >= 0x30 && reg <= 0xb6 && (reg & 3) != 3 &&
                        !(addr >= 0x1a8 && addr <= 0x1ae);
        if (addr > 0x0d && !rhythm && !control && !fm)
            return;

        // DOSBox-X handles timer IRQs. Skip repeated acknowledgements outside CSM.
        if (addr == 0x27) {
            if (data == timer_control && !(data & 0x80))
                return;
            timer_control = data;
        }
        chip->out(addr, data);
    }
};
