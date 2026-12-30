/*
 *  Copyright Notice:
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  CS4231 codec extracted from 86Box snd_ad1848.c (AD1848_TYPE_CS4231).
 *
 *  Authors of the 86Box codec:
 *      Sarah Walker, <https://pcem-emulator.co.uk/>
 *      TheCollector1995, <mariogplayer@gmail.com>
 *      RichardG, <richardg867@gmail.com>
 *
 *  Copyright 2008-2020 Sarah Walker.
 *  Copyright 2018-2020 TheCollector1995.
 *  Copyright 2021-2025 RichardG.
 */

#ifdef _MSC_VER
#define _USE_MATH_DEFINES
#include <cmath>
#endif

#include <math.h>
#include <string.h>
#include <vector>
#include <sstream>
#include "dosbox.h"
#include "cs4231.h"
#include "inout.h"
#include "dma.h"
#include "pic.h"
#include "logging.h"
#include "mixer.h"
#include "mic_input.h"

static int cs4231_vols_7bits[128];
static bool cs4231_vols_ready = false;
static CS4231 *cs4231_slots[4] = { NULL, NULL, NULL, NULL };

static const int8_t adpcm_index_table[16] = {
	-1, -1, -1, -1, 2, 4, 6, 8,
	-1, -1, -1, -1, 2, 4, 6, 8
};
static const int16_t adpcm_step_table[89] = {
	7, 8, 9, 10, 11, 12, 13, 14, 16, 17,
	19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
	50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
	130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
	337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
	876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
	2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
	5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
	15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
};

void CS4231_CalibrateEnd(Bitu val) {
	if (val < 4 && cs4231_slots[val])
		cs4231_slots[val]->EndCalibrate();
}

void CS4231_TimerTick(Bitu val) {
	if (val < 4 && cs4231_slots[val])
		cs4231_slots[val]->TimerTick();
}

void CS4231_CaptureTick(Bitu val) {
	if (val < 4 && cs4231_slots[val])
		cs4231_slots[val]->CaptureTick();
}

static const double CS4231_CAPTURE_INTERVAL = 1.0; /* ms */

/* 255: not connected, on the PC-98 */
static void SetIRQLine(uint8_t irq, bool on) {
	if (irq > 15) return;
	if (on) PIC_ActivateIRQ(irq);
	else PIC_DeActivateIRQ(irq);
}

/* A codec record in a save state: a tag, then the length of the codec's state and the state, empty if
 * the device has no codec now (so a load with another configuration skips it). Returns false if the
 * stream has no such record (saved before there was one): the caller keeps its current state. */
void CS4231_SaveRecord(std::ostream &stream, const char *tag, CS4231 *codec) {
	char name[8] = {0};
	strncpy(name, tag, sizeof(name) - 1);
	stream.write(name, sizeof(name));
	std::ostringstream s;
	if (codec) codec->SaveState(s);
	const std::string data = s.str();
	const uint32_t len = (uint32_t)data.size();
	stream.write(reinterpret_cast<const char*>(&len), sizeof(len));
	stream.write(data.data(), (std::streamsize)len);
}

bool CS4231_LoadRecord(std::istream &stream, const char *tag, CS4231 *codec) {
	char name[8] = {0};
	uint32_t len = 0;
	stream.read(name, sizeof(name));
	stream.read(reinterpret_cast<char*>(&len), sizeof(len));
	if (!stream || strncmp(name, tag, sizeof(name)) != 0 || len > 65536) {
		stream.clear(); /* no record: the rest of the component is not there either */
		return false;
	}
	std::string data(len, '\0');
	stream.read(&data[0], (std::streamsize)len);
	if (!stream) { stream.clear(); return false; }
	if (!codec || len == 0) return false;
	std::istringstream s(data);
	return codec->LoadState(s);
}

void CS4231_RestoreEvents(void) {
	for (unsigned s = 0; s < 4; s++)
		if (cs4231_slots[s]) cs4231_slots[s]->RestoreEvents();
}

void CS4231_FeedAuxSource(int src, const int16_t *samples, Bitu frames, unsigned channels, bool swap, Bitu rate) {
	if (src == CS4231_AUX_NONE || channels < 1 || channels > 2 || !samples) return;
	for (unsigned s = 0; s < 4; s++) {
		CS4231 *c = cs4231_slots[s];
		if (!c) continue;
		for (unsigned a = 0; a < 2; a++) {
			if ((int)c->aux_dest[a] != src) continue;
			int16_t tmp[512 * 2];
			Bitu done = 0;
			while (done < frames) {
				Bitu n = frames - done;
				if (n > 512) n = 512;
				for (Bitu i = 0; i < n; i++) {
					for (unsigned ch = 0; ch < 2; ch++) {
						uint16_t v = (uint16_t)samples[(done + i) * channels + (channels == 2 ? ch : 0)];
						if (swap) v = (uint16_t)((v >> 8) | (v << 8));
						tmp[i * 2 + ch] = (int16_t)v;
					}
				}
				c->LoopbackInput(a == 0 ? CS4231_LOOP_AUX1 : CS4231_LOOP_AUX2, tmp, n, rate);
				done += n;
			}
		}
	}
}

static void cs4231_init_vols(void) {
	uint8_t c;
	double attenuation;

	if (cs4231_vols_ready) return;
	for (c = 0; c < 128; c++) {
		attenuation = 0.0;
		if (c & 0x40) {
			if (c < 72)
				attenuation = (c - 72) * -1.5;
		} else {
			if (c & 0x01)
				attenuation -= 1.5;
			if (c & 0x02)
				attenuation -= 3.0;
			if (c & 0x04)
				attenuation -= 6.0;
			if (c & 0x08)
				attenuation -= 12.0;
			if (c & 0x10)
				attenuation -= 24.0;
			if (c & 0x20)
				attenuation -= 48.0;
		}
		attenuation = pow(10, attenuation / 10);
		cs4231_vols_7bits[c] = (int)(attenuation * 65536);
	}
	cs4231_vols_ready = true;
}

CS4231::CS4231() {
	mixer_shim = true;
	aux_dest[0] = aux_dest[1] = CS4231_AUX_NONE;
	dac_chan = NULL;
	pic_slot = -1;
	rec_source = CS4231_REC_SILENCE;
	memset(loop, 0, sizeof(loop));
	cap_hiss_rand = 1;
	cap_tone_angle = 0;
	iw = false;
	Reset();
}

void CS4231::SetDacChannel(MixerChannel *ch) {
	dac_chan = ch;
}

void CS4231::SetMixerShim(bool on) {
	mixer_shim = on;
}

