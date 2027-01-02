/*
 *  Copyright Notice:
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  ISA Windows Sound System card wrapping CS4231.
 *  Config register from 86Box snd_wss.c (Sarah Walker, TheCollector1995).
 *
 *  In PC-98 mode it is the one of the later PC-9821 models ("Undocumented 9801, 9821 Volume 2",
 *  io_sound.txt): F40h IRQ and DMA channel, F43h ID, F44h-F47h the CS4231. 0C24h selects one of the I/O
 *  addresses of the sound hardware, 0C2Bh and 0C2Dh read and set it. Only the first one, that of F40h,
 *  can be moved here. F48h and F49h are "details unknown" there and not emulated.
 */

#include <iostream>
#include <string>
#include "dosbox.h"
#include "inout.h"
#include "logging.h"
#include "mixer.h"
#include "setup.h"
#include "control.h"
#include "mic_input.h"
#include "cs4231.h"

static const int wss_dma[4] = { 0, 0, 1, 3 };
static const int wss_irq[8] = { 5, 7, 9, 10, 11, 12, 14, 15 };

/* PC-98: 255 is "not used". INT0, INT2, INT41, INT5 */
static const uint8_t wss98_dma[8] = { 255, 0, 1, 3, 255, 255, 255, 255 };
static const uint8_t wss98_irq[8] = { 255, 3, 6, 10, 12, 255, 255, 255 };
static const uint16_t wss98_ports[8] = { 0x0F40, 0xA460, 0x0F48, 0, 0x0188, 0x0F4A, 0, 0 };

class WSS;

static WSS *wss_inst = NULL;

class WSS : public Module_base {
public:
	IO_ReadHandleObject ReadHandler;
	IO_WriteHandleObject WriteHandler;
	IO_ReadHandleObject ReadHandler98[4];
	IO_WriteHandleObject WriteHandler98[4];
	MixerObject MixerChan;
	CS4231 codec;
	MixerChannel *chan;
	Bitu base;
	uint8_t config;
	Bitu last_rate;
	uint8_t port_select, sound_id; /* PC-98: 0C24h, A460h */
	uint16_t ports[8];

	void InstallPorts(bool install);
	void SetConfig98(uint8_t val);
	WSS(Section *configuration);
	~WSS() {
		if (wss_inst == this)
			wss_inst = NULL;
	}
};

void WSS::SetConfig98(uint8_t val) {
	config = val;
	codec.SetPlaybackDMA(wss98_dma[val & 7]);
	codec.SetCaptureDMA(wss98_dma[val & 7]);
	codec.SetIRQ(wss98_irq[(val >> 3) & 7]);
}

static void wss_write(Bitu port, Bitu val, Bitu iolen) {
	(void)iolen;
	if (!wss_inst) return;
	Bitu off = port - wss_inst->base;
	if (off < 4 && IS_PC98_ARCH) {
		if (off == 0) wss_inst->SetConfig98((uint8_t)val);
	} else if (off < 4) {
		wss_inst->config = (uint8_t)val;
		wss_inst->codec.SetPlaybackDMA((uint8_t)wss_dma[val & 3]);
		wss_inst->codec.SetCaptureDMA((uint8_t)wss_dma[val & 3]);
		wss_inst->codec.SetIRQ((uint8_t)wss_irq[(val >> 3) & 7]);
		LOG(LOG_MISC,LOG_NORMAL)("WSS: %03Xh in DMA=%u IRQ=%u", (unsigned)port,
			(unsigned)wss_dma[val & 3], (unsigned)wss_irq[(val >> 3) & 7]);
	} else {
		wss_inst->codec.WritePort((uint8_t)(off & 3), (uint8_t)val);
		Bitu r = wss_inst->codec.SampleRate();
		if (r != wss_inst->last_rate && r != 0 && wss_inst->chan) {
			wss_inst->last_rate = r;
			wss_inst->chan->FillUp();
			wss_inst->chan->SetFreq(r);
		}
	}
}

static Bitu wss_read(Bitu port, Bitu iolen) {
	(void)iolen;
	if (!wss_inst) return 0xff;
	Bitu off = port - wss_inst->base;
	if (off < 4 && IS_PC98_ARCH)
		return off == 0 ? wss_inst->config : (off == 3 ? 0x04 : 0xff);
	if (off < 4)
		return (Bitu)(0x04 | (wss_inst->config & 0x40));
	return wss_inst->codec.ReadPort((uint8_t)(off & 3));
}

