/*
 *  Copyright (C) 2002-2021  The DOSBox Team
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU Library General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License along
 *  with this program; if not, write to the Free Software Foundation, Inc.,
 *  51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 */

#if C_FLUIDSYNTH
#include <fluidsynth.h>
#else
#include "fluidsynth.h"
#endif
#include <math.h>
#include <string.h>
#include "control.h"

/* Protect against multiple inclusions */
#ifndef MIXER_BUFSIZE
#include "mixer.h"
#endif

std::string GetDOSBoxXPath(bool withexe = false);

static MixerChannel *synthchan = NULL;
static fluid_synth_t *synth_soft = NULL;
static int synthsamplerate = 0;
static uint8_t master_volume = 128;

static void synth_log(int level,
#if !defined (FLUIDSYNTH_VERSION_MAJOR) || FLUIDSYNTH_VERSION_MAJOR >= 2 // Let version 2.x be the default
                      const
#endif
                      char *message,
                      void *data) {
    (void)data;//UNUSED

	switch (level) {
	case FLUID_PANIC:
	case FLUID_ERR:
		LOG(LOG_ALL,LOG_ERROR)("%s", message);
		break;

	case FLUID_WARN:
		LOG(LOG_ALL,LOG_WARN)("%s", message);
		break;

	default:
		LOG(LOG_ALL,LOG_NORMAL)("%s", message);
		break;
	}
}

static void synth_CallBack(Bitu len) {
	if (synth_soft != NULL) {
		fluid_synth_write_s16(synth_soft, (int)len, MixTemp, 0, 2, MixTemp, 1, 2);
		if (master_volume < 128) {
			for (unsigned int i=0;i < (len*2);i++) {
				((int16_t*)MixTemp)[i] = (int16_t)(((((int16_t*)MixTemp)[i]) * master_volume) >> 7);
			}
		}
		synthchan->AddSamples_s16(len,(int16_t *)MixTemp);
	}
}

#if defined (WIN32) || defined (OS2)
#	define PATH_SEP "\\"
#else
#	define PATH_SEP "/"
#endif

std::string Find_SoundFont(const std::string& sf /* Should not include path separators */) {

    std::string result = "";
    std::string exepath = GetDOSBoxXPath();
    std::string curdir = Cross::GetCurDir();
    std::string respath = Cross::GetPlatformResDir();

#if defined(MACOSX)
    std::string mac_sfdir = "~/Library/Audio/Sounds/Banks/";
    Cross::ResolveHomedir(mac_sfdir);
#endif
    const char* soundfonts[] = {
        // If a soundfont is specified, check it first.
        // If not found, check the default soundfonts below.
        sf.empty() ? "" : sf.c_str(),
        "default.sf2",
        "FluidR3_GM.sf2",
        "GeneralUser_GS.sf2",
        "GeneralUser-GS.sf2"
    };

    const char* directories[] = {
        curdir.c_str(),
        respath.c_str(),
        exepath.c_str(),
#if defined (WIN32)
        "C:\\soundfonts\\", // default for windows according to fluidsynth docs
        "C:\\DOSBox-X\\"
#else
        // Default on "other" platforms according to fluidsynth docs
        // This works on RH and Fedora, if a soundfont is installed
        "/usr/share/soundfonts/",
        "/usr/share/sounds/sf2/"
#if defined (MACOSX)
        // Default on macOS
        , "/Library/Audio/Sounds/Banks/",
        mac_sfdir.c_str()
#endif
#endif
    };

    for(size_t d = 0; d < sizeof(directories) / sizeof(directories[0]); d++) {
        for(size_t i = 0; i < sizeof(soundfonts) / sizeof(soundfonts[0]); i++) {
            if(soundfonts[i][0] == '\0') {
                // Prevent calling fopen() on a directory
                // (std::string(directories[d]) + "" still evaluates to that
                // directory itself); on Linux, calling fopen() on a directory
                // may be successful and thus would let the directory be
                // returned as the found soundfont
                continue;
            }
            const std::string path = std::string(directories[d]) + soundfonts[i];
            if(FILE* file = fopen(path.c_str(), "r")) {
                fclose(file);
                result = path;
                break;
            }
        }
        if(!result.empty()) break;
    }
    return result;
}


void ResolvePath(std::string& in);
class MidiHandler_synth: public MidiHandler {
private:
	std::string fsinfo = "";
	fluid_settings_t *settings;
	int sfont_id;
	bool isOpen;