void CS4231::SetAux(unsigned slot, CS4231AuxDest dest) {
	if (slot > 1) return;
	aux_dest[slot] = dest;
}

float CS4231::AuxVol(uint8_t r) {
	if (r & CS4231_MUTE)
		return 0.0f;
	/* bits 4-0 are gain, not attenuation: 00h is +12 dB, 08h (the reset value) 0 dB and 1Fh -34.5 dB,
	 * in 1.5 dB steps (InterWave Programmer's Guide, CLAX1I/CLAX2I, which keep the CS4231 layout) */
	const double gain = 12.0 - 1.5 * (double)(r & 0x1F);
	return (float)pow(10.0, gain / 20.0);
}

void CS4231::UpdateMixerShim(unsigned index) {
	if (!mixer_shim) return;
	if (index == 0xff || index == CS4231_LOUTPUT || index == CS4231_ROUTPUT) {
		if (dac_chan) {
			float l = 0.0f, r = 0.0f;
			if (!(regs[CS4231_LOUTPUT] & CS4231_MUTE))
				l = (float)cs4231_vols_7bits[regs[CS4231_LOUTPUT] & wave_vol_mask] / 65536.0f;
			if (!(regs[CS4231_ROUTPUT] & CS4231_MUTE))
				r = (float)cs4231_vols_7bits[regs[CS4231_ROUTPUT] & wave_vol_mask] / 65536.0f;
			dac_chan->FillUp();
			dac_chan->SetVolume(l, r);
		}
	}
	static const uint8_t regbase[2] = { CS4231_AUX1L, CS4231_AUX2L };
	static const char *chan_name[] = { NULL, "CDAUDIO", "FM", "GUS" };
	static const char *log_name[] = { NULL, "CDA", "OPL", "GUS" };
	unsigned i;
	for (i = 0; i < 2; i++) {
		if (index != 0xff && index != regbase[i] && index != (unsigned)(regbase[i] + 1))
			continue;
		CS4231AuxDest d = aux_dest[i];
		if (d == CS4231_AUX_NONE || d > CS4231_AUX_GUS) continue;
		MixerChannel *mch = MIXER_FindChannel(chan_name[d]);
		if (!mch) continue;
		mch->FillUp();
		mch->SetVolume(AuxVol(regs[regbase[i]]), AuxVol(regs[regbase[i] + 1]));
	}
	if (index > 31) return;
	const char *ch = NULL;
	unsigned volmask = 0x1f;
	if (index == CS4231_LOUTPUT || index == CS4231_ROUTPUT) {
		ch = (dac_chan && dac_chan->name) ? dac_chan->name : "WSS";
		volmask = wave_vol_mask;
	} else if (index == CS4231_AUX1L || index == CS4231_AUX1R) {
		if (aux_dest[0] != CS4231_AUX_NONE && aux_dest[0] <= CS4231_AUX_GUS)
			ch = log_name[aux_dest[0]];
	} else if (index == CS4231_AUX2L || index == CS4231_AUX2R) {
		if (aux_dest[1] != CS4231_AUX_NONE && aux_dest[1] <= CS4231_AUX_GUS)
			ch = log_name[aux_dest[1]];
	}
	if (!ch) return;
	const char *side = (index & 1) ? "RIGHT" : "LEFT";
	if (regs[index] & CS4231_MUTE)
		LOG(LOG_MISC,LOG_NORMAL)("CS4231: I%u in %s %s mute=on", index, ch, side);
	else {
		unsigned v;
		if (index == CS4231_LOUTPUT || index == CS4231_ROUTPUT)
			v = (unsigned)((cs4231_vols_7bits[regs[index] & volmask] * 100 + 32768) / 65536);
		else
			v = (unsigned)(AuxVol(regs[index]) * 100.0f + 0.5f);
		LOG(LOG_MISC,LOG_NORMAL)("CS4231: I%u in %s %s vol=%u", index, ch, side, v);
	}
}

#define CS4231_STATE_FIELDS(X) \
	X(index) X(trd) X(mce) X(regs) X(status) X(irq) X(dma) X(dma_ff) X(dma_data) X(fmt_mask) \
	X(wave_vol_mask) X(enable) X(init) X(aci_count) X(count) X(freq) X(out_l) X(out_r) \
	X(adpcm_predictor) X(adpcm_step_index) X(adpcm_data) X(adpcm_pos) \
	X(cap_dma) X(cap_ff) X(cap_lo) X(cap_active) X(cap_count) X(cap_frac) X(cap_tone_angle) X(cap_hiss_rand)
/* version 2 adds these after the version 1 fields */
#define CS4231_STATE_FIELDS_V2(X) \
	X(pio_play) X(pio_fifo) X(pio_n) X(pio_r)

#define CS4231_STATE_VERSION 2u

void CS4231::SaveState(std::ostream &stream) {
	const uint32_t version = CS4231_STATE_VERSION;
	stream.write(reinterpret_cast<const char*>(&version), sizeof(version));
#define CS4231_W(f) stream.write(reinterpret_cast<const char*>(&f), sizeof(f));
	CS4231_STATE_FIELDS(CS4231_W)
	CS4231_STATE_FIELDS_V2(CS4231_W)
#undef CS4231_W
}

bool CS4231::LoadState(std::istream &stream) {
	size_t size = 0, size2 = 0;
#define CS4231_SZ(f) size += sizeof(f);
	CS4231_STATE_FIELDS(CS4231_SZ)
#undef CS4231_SZ
#define CS4231_SZ2(f) size2 += sizeof(f);
	CS4231_STATE_FIELDS_V2(CS4231_SZ2)
#undef CS4231_SZ2
	uint32_t version = 0;
	stream.read(reinterpret_cast<char*>(&version), sizeof(version));
	if (!stream || version < 1u || version > CS4231_STATE_VERSION) return false;
	if (version >= 2u) size += size2;
	std::vector<char> buf(size);
	stream.read(buf.data(), (std::streamsize)size);
	if (!stream) return false;
	size_t o = 0;
#define CS4231_R(f) memcpy(&f, buf.data() + o, sizeof(f)); o += sizeof(f);
	CS4231_STATE_FIELDS(CS4231_R)
	if (version >= 2u) {
		CS4231_STATE_FIELDS_V2(CS4231_R)
	} else {
		pio_play = false;
		pio_n = pio_r = 0;
	}
#undef CS4231_R
	for (unsigned t = 0; t < CS4231_LOOP_TAPS; t++) LoopResync(t);
	UpdateMixerShim(0xff);
	return true;
}