void WSS::InstallPorts(bool install) {
	if (install) {
		WriteHandler.Install(base, wss_write, IO_MB, 8);
		ReadHandler.Install(base, wss_read, IO_MB, 8);
	} else {
		WriteHandler.Uninstall();
		ReadHandler.Uninstall();
	}
}

/* PC-98: 0C24h, 0C2Bh, 0C2Dh and A460h */
static void wss98_write(Bitu port, Bitu val, Bitu iolen) {
	(void)iolen;
	if (!wss_inst) return;
	if (port == 0x0C24) {
		wss_inst->port_select = (uint8_t)val;
	} else if (port == 0xA460) {
		wss_inst->sound_id = (uint8_t)val;
	} else if ((wss_inst->port_select & 0x20) && (wss_inst->port_select & 0x0F) < 8) {
		uint16_t &p = wss_inst->ports[wss_inst->port_select & 7];
		p = port == 0x0C2B ? (uint16_t)((p & 0xFF00) | val) : (uint16_t)((p & 0x00FF) | (val << 8));
		/* the high byte is written last */
		if (port == 0x0C2D && (wss_inst->port_select & 7) == 0 && (p & ~7u) != wss_inst->base) {
			wss_inst->InstallPorts(false);
			wss_inst->base = p & ~7u;
			wss_inst->InstallPorts(true);
			LOG(LOG_MISC,LOG_NORMAL)("WSS: moved to %04Xh", (unsigned)wss_inst->base);
		}
	}
}

static Bitu wss98_read(Bitu port, Bitu iolen) {
	(void)iolen;
	if (!wss_inst) return 0xff;
	if (port == 0x0C24) return wss_inst->port_select | 0x80u; /* the sound hardware is in use */
	if (port == 0xA460) return 0x70u | (wss_inst->sound_id & 3u); /* PC-9821 with a CS4231 and without the PCM of the 86 board */
	const uint16_t p = wss_inst->ports[wss_inst->port_select & 7];
	return port == 0x0C2B ? (p & 0xFFu) : (p >> 8u);
}

static void WSS_CallBack(Bitu len) {
	if (!wss_inst || !wss_inst->chan) return;
	if (!len) return;
	if (!wss_inst->codec.PlaybackEnabled()) {
		wss_inst->chan->AddSilence();
		return;
	}
	if (len * 4 > MIXER_BUFSIZE)
		len = MIXER_BUFSIZE / 4;
	int16_t *buf = (int16_t *)MixTemp;
	wss_inst->codec.Generate(buf, len);
	wss_inst->chan->AddSamples_s16(len, buf);
}

/* the recording source can change at any time */
static void WSS_OnPropChange(Section *sec) {
	if (wss_inst) wss_inst->codec.SetRecordingSource((CS4231RecSource)MIC_SourceFromString(static_cast<Section_prop*>(sec)->Get_string("recording source")));
}