	void PlayEvent(uint8_t *msg, Bitu len) {
		uint8_t event = msg[0], channel, p1, p2;

		if (roland_gs_sysex) {
			if (msg[1] == 0x41/*Roland*/ && msg[3] == 0x42/*GS*/ && msg[4] == 0x12/*Send*/ && len >= 9) {
				const uint32_t addr =
					((uint32_t)msg[5] << 16) +
					((uint32_t)msg[6] <<  8) +
					(uint32_t)msg[7];

				if (addr == 0x400004) { /* MASTER VOLUME */
					/* Fluidsynth doesn't appear to support this message, so we have to handle it ourself. */
					master_volume = msg[8];
					if (master_volume >= 127) master_volume = 128;
					LOG_MSG("MIDI synth: MASTER VOLUME %u",master_volume);
					return;
				}
			}
		}

		switch (event) {
		case 0xf0:
		case 0xf7:
			LOG(LOG_MISC,LOG_DEBUG)("SYNTH: sysex 0x%02x len %lu", (int)event, (long unsigned)len);
			fluid_synth_sysex(synth_soft, (char *)(msg + 1), (int)(len - 1), NULL, NULL, NULL, 0);
			return;
		case 0xf9:
			LOG(LOG_MISC,LOG_DEBUG)("SYNTH: midi tick");
			return;
		case 0xff:
			master_volume = 128;
			LOG(LOG_MISC,LOG_DEBUG)("SYNTH: system reset");
			fluid_synth_system_reset(synth_soft);
			return;
		case 0xf1: case 0xf2: case 0xf3: case 0xf4:
		case 0xf5: case 0xf6: case 0xf8: case 0xfa:
		case 0xfb: case 0xfc: case 0xfd: case 0xfe:
			LOG(LOG_MISC,LOG_WARN)("SYNTH: unhandled event 0x%02x", (int)event);
			return;
		}

		channel = event & 0xf;
		p1 = len > 1 ? msg[1] : 0;
		p2 = len > 2 ? msg[2] : 0;

		LOG(LOG_MISC,LOG_DEBUG)("SYNTH: event 0x%02x channel %d, 0x%02x 0x%02x",
			(int)event, (int)channel, (int)p1, (int)p2);

		switch (event & 0xf0) {
		case 0x80:
			fluid_synth_noteoff(synth_soft, channel, p1);
			break;
		case 0x90:
			fluid_synth_noteon(synth_soft, channel, p1, p2);
			break;
		case 0xb0:
			fluid_synth_cc(synth_soft, channel, p1, p2);
			break;
		case 0xc0:
			fluid_synth_program_change(synth_soft, channel, p1);
			break;
		case 0xd0:
			fluid_synth_channel_pressure(synth_soft, channel, p1);
			break;
		case 0xe0:
			fluid_synth_pitch_bend(synth_soft, channel, (p2 << 7) | p1);
			break;
		}
	};

public:
	MidiHandler_synth() : MidiHandler(),isOpen(false) {};

	const char * GetName(void) override {
		return "synth";
	};

	bool Open(const char *conf) override {
		if (isOpen) return false;

		std::string sf = "";

		/* Sound font file required */
		if (!conf || (conf[0] == '\0')) {
            sf = Find_SoundFont("");
            if(sf.empty()) {
                LOG_MSG("MIDI:synth: Specify .SF2 sound font file with midiconfig=");
                return false;
            }
		} else {
			sf = std::string(conf);
			ResolvePath(sf);
            if(sf.find('/') == std::string::npos &&
                sf.find('\\') == std::string::npos) {
                // If no directories specified, search for the soundfont in standard directories.
                const std::string temp = Find_SoundFont(sf);
                if(!temp.empty()) sf = temp;
            }
		}

		fluid_set_log_function(FLUID_PANIC, synth_log, NULL);
		fluid_set_log_function(FLUID_ERR, synth_log, NULL);
		fluid_set_log_function(FLUID_WARN, synth_log, NULL);
		fluid_set_log_function(FLUID_INFO, synth_log, NULL);
		fluid_set_log_function(FLUID_DBG, synth_log, NULL);

		/* Create the settings. */
		settings = new_fluid_settings();
		if (settings == NULL) {
			LOG(LOG_MISC,LOG_WARN)("SYNTH: Error allocating MIDI soft synth settings");
			return false;
		}

		fluid_settings_setstr(settings, "audio.sample-format", "16bits");
		fluid_settings_setnum(settings, "synth.sample-rate", (double)synthsamplerate);
		//fluid_settings_setnum(settings, "synth.gain", 0.5);

		/* Create the synthesizer. */
		synth_soft = new_fluid_synth(settings);
		if (synth_soft == NULL) {
			LOG(LOG_MISC,LOG_WARN)("SYNTH: Error initialising MIDI soft synth");
			delete_fluid_settings(settings);
			return false;
		}

		/* Load a SoundFont */
		sfont_id = fluid_synth_sfload(synth_soft, sf.c_str(), 0);
		if (sfont_id == -1) {
			extern std::string capturedir;
			std::string str = capturedir + std::string(PATH_SEP) + sf;
			sfont_id = fluid_synth_sfload(synth_soft, str.c_str(), 0);
		}

		if (sfont_id == -1) {
			LOG(LOG_MISC,LOG_WARN)("SYNTH: Failed to load MIDI sound font file \"%s\"", sf.c_str());
			delete_fluid_synth(synth_soft);
			delete_fluid_settings(settings);
			return false;
		}
		sffile=sf;
		fsinfo="Sound font: "+sf;

		master_volume = 128;
		synthchan = MIXER_AddChannel(synth_CallBack, (unsigned int)synthsamplerate, "SYNTH");
		synthchan->Enable(false);
		isOpen = true;
		return true;
	};