/* The events a running codec has, from its restored state: calibration, the timer, capture */
void CS4231::RestoreEvents() {
	if (pic_slot < 0) return;
	PIC_RemoveSpecificEvents(CS4231_CalibrateEnd, (Bitu)pic_slot);
	PIC_RemoveSpecificEvents(CS4231_TimerTick, (Bitu)pic_slot);
	PIC_RemoveSpecificEvents(CS4231_CaptureTick, (Bitu)pic_slot);
	if (init) PIC_AddEvent(CS4231_CalibrateEnd, 0.0, (Bitu)pic_slot);
	if (regs[CS4231_FEATURE1] & CS4231_TE) ArmTimer();
	if (cap_active) PIC_AddEvent(CS4231_CaptureTick, CS4231_CAPTURE_INTERVAL, (Bitu)pic_slot);
}

CS4231::~CS4231() {
	if (pic_slot >= 0) {
		PIC_RemoveSpecificEvents(CS4231_CalibrateEnd, (Bitu)pic_slot);
		PIC_RemoveSpecificEvents(CS4231_TimerTick, (Bitu)pic_slot);
		PIC_RemoveSpecificEvents(CS4231_CaptureTick, (Bitu)pic_slot);
		cs4231_slots[pic_slot] = NULL;
		pic_slot = -1;
	}
}

void CS4231::SetIRQ(uint8_t newirq) {
	irq = newirq;
}

void CS4231::SetPlaybackDMA(uint8_t ch) {
	dma = ch;
}

void CS4231::SetCaptureDMA(uint8_t ch) {
	cap_dma = ch;
	cap_ff = 0;
}

void CS4231::SetRecordingSource(CS4231RecSource src) {
	rec_source = src;
}

/* Loopback: whoever produces the audio on an input (the GF1 on AUX1 of a GUS MAX) or the codec's own
 * DAC hands its samples here at its own rate; capture reads them back at the codec rate. The read
 * side runs about 10 ms behind the write side to absorb the different block timing. */
void CS4231::LoopbackInput(CS4231LoopTap tap, const int16_t *stereo, Bitu frames, Bitu rate) {
	if ((unsigned)tap >= CS4231_LOOP_TAPS || rate == 0) return;
	LoopRing &lr = loop[tap];
	if (lr.rate != (double)rate) {
		lr.rate = (double)rate;
		LoopResync(tap);
	}
	for (Bitu i = 0; i < frames; i++) {
		const unsigned p = (unsigned)(lr.w & CS4231_LOOP_MASK);
		lr.buf[p * 2] = stereo[i * 2];
		lr.buf[p * 2 + 1] = stereo[i * 2 + 1];
		lr.w++;
	}
	/* the reader fell too far behind (capture off, or the reader starved): skip ahead */
	if ((double)lr.w - lr.r > (double)(CS4231_LOOP_FRAMES / 2))
		LoopResync(tap);
}

void CS4231::LoopResync(unsigned tap) {
	LoopRing &lr = loop[tap];
	lr.r = (double)lr.w - lr.rate * 0.010;
	if (lr.r < 0) lr.r = 0;
}

void CS4231::LoopRead(unsigned tap, int &l, int &r) {
	LoopRing &lr = loop[tap];
	l = r = 0;
	if (lr.rate <= 0) return;
	/* underrun: nothing new from the producer (it stopped); hold the position, record silence */
	if (lr.r + 1.0 >= (double)lr.w) return;
	const uint32_t i0 = (uint32_t)lr.r;
	const double f = lr.r - (double)i0;
	const unsigned p0 = (unsigned)(i0 & CS4231_LOOP_MASK), p1 = (unsigned)((i0 + 1u) & CS4231_LOOP_MASK);
	l = (int)((double)lr.buf[p0 * 2] * (1.0 - f) + (double)lr.buf[p1 * 2] * f);
	r = (int)((double)lr.buf[p0 * 2 + 1] * (1.0 - f) + (double)lr.buf[p1 * 2 + 1] * f);
	lr.r += lr.rate / (double)freq;
}

void CS4231::UpdateFreq() {
	double f = (regs[CS4231_PLAYFMT] & CS4231_CSL) ? 16934400.0 : 24576000.0;
	switch ((regs[CS4231_PLAYFMT] & CS4231_CFS) >> 1) {
		case 0: // CFS 000: CSL=0 → 8 kHz, CSL=1 → 5.5125 kHz
			f /= 3072.0; break;
		case 1: // CFS 001: CSL=0 → 16 kHz, CSL=1 → 11.025 kHz
			f /= 1536.0; break;
		case 2: // CFS 010: CSL=0 → 27.428 kHz, CSL=1 → 18.9 kHz
			f /= 896.0; break;
		case 3: // CFS 011: CSL=0 → 32 kHz, CSL=1 → 22.05 kHz
			f /= 768.0; break;
		case 4: // CFS 100: CSL=0 → 54.857 kHz, CSL=1 → 37.8 kHz
			f /= 448.0; break;
		case 5: // CFS 101: CSL=0 → 64 kHz, CSL=1 → 44.1 kHz
			f /= 384.0; break;
		case 6: // CFS 110: CSL=0 → 48 kHz, CSL=1 → 33.075 kHz
			f /= 512.0; break;
		case 7: // CFS 111: CSL=0 → 9.6 kHz, CSL=1 → 6.615 kHz
			f /= 2560.0; break;
		default: break;
	}
	/* InterWave mode 3 variable frequency playback (CFIG3I[2], I17 bit 2): the rate is the crystal
	 * selected by CPDFI[0] / (16 * (48 + CPVFI)), CPVFI being I29 (Programmer's Guide table 6-5). The
	 * playback and record rates are the same field in this emulation, so this sets both. */
	if (iw && (regs[CS4231_MISCINFO] & 0x60) == 0x60 && (regs[CS4231_FEATURE2] & 0x04)) {
		f = (regs[CS4231_PLAYFMT] & CS4231_CSL) ? 16934400.0 : 24576000.0;
		f /= 16.0 * (48.0 + (double)regs[CS4231_PLAYFREQ]);
	}
	freq = (int)f;
	if (freq < 1) freq = 1;
}