WSS::WSS(Section *configuration):Module_base(configuration) {
	chan = NULL;
	base = 0;
	config = 0;
	last_rate = 0;
	port_select = 0xE0;
	sound_id = 0;
	for (unsigned int i = 0; i < 8; i++) ports[i] = wss98_ports[i];

	Section_prop *section = static_cast<Section_prop *>(configuration);
	if (!section->Get_bool("wss") || control->opt_silent)
		return;

	int irq = section->Get_int("irq");
	int dma = section->Get_int("dma");

	base = IS_PC98_ARCH ? (Bitu)wss98_ports[0] : (Bitu)section->Get_hex("wssbase");
	codec.Reset();
	config = 0;
	if (IS_PC98_ARCH) {
		uint8_t val = 4 << 3; /* INT5, the usual one of sound hardware */
		for (uint8_t i = 1; i <= 4; i++) if (wss98_irq[i] == irq) val = (uint8_t)(i << 3);
		for (uint8_t i = 1; i <= 3; i++) if (wss98_dma[i] == dma) val |= i;
		SetConfig98(val);
	} else {
		codec.SetIRQ(irq);
		codec.SetPlaybackDMA(dma);
		codec.SetCaptureDMA(dma);
	}
	codec.SetRecordingSource((CS4231RecSource)MIC_SourceFromString(section->Get_string("recording source")));
	codec.SetMixerShim(section->Get_bool("wssmixer"));
	codec.SetAux(0, CS4231_AUX_CD);
	last_rate = codec.SampleRate();

	wss_inst = this;
	InstallPorts(true);
	if (IS_PC98_ARCH) {
		static const uint16_t extra[4] = { 0x0C24, 0x0C2B, 0x0C2D, 0xA460 };
		/* the PC-9801-86 has its own ID at A460h, for the software that uses its PCM part */
		const std::string board = static_cast<Section_prop*>(control->GetSection("pc98"))->Get_string("pc-98 fm board");
		const unsigned int count = (board == "auto" || board == "board86" || board == "board86c") ? 3 : 4;
		for (unsigned int i = 0; i < count; i++) {
			WriteHandler98[i].Install(extra[i], wss98_write, IO_MB);
			ReadHandler98[i].Install(extra[i], wss98_read, IO_MB);
		}
	}
	chan = MixerChan.Install(&WSS_CallBack, (unsigned int)codec.SampleRate(), "WSS");
	chan->Enable(true);
	codec.SetDacChannel(chan);

	LOG_MSG("WSS: Initialized on port %03Xh", (unsigned int)base);
}

static WSS *test = NULL;

/* Save state: appended to the mixer component after the older sound devices */
void POD_Save_WSS(std::ostream& stream) {
	CS4231_SaveRecord(stream, "WSS", wss_inst ? &wss_inst->codec : NULL);
	const uint8_t config = wss_inst ? wss_inst->config : 0;
	stream.write(reinterpret_cast<const char*>(&config), sizeof(config));
	if (IS_PC98_ARCH && wss_inst) {
		stream.write(reinterpret_cast<const char*>(&wss_inst->port_select), sizeof(wss_inst->port_select));
		stream.write(reinterpret_cast<const char*>(&wss_inst->sound_id), sizeof(wss_inst->sound_id));
		stream.write(reinterpret_cast<const char*>(wss_inst->ports), sizeof(wss_inst->ports));
	}
}

void POD_Load_WSS(std::istream& stream) {
	const bool loaded = CS4231_LoadRecord(stream, "WSS", wss_inst ? &wss_inst->codec : NULL);
	uint8_t config = 0;
	stream.read(reinterpret_cast<char*>(&config), sizeof(config));
	if (!stream) { stream.clear(); return; }
	if (!loaded || !wss_inst) return;
	wss_inst->config = config;
	if (IS_PC98_ARCH) {
		uint8_t sel = 0, id = 0;
		uint16_t ports[8] = {};
		stream.read(reinterpret_cast<char*>(&sel), sizeof(sel));
		stream.read(reinterpret_cast<char*>(&id), sizeof(id));
		stream.read(reinterpret_cast<char*>(ports), sizeof(ports));
		if (!stream) { stream.clear(); return; }
		wss_inst->port_select = sel;
		wss_inst->sound_id = id;
		for (unsigned int i = 0; i < 8; i++) wss_inst->ports[i] = ports[i];
		wss_inst->InstallPorts(false);
		wss_inst->base = ports[0] & ~7u;
		wss_inst->InstallPorts(true);
	}
	wss_inst->last_rate = wss_inst->codec.SampleRate();
	if (wss_inst->chan) {
		wss_inst->chan->FillUp();
		wss_inst->chan->SetFreq(wss_inst->last_rate);
	}
}

static void WSS_ShutDown(Section *sec) {
	(void)sec;
	if (test != NULL) {
		delete test;
		test = NULL;
	}
}

void WSS_OnReset(Section *sec) {
	(void)sec;
	if (test != NULL) {
		delete test;
		test = NULL;
	}
	test = new WSS(control->GetSection("wss"));
}

void WSS_Init() {
	control->GetSection("wss")->onpropchange.push_back(&WSS_OnPropChange);
	AddExitFunction(AddExitFunctionFuncPair(WSS_ShutDown), true);
	AddVMEventFunction(VM_EVENT_RESET, AddVMEventFunctionFuncPair(WSS_OnReset));
}