	void Close(void) override {
		if (!isOpen) return;

		synthchan->Enable(false);
		MIXER_DelChannel(synthchan);
		delete_fluid_synth(synth_soft);
		delete_fluid_settings(settings);

		synthchan = NULL;
		synth_soft = NULL;
		settings = NULL;
		isOpen = false;
	};

	void PlayMsg(uint8_t *msg) override {
		synthchan->Enable(true);
		PlayEvent(msg, MIDI_evt_len[*msg]);
	};

	void PlaySysex(uint8_t *sysex, Bitu len) override {
		PlayEvent(sysex, len);
	};

	void ListAll(Program* base) override {
		base->WriteOut("  %s\n",fsinfo.c_str());
	}

};

MidiHandler_synth Midi_synth;

class MidiHandler_fluidsynth : public MidiHandler {
private:
	std::string fsinfo = "";
	std::string soundfont;
	int soundfont_id;
	fluid_settings_t *settings;
	fluid_synth_t *synth;
	fluid_audio_driver_t* adriver;
public:
	MidiHandler_fluidsynth() : MidiHandler() {};
	const char* GetName(void) override { return "fluidsynth"; }
	void PlaySysex(uint8_t * sysex, Bitu len) override {
		fluid_synth_sysex(synth, (char*)sysex, (int)len, NULL, NULL, NULL, 0);
	}

	void PlayMsg(uint8_t * msg) override {
		unsigned char chanID = msg[0] & 0x0F;
		switch (msg[0] & 0xF0) {
		case 0x80:
			fluid_synth_noteoff(synth, chanID, msg[1]);
			break;
		case 0x90:
			fluid_synth_noteon(synth, chanID, msg[1], msg[2]);
			break;
		case 0xB0:
			fluid_synth_cc(synth, chanID, msg[1], msg[2]);
			break;
		case 0xC0:
			fluid_synth_program_change(synth, chanID, msg[1]);
			break;
		case 0xD0:
			fluid_synth_channel_pressure(synth, chanID, msg[1]);
			break;
		case 0xE0: {
			long theBend = ((long)msg[1] + (long)(msg[2] << 7));
			fluid_synth_pitch_bend(synth, chanID, theBend);
		}
				   break;
		default:
			LOG(LOG_MISC, LOG_WARN)("MIDI:fluidsynth: Unknown Command: %08lx", (long)msg[0]);
			break;
		}
	}

	void Close(void) override {
		if (soundfont_id >= 0) {
			fluid_synth_sfunload(synth, soundfont_id, 0);
		}
		delete_fluid_audio_driver(adriver);
		delete_fluid_synth(synth);
		delete_fluid_settings(settings);
	}