void CS4231::Reset() {
	cs4231_init_vols();
	memset(regs, 0, sizeof(regs));
	status = CS4231_CUL | CS4231_CLR | CS4231_PULR | CS4231_PLR;
	index = 0;
	trd = 0;
	mce = CS4231_MCE;
	enable = false;
	pio_play = false;
	pio_n = pio_r = 0;
	count = 0;
	out_l = 0;
	out_r = 0;
	irq = 7;
	dma = 3;
	dma_ff = 0;
	cap_dma = 3;
	cap_ff = 0;
	cap_lo = 0;
	cap_active = false;
	cap_count = 0;
	cap_frac = 0;
	dma_data = 0;
	regs[CS4231_AUX1L] = regs[CS4231_AUX1R] = CS4231_MUTE | 0x08; /* muted, 0 dB */
	regs[CS4231_AUX2L] = regs[CS4231_AUX2R] = CS4231_MUTE | 0x08;
	regs[CS4231_LOUTPUT] = regs[CS4231_ROUTPUT] = CS4231_MUTE;
	regs[CS4231_INTERFACE] = CS4231_CAL0;
	regs[CS4231_MISCINFO] = CS4231_RES | 0x0a;
	regs[CS4231_LLINEIN] = regs[CS4231_RLINEIN] = CS4231_MUTE | 0x08;
	regs[CS4231_RESERVED1] = CS4231_MUTE;
	regs[CS4231_VERSION] = 0x80;
	regs[CS4231_MONOCTRL] = CS4231_MIM;
	regs[CS4231_PLAYFREQ] = iw ? 0x00 : CS4231_MUTE; /* InterWave CPVFI defaults to 00h */
	fmt_mask = CS4231_MODE1_FMT;
	wave_vol_mask = CS4231_VOL;
	init = false;
	aci_count = 0;
	adpcm_predictor[0] = adpcm_predictor[1] = 0;
	adpcm_step_index[0] = adpcm_step_index[1] = 0;
	adpcm_data = 0;
	adpcm_pos = 0;
	if (pic_slot < 0) {
		unsigned i;
		for (i = 0; i < 4; i++) {
			if (!cs4231_slots[i]) {
				cs4231_slots[i] = this;
				pic_slot = (int)i;
				break;
			}
		}
	}
	if (pic_slot >= 0) {
		PIC_RemoveSpecificEvents(CS4231_CalibrateEnd, (Bitu)pic_slot);
		PIC_RemoveSpecificEvents(CS4231_TimerTick, (Bitu)pic_slot);
		PIC_RemoveSpecificEvents(CS4231_CaptureTick, (Bitu)pic_slot);
	}
	UpdateFreq();
	/* Clear DRQ, or else Windows 95 will give up on the WSS hardware after playing one sound */
	DmaChannel *ch = GetDMAChannel(dma);
	if (ch) ch->Clear_Request();
}

void CS4231::StartCalibrate() {
	init = true;
	aci_count = 16;
	regs[CS4231_TESTINIT] |= CS4231_ACI;
	if (pic_slot >= 0) {
		PIC_RemoveSpecificEvents(CS4231_CalibrateEnd, (Bitu)pic_slot);
		PIC_AddEvent(CS4231_CalibrateEnd, 0.0, (Bitu)pic_slot);
	}
}

void CS4231::EndCalibrate() {
	init = false;
}

void CS4231::ArmTimer() {
	unsigned t = ((unsigned)regs[CS4231_TIMERH] << 8) | regs[CS4231_TIMERL];
	if (pic_slot >= 0)
		PIC_RemoveSpecificEvents(CS4231_TimerTick, (Bitu)pic_slot);
	if (t == 0) return;
	if (pic_slot < 0) return;
	double usec = (double)t * ((regs[CS4231_PLAYFMT] & CS4231_CSL) ? 9.92 : 9.969);
	PIC_AddEvent(CS4231_TimerTick, (pic_tickindex_t)(usec / 1000.0), (Bitu)pic_slot);
}

void CS4231::TimerTick() {
	regs[CS4231_IRQSTAT] |= CS4231_TI;
	status |= CS4231_INT;
	if (regs[CS4231_PINCTRL] & CS4231_IEN)
		SetIRQLine(irq, true);
	else
		SetIRQLine(irq, false);
	if (regs[CS4231_FEATURE1] & CS4231_TE)
		ArmTimer();
}

void CS4231::LogPlay(int freq, uint8_t i8) {
	const char *ch = (i8 & CS4231_STEREO) ? "stereo" : "mono";
	const char *bits = "8bit";
	const char *enc = "PCM";
	switch (i8 & CS4231_FMT) {
		case CS4231_FMT_ULAW:
			enc = "uLaw";
			break;
		case CS4231_FMT_S16LE:
			bits = "16bit";
			break;
		case CS4231_FMT_ALAW:
			enc = "A-law";
			break;
		case CS4231_FMT_ADPCM:
			bits = "16bit";
			enc = "ADPCM";
			break;
		case CS4231_FMT_S16BE:
			bits = "16bit BE";
			break;
		default:
			break;
	}
	if (freq % 1000 == 0)
		LOG(LOG_MISC,LOG_NORMAL)("CS4231: playing %d kHz %s %s %s", freq / 1000, bits, ch, enc);
	else
		LOG(LOG_MISC,LOG_NORMAL)("CS4231: playing %g kHz %s %s %s", freq / 1000.0, bits, ch, enc);
}

unsigned CS4231::BytesPerPeriod() const {
	switch (regs[CS4231_PLAYFMT] & fmt_mask) {
		case CS4231_FMT_U8_STEREO:
		case CS4231_FMT_ULAW_STEREO:
		case CS4231_FMT_S16LE:
		case CS4231_FMT_ALAW_STEREO:
		case CS4231_FMT_S16BE:
			return 2;
		case CS4231_FMT_S16LE_STEREO:
		case CS4231_FMT_S16BE_STEREO:
			return 4;
		default:
			return 1;
	}
}

int16_t CS4231::ProcessMulaw(uint8_t byte) {
	byte = (uint8_t)~byte;
	int temp = (((byte & 0x0f) << 3) + 0x84);
	temp <<= ((byte & 0x70) >> 4);
	temp = (byte & 0x80) ? (0x84 - temp) : (temp - 0x84);
	if (temp > 32767)
		return 32767;
	else if (temp < -32768)
		return -32768;
	return (int16_t)temp;
}

int16_t CS4231::ProcessAlaw(uint8_t byte) {
	byte ^= 0x55;
	int dec = ((byte & 0x0f) << 4);
	const int seg = (int)((byte & 0x70) >> 4);
	switch (seg) {
		default:
			dec |= 0x108;
			dec <<= seg - 1;
			break;
		case 0:
			dec |= 0x8;
			break;
		case 1:
			dec |= 0x108;
			break;
	}
	return (int16_t)((byte & 0x80) ? dec : -dec);
}

int16_t CS4231::ProcessAdpcm(int channel) {
	int temp;
	if (adpcm_pos & 1) {
		temp = adpcm_data >> 4;
	} else {
		uint8_t b;
		if (!ReadDmaByte(b))
			return (int16_t)adpcm_predictor[channel];
		adpcm_data = b;
		temp = b & 0x0f;
	}
	adpcm_pos++;

	int step = adpcm_step_table[adpcm_step_index[channel]];
	int step_index = adpcm_step_index[channel] + adpcm_index_table[temp];
	if (step_index < 0)
		step_index = 0;
	else if (step_index > 88)
		step_index = 88;

	int diff = ((2 * (temp & 7) + 1) * step) >> 3;
	int predictor = adpcm_predictor[channel] + ((temp & 8) ? -diff : diff);
	if (predictor < -32768)
		predictor = -32768;
	else if (predictor > 32767)
		predictor = 32767;
	adpcm_predictor[channel] = predictor;
	adpcm_step_index[channel] = (int16_t)step_index;

	return (int16_t)predictor;
}

void CS4231::RaiseIRQ() {
	if (!(status & CS4231_INT)) {
		status |= CS4231_INT;
		regs[CS4231_IRQSTAT] |= CS4231_PI;
	}
	if (regs[CS4231_PINCTRL] & CS4231_IEN)
		SetIRQLine(irq, true);
	else
		SetIRQLine(irq, false);
}

void CS4231::LowerIRQ() {
	SetIRQLine(irq, false);
}

unsigned CS4231::DmaBytesLeft() const {
	DmaChannel *ch = GetDMAChannel(dma);
	if (!ch || ch->masked) return 0;
	unsigned n = (unsigned)ch->currcnt + 1u;
	if (dma >= 4) n *= 2;
	if (dma_ff) n += 1;
	return n;
}

void CS4231::AlignDmaFrame(unsigned need) {
	if (need <= 1 || pio_play) return;
	unsigned left = DmaBytesLeft();
	while (left > 0 && left < need) {
		uint8_t d;
		if (!ReadDmaByte(d)) break;
		left = DmaBytesLeft();
	}
}

/* the playback FIFO holds 16 samples of the current format */
unsigned CS4231::PioCapacity() const {
	unsigned n = 16u * BytesPerPeriod();
	return n > sizeof(pio_fifo) ? (unsigned)sizeof(pio_fifo) : n;
}

/* status bit 1 (PRDY): the playback data port takes a byte */
void CS4231::UpdatePrdy() {
	if (pio_play && pio_n < PioCapacity())
		status |= CS4231_PRDY;
	else
		status &= (uint8_t)~CS4231_PRDY;
}

void CS4231::PioWrite(uint8_t b) {
	if (!pio_play) return;
	if (pio_n >= PioCapacity()) {
		regs[CS4231_IRQSTAT] |= 0x02;	/* playback FIFO overrun */
		status |= CS4231_SER;
		return;
	}
	pio_fifo[(pio_r + pio_n) % sizeof(pio_fifo)] = b;
	pio_n++;
	UpdatePrdy();
}

bool CS4231::PioRead(uint8_t &b) {
	if (pio_n == 0) {
		regs[CS4231_IRQSTAT] |= 0x01;	/* playback FIFO underrun */
		status |= CS4231_SER;
		return false;
	}
	b = pio_fifo[pio_r];
	pio_r = (uint8_t)((pio_r + 1u) % sizeof(pio_fifo));
	pio_n--;
	UpdatePrdy();
	return true;
}

/* A masked channel gets no DACK: the codec just underruns until the channel is unmasked (an 8237 masks a
 * single-cycle channel itself at terminal count), so don't call Read, which warns about masked reads. */
bool CS4231::ReadDmaByte(uint8_t &b) {
	if (pio_play) return PioRead(b);
	DmaChannel *ch = GetDMAChannel(dma);
	if (!ch) return false;
	if (dma >= 4) {
		if (dma_ff) {
			b = (uint8_t)((dma_data >> 8) & 0xff);
		} else {
			uint8_t word[2];
			if (ch->masked || ch->Read(1, word) == 0) return false;
			dma_data = (uint32_t)word[0] | ((uint32_t)word[1] << 8);
			b = (uint8_t)(dma_data & 0xff);
		}
		dma_ff = (uint8_t)(dma_ff ^ 1);
	} else {
		if (ch->masked || ch->Read(1, &b) == 0) return false;
	}
	return true;
}

/* Capture: the ADC records the input selected by I0/I1 at the I8 rate (the CS4231 has one sample rate for
 * playback and capture) in the I28 format (mode 2) or the I8 format (mode 1) and sends it to the capture DMA
 * channel. The capture count is I30/I31 in mode 2 and the playback base count I14/I15 in mode 1; when it runs
 * out, CI is set in I24 and the interrupt is raised. With SDC set both directions share the playback DMA
 * channel and playback wins. PIO capture (CPIO) is not emulated. */
void CS4231::UpdateCapture() {
	const bool want = (regs[CS4231_INTERFACE] & (CS4231_CEN | CS4231_CPIO)) == CS4231_CEN;
	if (want && !cap_active) {
		cap_active = true;
		cap_frac = 0;
		cap_ff = 0;
		for (unsigned t = 0; t < CS4231_LOOP_TAPS; t++) LoopResync(t);
		if (regs[CS4231_MISCINFO] & CS4231_MODE2)
			cap_count = regs[CS4231_RECCNTL] | (regs[CS4231_RECCNTM] << 8);
		else
			cap_count = regs[CS4231_PLAYCNTL] | (regs[CS4231_PLAYCNTM] << 8);
		if (pic_slot >= 0) {
			PIC_RemoveSpecificEvents(CS4231_CaptureTick, (Bitu)pic_slot);
			PIC_AddEvent(CS4231_CaptureTick, CS4231_CAPTURE_INTERVAL, (Bitu)pic_slot);
		}
		LOG(LOG_MISC,LOG_NORMAL)("CS4231: capture at %d Hz, format %02Xh, DMA %u",freq,
			(unsigned)(((regs[CS4231_MISCINFO] & CS4231_MODE2) ? regs[CS4231_RECFMT] : regs[CS4231_PLAYFMT]) & fmt_mask),
			(unsigned)((regs[CS4231_INTERFACE] & CS4231_SDC) ? dma : cap_dma));
	}
	else if (!want && cap_active) {
		cap_active = false;
		if (pic_slot >= 0)
			PIC_RemoveSpecificEvents(CS4231_CaptureTick, (Bitu)pic_slot);
		DmaChannel *ch = GetDMAChannel((regs[CS4231_INTERFACE] & CS4231_SDC) ? dma : cap_dma);
		if (ch) ch->Clear_Request();
	}
}