	bool Open(const char * conf) override {
		(void)conf;

		Section_prop *section = static_cast<Section_prop *>(control->GetSection("midi"));
		std::string sf = section->Get_string("fluid.soundfont");
        if(sf.empty()) { // Let's try to find a soundfont before bailing
            sf = Find_SoundFont("");
            if(sf.empty()) {
                LOG_MSG("MIDI:fluidsynth: SoundFont not specified");
                return false;
            }
        }
        else {
            ResolvePath(sf);

            if(sf.find('/') == std::string::npos &&
                sf.find('\\') == std::string::npos) {
                // If no directories specified, search for the soundfont in standard directories.
                const std::string temp = Find_SoundFont(sf);
                if(!temp.empty()) sf = temp;
            }
        }
		soundfont.assign(sf);
		settings = new_fluid_settings();

		if (strcmp(section->Get_string("fluid.driver"), "default") != 0) {
			fluid_settings_setstr(settings, "audio.driver", section->Get_string("fluid.driver"));
		}
#if defined (__linux__) // Let's use pulseaudio as default on Linux, and not the FluidSynth default of Jack
		else {
			fluid_settings_setstr(settings, "audio.driver", "pulseaudio");
		}
#endif
#if defined (WIN32) && !defined(HX_DOS)
		else {
			fluid_settings_setstr(settings, "audio.driver", "dsound"); // Explicitly set audio driver to be dsound as default for Windows
		}
#endif //WIN32

		fluid_settings_setnum(settings, "synth.sample-rate", atof(section->Get_string("fluid.samplerate")));
		fluid_settings_setnum(settings, "synth.gain", atof(section->Get_string("fluid.gain")));
		fluid_settings_setint(settings, "synth.polyphony", section->Get_int("fluid.polyphony"));
		if (strcmp(section->Get_string("fluid.cores"), "default") != 0) {
			fluid_settings_setnum(settings, "synth.cpu-cores", atof(section->Get_string("fluid.cores")));
		}
		
		std::string period=section->Get_string("fluid.periods"), periodsize=section->Get_string("fluid.periodsize");
		if (period=="default") {
#if defined (WIN32)
			period="8";
#else
			period="16";
#endif
		}
		if (periodsize=="default") {
#if defined (WIN32)
			periodsize="512";
#else
			periodsize="64";
#endif
		}
		 int major = 0, minor = 0, micro = 0;
		 fluid_version(&major, &minor, &micro);
		#if !defined (FLUIDSYNTH_VERSION_MAJOR) 
		if(1)
		#else 
		if (major >= 2)
		#endif
		{
		fluid_settings_setint(settings, "audio.periods", atoi(period.c_str()));
		fluid_settings_setint(settings, "audio.period-size", atoi(periodsize.c_str()));
		fluid_settings_setint(settings, "synth.reverb.active", !strcmp(section->Get_string("fluid.reverb"), "yes")?1:0);
		fluid_settings_setint(settings, "synth.chorus.active", !strcmp(section->Get_string("fluid.chorus"), "yes")?1:0);
		}
		else {
		fluid_settings_setnum(settings, "audio.periods", atof(period.c_str()));
		fluid_settings_setnum(settings, "audio.period-size", atof(periodsize.c_str()));
		fluid_settings_setstr(settings, "synth.reverb.active", section->Get_string("fluid.reverb"));
		fluid_settings_setstr(settings, "synth.chorus.active", section->Get_string("fluid.chorus"));
		}

		synth = new_fluid_synth(settings);
		if (!synth) {
			LOG_MSG("MIDI:fluidsynth: Can't open synthesiser");
			delete_fluid_settings(settings);
			return false;
		}

		adriver = new_fluid_audio_driver(settings, synth);
		if (!adriver) {
			LOG_MSG("MIDI:fluidsynth: Can't create audio driver");
			delete_fluid_synth(synth);
			delete_fluid_settings(settings);
			return false;
		}

		fluid_synth_set_reverb(synth, atof(section->Get_string("fluid.reverb.roomsize")), atof(section->Get_string("fluid.reverb.damping")), atof(section->Get_string("fluid.reverb.width")), atof(section->Get_string("fluid.reverb.level")));

		fluid_synth_set_chorus(synth, section->Get_int("fluid.chorus.number"), atof(section->Get_string("fluid.chorus.level")), atof(section->Get_string("fluid.chorus.speed")), atof(section->Get_string("fluid.chorus.depth")), section->Get_int("fluid.chorus.type"));
		LOG_MSG("MIDI:fluidsynth: version %d.%d.%d", major, minor, micro);
		/* Optionally load a soundfont */
		if (!soundfont.empty()) {
			soundfont_id = fluid_synth_sfload(synth, soundfont.c_str(), 1);
			if (soundfont_id == FLUID_FAILED) {
				/* Just consider this a warning (fluidsynth already prints) */
                soundfont.clear();
				soundfont_id = -1;
			}
			else {
				sffile=soundfont;
				fsinfo="Sound font: "+soundfont;
				LOG_MSG("MIDI:fluidsynth: Loaded SoundFont: %s", soundfont.c_str());
			}
		}
		else {
            soundfont_id = -1;
			LOG_MSG("MIDI:fluidsynth: No SoundFont loaded");
		}
        if(soundfont_id == -1) sffile = "Not available";
        return true;
	}

	void ListAll(Program* base) override {
		base->WriteOut("  %s\n",fsinfo.c_str());
	}
};

MidiHandler_fluidsynth Midi_fluidsynth;