bool CS4231::WriteDmaByte(uint8_t b) {
	const uint8_t ch_no = (regs[CS4231_INTERFACE] & CS4231_SDC) ? dma : cap_dma;
	DmaChannel *ch = GetDMAChannel(ch_no);
	if (!ch || ch->masked) return false;
	if (ch_no >= 4) {
		if (!cap_ff) {
			cap_lo = b;
			cap_ff = 1;
			return true;
		}
		uint8_t word[2] = { cap_lo, b };
		if (ch->Write(1, word) == 0) return false;
		cap_ff = 0;
		return true;
	}
	return ch->Write(1, &b) != 0;
}

uint8_t CS4231::EncodeMulaw(int16_t s) {
	int v = s;
	const uint8_t sign = (v < 0) ? 0x80 : 0x00;
	if (v < 0) v = -v;
	if (v > 32635) v = 32635;
	v += 0x84;
	int exp = 7;
	for (int mask = 0x4000; !(v & mask) && exp > 0; exp--, mask >>= 1);
	const int mant = (v >> (exp + 3)) & 0x0f;
	return (uint8_t)~(sign | (exp << 4) | mant);
}

uint8_t CS4231::EncodeAlaw(int16_t s) {
	static const int seg_end[8] = { 0x1F, 0x3F, 0x7F, 0xFF, 0x1FF, 0x3FF, 0x7FF, 0xFFF };
	int v = s >> 3;
	uint8_t mask;
	if (v >= 0) mask = 0xD5;
	else { mask = 0x55; v = -v - 1; }
	int seg = 0;
	while (seg < 8 && v > seg_end[seg]) seg++;
	if (seg >= 8) return (uint8_t)(0x7F ^ mask);
	int a = seg << 4;
	a |= (seg < 2) ? ((v >> 1) & 0x0f) : ((v >> seg) & 0x0f);
	return (uint8_t)(a ^ mask);
}

/* One input frame for the ADC, per I0/I1: line in and microphone carry the recording source, AUX1 is
 * what the AUX1 producer (the GF1 on a GUS MAX) sends, and the post-mix source is the output mixer: the
 * DAC after I6/I7, AUX1/AUX2 after I2-I5 and line in after I18/I19 (the volumes playback uses; the mono
 * input is not emulated). Then the I0/I1 gain (+1.5 dB steps) and the +20 dB microphone boost. */
void CS4231::CaptureInput(int &l, int &r) {
	int v[2] = { 0, 0 };
	if (rec_source == CS4231_REC_1KHZ_TONE) {
		v[0] = v[1] = (int)floor(sin(cap_tone_angle * 2.0 * M_PI * 1000.0 / (double)freq) * 8192.0 + 0.5);
		cap_tone_angle += 1.0;
		if (cap_tone_angle >= (double)freq) cap_tone_angle -= (double)freq;
	}
	else if (rec_source == CS4231_REC_HISS) {
		for (int c = 0; c < 2; c++) {
			cap_hiss_rand = cap_hiss_rand * 1103515245u + 12345u;
			v[c] = (int)((cap_hiss_rand >> 16) & 0x3ff) - 0x200;
		}
	}
	else if (rec_source == CS4231_REC_MICROPHONE) {
		int16_t m[2] = { 0, 0 };
		static MicClient clients[4];
		MIC_GenerateInput(clients[pic_slot & 3], (uint8_t*)m, sizeof(m), freq, true, true);
		v[0] = m[0]; v[1] = m[1];
	}
	int dac[2], aux1[2], aux2[2];
	LoopRead(CS4231_LOOP_DAC, dac[0], dac[1]);
	LoopRead(CS4231_LOOP_AUX1, aux1[0], aux1[1]);
	LoopRead(CS4231_LOOP_AUX2, aux2[0], aux2[1]);
	for (int c = 0; c < 2; c++) {
		const uint8_t in = regs[CS4231_LINPUT + c];
		const unsigned src = (in >> 6) & 3; /* 0 line, 1 AUX1, 2 microphone, 3 post-mix DAC */
		if (src == 1) v[c] = aux1[c];
		else if (src == 3) {
			double m = 0;
			const uint8_t o = regs[CS4231_LOUTPUT + c];
			if (enable && !(o & CS4231_MUTE))
				m += (double)dac[c] * (double)cs4231_vols_7bits[o & wave_vol_mask] / 65536.0;
			m += (double)aux1[c] * AuxVol(regs[CS4231_AUX1L + c]);
			m += (double)aux2[c] * AuxVol(regs[CS4231_AUX2L + c]);
			m += (double)v[c] * AuxVol(regs[CS4231_LLINEIN + c]); /* line mix: same gain/mute layout as AUX */
			v[c] = (int)m;
		}
		double g = 1.5 * (double)(in & CS4231_GAIN);
		if (src == 2 && (in & CS4231_MGE)) g += 20.0;
		double x = (double)v[c] * pow(10.0, g / 20.0);
		if (x > 32767.0) x = 32767.0;
		else if (x < -32768.0) x = -32768.0;
		v[c] = (int)x;
	}
	l = v[0]; r = v[1];
}

void CS4231::CaptureTick() {
	if (!cap_active) return;
	if (pic_slot >= 0)
		PIC_AddEvent(CS4231_CaptureTick, CS4231_CAPTURE_INTERVAL, (Bitu)pic_slot);

	/* single DMA channel mode: playback has it */
	if ((regs[CS4231_INTERFACE] & CS4231_SDC) && enable) return;

	cap_frac += (double)freq * CS4231_CAPTURE_INTERVAL / 1000.0;
	unsigned frames = (unsigned)cap_frac;
	cap_frac -= frames;
	if (frames > 1024) frames = 1024;

	const uint8_t fmt = (uint8_t)(((regs[CS4231_MISCINFO] & CS4231_MODE2) ? regs[CS4231_RECFMT] : regs[CS4231_PLAYFMT]) & fmt_mask);
	const bool stereo = (fmt & CS4231_STEREO) != 0;

	while (frames-- > 0) {
		int l, r;
		CaptureInput(l, r);
		if (!stereo) l = (l + r) / 2; /* mono: both inputs mixed */
		uint8_t b[4];
		unsigned n = 0;
		const int ch_samples[2] = { l, r };
		for (unsigned c = 0; c < (stereo ? 2u : 1u); c++) {
			const int16_t s = (int16_t)ch_samples[c];
			switch (fmt & CS4231_FMT) {
				case CS4231_FMT_U8:     b[n++] = (uint8_t)((s >> 8) + 0x80); break;
				case CS4231_FMT_ULAW:   b[n++] = EncodeMulaw(s); break;
				case CS4231_FMT_ALAW:   b[n++] = EncodeAlaw(s); break;
				case CS4231_FMT_S16LE:  b[n++] = (uint8_t)(s & 0xff); b[n++] = (uint8_t)((s >> 8) & 0xff); break;
				case CS4231_FMT_S16BE:  b[n++] = (uint8_t)((s >> 8) & 0xff); b[n++] = (uint8_t)(s & 0xff); break;
				default:                b[n++] = 0; break; /* ADPCM capture not emulated: records zero nibbles */
			}
		}
		bool ok = true;
		for (unsigned i = 0; i < n && ok; i++) ok = WriteDmaByte(b[i]);
		if (!ok) break; /* DMA masked or done: the rest of this period overruns */

		if (--cap_count < 0) {
			if (regs[CS4231_MISCINFO] & CS4231_MODE2)
				cap_count = regs[CS4231_RECCNTL] | (regs[CS4231_RECCNTM] << 8);
			else
				cap_count = regs[CS4231_PLAYCNTL] | (regs[CS4231_PLAYCNTM] << 8);
			regs[CS4231_IRQSTAT] |= CS4231_CI;
			status |= CS4231_INT;
			if (regs[CS4231_PINCTRL] & CS4231_IEN)
				SetIRQLine(irq, true);
		}
	}
}

uint8_t CS4231::ReadPort(uint8_t offset) {
	uint8_t ret = 0xff;
	switch (offset & 3) {
		case 0: // index port: which indirect register the data port uses; bit 7 set means still calibrating
			if (init)
				ret = CS4231_INIT;
			else
				ret = (uint8_t)(index | trd | mce);
			break;
		case 1: // data port: the indirect register currently selected by the index port
			if (index == CS4231_TESTINIT) {
				ret = (uint8_t)(regs[CS4231_TESTINIT] & ~CS4231_ACI);
				if (aci_count > 0) {
					aci_count--;
					ret |= CS4231_ACI;
				}
				regs[CS4231_TESTINIT] = ret;
			} else {
				ret = regs[index];
			}
			break;
		case 2: // status port: bit 0 is the pending interrupt. Reading it clears the FIFO error bits (I24 3-0).
			ret = status;
			regs[CS4231_IRQSTAT] &= (uint8_t)~0x0fu;
			status &= (uint8_t)~CS4231_SER;
			break;
		case 3: // record data port: programmed-I/O capture is not implemented, so this reads as 0x80
			ret = 0x80;
			break;
	}
	return ret;
}

void CS4231::WritePort(uint8_t offset, uint8_t val) {
	if (init && ((offset & 3) < 2))
		return;
	switch (offset & 3) {
		case 0: { // index port: pick the indirect register; clearing bit 6 starts autocalibrate
			uint8_t new_mce = val & CS4231_MCE;
			if (mce && !new_mce && (regs[CS4231_INTERFACE] & (CS4231_CAL0 | CS4231_CAL1)))
				StartCalibrate();
			if (regs[CS4231_MISCINFO] & CS4231_MODE2)
				index = val & CS4231_IA;
			else
				index = val & CS4231_IA_MODE1;
			trd = val & CS4231_TRD;
			mce = new_mce;
			break;
		}
		case 1: // data port: write the indirect register currently selected by the index port
			switch (index) {
				case CS4231_PLAYFMT:
					regs[CS4231_PLAYFMT] = val;
					UpdateFreq();
					LogPlay(freq, (uint8_t)(val & fmt_mask));
					break;
				case CS4231_INTERFACE:
					if (!enable && (val & (CS4231_PEN | CS4231_PPIO)) == CS4231_PEN) {
						adpcm_pos = 0;
						adpcm_predictor[0] = adpcm_predictor[1] = 0;
						adpcm_step_index[0] = adpcm_step_index[1] = 0;
						dma_ff = 0;
					}
					enable = ((val & (CS4231_PEN | CS4231_PPIO)) == CS4231_PEN);
					{
						const bool pio = ((val & (CS4231_PEN | CS4231_PPIO)) == (CS4231_PEN | CS4231_PPIO));
						if (pio != pio_play) pio_n = pio_r = 0;
						pio_play = pio;
						UpdatePrdy();
					}
					if (!enable) {
						out_l = 0;
						out_r = 0;
						/* Clear DRQ, or else Windows 95 will give up on the WSS hardware after playing one sound */
						DmaChannel *ch = GetDMAChannel(dma);
						if (ch) ch->Clear_Request();
					}
					regs[CS4231_INTERFACE] = val;
					UpdateCapture();
					break;
				case CS4231_PINCTRL:
					regs[CS4231_PINCTRL] = val;
					if ((status & CS4231_INT) && (val & CS4231_IEN))
						SetIRQLine(irq, true);
					else
						SetIRQLine(irq, false);
					break;
				case CS4231_TESTINIT:
				case CS4231_RESERVED2:
				case CS4231_VERSION:
					break;
				case CS4231_MISCINFO:
					/* InterWave CMODEI: "To enter mode 3, write 6Ch to this port; bit 5 is forced Low for writes of
					 * any other value." Bit 5 is CS4231 C8CME, which the InterWave does not have. */
					if (iw)
						regs[CS4231_MISCINFO] = (uint8_t)(CS4231_RES | (val & CS4231_MODE2) | (val == 0x6C ? 0x20 : 0x00) | (regs[CS4231_MISCINFO] & CS4231_ID));
					else
						regs[CS4231_MISCINFO] = (uint8_t)(CS4231_RES | (val & (CS4231_MODE2 | CS4231_C8CME)) | (regs[CS4231_MISCINFO] & CS4231_ID));
					if (val & CS4231_MODE2)
						fmt_mask = CS4231_MODE2_FMT;
					else
						fmt_mask = CS4231_MODE1_FMT;
					break;
				case CS4231_PLAYCNTM:
					regs[CS4231_PLAYCNTM] = val;
					count = regs[CS4231_PLAYCNTL] | (val << 8);
					break;
				case CS4231_FEATURE1:
					regs[CS4231_FEATURE1] = val;
					if (val & CS4231_TE)
						ArmTimer();
					else if (pic_slot >= 0)
						PIC_RemoveSpecificEvents(CS4231_TimerTick, (Bitu)pic_slot);
					break;
				case CS4231_FEATURE2:
					if (val & CS4231_APAR)
						adpcm_predictor[0] = adpcm_predictor[1] = 0;
					regs[CS4231_FEATURE2] = val;
					if (iw) UpdateFreq(); /* CFIG3I[2] variable frequency playback */
					break;
				case CS4231_PLAYFREQ:
					regs[CS4231_PLAYFREQ] = val;
					if (iw) UpdateFreq(); /* InterWave CPVFI; MCE is not needed to change it */
					break;
				case CS4231_TIMERL:
					regs[CS4231_TIMERL] = val;
					if (regs[CS4231_FEATURE1] & CS4231_TE)
						ArmTimer();
					break;
				case CS4231_TIMERH:
					regs[CS4231_TIMERH] = val;
					if (regs[CS4231_FEATURE1] & CS4231_TE)
						ArmTimer();
					break;
				case CS4231_IRQSTAT:
					val = (uint8_t)(regs[CS4231_IRQSTAT] & ((val & CS4231_IRQ) | 0x0f));
					regs[CS4231_IRQSTAT] = val;
					if (!(val & CS4231_IRQ)) {
						status &= ~CS4231_INT;
						LowerIRQ();
					}
					break;
				default: // leftover mixer/volume/count registers stored as-is
					regs[index] = val;
					break;
			}
			if (index == CS4231_AUX1L || index == CS4231_AUX1R ||
			    index == CS4231_AUX2L || index == CS4231_AUX2R ||
			    index == CS4231_LOUTPUT || index == CS4231_ROUTPUT)
				UpdateMixerShim(index);
			break;
		case 2: // writing status acknowledges the interrupt
			status &= ~CS4231_INT;
			regs[CS4231_IRQSTAT] &= 0x0f;
			LowerIRQ();
			break;
		default: // playback data port: programmed-I/O playback
			PioWrite(val);
			break;
	}
}

void CS4231::Generate(int16_t *stereo, Bitu frames) {
	Bitu i;
	for (i = 0; i < frames; i++) {
		if (!enable && !pio_play) {
			stereo[i * 2] = 0;
			stereo[i * 2 + 1] = 0;
			continue;
		}
		AlignDmaFrame(BytesPerPeriod());
		int pos0 = adpcm_pos;
		bool dma_tick = false;

		switch (regs[CS4231_PLAYFMT] & fmt_mask) {
			case CS4231_FMT_U8: {
				uint8_t b;
				if (ReadDmaByte(b)) {
					out_l = out_r = (int16_t)(((int)b - 0x80) << 8);
					dma_tick = true;
				}
				break;
			}
			case CS4231_FMT_U8_STEREO: {
				uint8_t bl, br;
				if (ReadDmaByte(bl) && ReadDmaByte(br)) {
					out_l = (int16_t)(((int)bl - 0x80) << 8);
					out_r = (int16_t)(((int)br - 0x80) << 8);
					dma_tick = true;
				}
				break;
			}
			case CS4231_FMT_S16LE: {
				uint8_t lo, hi;
				if (ReadDmaByte(lo) && ReadDmaByte(hi)) {
					out_l = out_r = (int16_t)((hi << 8) | lo);
					dma_tick = true;
				}
				break;
			}
			case CS4231_FMT_S16LE_STEREO: {
				uint8_t b0, b1, b2, b3;
				if (ReadDmaByte(b0) && ReadDmaByte(b1) && ReadDmaByte(b2) && ReadDmaByte(b3)) {
					out_l = (int16_t)((b1 << 8) | b0);
					out_r = (int16_t)((b3 << 8) | b2);
					dma_tick = true;
				}
				break;
			}
			case CS4231_FMT_ULAW: {
				uint8_t b;
				if (ReadDmaByte(b)) {
					out_l = out_r = ProcessMulaw(b);
					dma_tick = true;
				}
				break;
			}
			case CS4231_FMT_ULAW_STEREO: {
				uint8_t bl, br;
				if (ReadDmaByte(bl) && ReadDmaByte(br)) {
					out_l = ProcessMulaw(bl);
					out_r = ProcessMulaw(br);
					dma_tick = true;
				}
				break;
			}
			case CS4231_FMT_ALAW: {
				uint8_t b;
				if (ReadDmaByte(b)) {
					out_l = out_r = ProcessAlaw(b);
					dma_tick = true;
				}
				break;
			}
			case CS4231_FMT_ALAW_STEREO: {
				uint8_t bl, br;
				if (ReadDmaByte(bl) && ReadDmaByte(br)) {
					out_l = ProcessAlaw(bl);
					out_r = ProcessAlaw(br);
					dma_tick = true;
				}
				break;
			}
			case CS4231_FMT_ADPCM:
				out_l = out_r = ProcessAdpcm(0);
				break;
			case CS4231_FMT_ADPCM_STEREO:
				out_l = ProcessAdpcm(0);
				out_r = ProcessAdpcm(1);
				break;
			case CS4231_FMT_S16BE: {
				uint8_t hi, lo;
				if (ReadDmaByte(hi) && ReadDmaByte(lo)) {
					out_l = out_r = (int16_t)((hi << 8) | lo);
					dma_tick = true;
				}
				break;
			}
			case CS4231_FMT_S16BE_STEREO: {
				uint8_t h0, l0, h1, l1;
				if (ReadDmaByte(h0) && ReadDmaByte(l0) && ReadDmaByte(h1) && ReadDmaByte(l1)) {
					out_l = (int16_t)((h0 << 8) | l0);
					out_r = (int16_t)((h1 << 8) | l1);
					dma_tick = true;
				}
				break;
			}
			default:
				break;
		}

		if (count < 0) {
			count = regs[CS4231_PLAYCNTL] | (regs[CS4231_PLAYCNTM] << 8);
			RaiseIRQ();
		}
		if ((regs[CS4231_PLAYFMT] & CS4231_FMT) == CS4231_FMT_ADPCM) {
			if (adpcm_pos != pos0 && !(adpcm_pos & 7))
				count--;
		} else if (dma_tick && !(pio_play && iw && (regs[CS4231_MISCINFO] & 0x60) == 0x60)) {
			/* in InterWave mode 3 the playback counter does not count in I/O mode */
			count--;
		}

		if (mce) {
			stereo[i * 2] = 0;
			stereo[i * 2 + 1] = 0;
		} else {
			stereo[i * 2] = out_l;
			stereo[i * 2 + 1] = out_r;
		}
	}
	LoopbackInput(CS4231_LOOP_DAC, stereo, frames, (Bitu)freq);
}
