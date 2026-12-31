/*
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License along
 *  with this program; if not, write to the Free Software Foundation, Inc.,
 *  51 Franklin Street, Fifth Floor, Boston, MA 02110-1301, USA.
 */

/* Connects the PC-8801 (pc88.cpp) to DOSBox-X. BOOT starts it for PC-88 disks if the machine is a PC-98 with the V20.
 *
 * While it runs, the main loop calls PC88_Run() instead of the x86 core. That runs the PC-88 up to the time of the next event,
 * so its speed does not depend on "cycles". The x86 CPU stands still and gets no interrupts. A reset ends it. */

#include <string.h>
#include <algorithm>
#include <string>
#include <vector>

#include "dosbox.h"
#include "bios_disk.h"
#include "callback.h"
#include "control.h"
#include "cpu.h"
#include "imagedisk_d88.h"
#include "joystick.h"
#include "keyboard.h"
#include "logging.h"
#include "mixer.h"
#include "pc88.h"
#include "pic.h"
#include "render.h"
#include "setup.h"
#include "support.h"
#include "vga.h"

void ResolvePath(std::string& in);
void PC98_FM_OPN_Reset(void);
void PC98_FM_OPN_Write(unsigned int reg,unsigned char v);

bool pc88_running = false;		/* the main loop looks at it */

namespace {

/* a drive: what is in the list of disk images now, so that swapping disks works */
class Drive : public PC88Disk {
public:
	unsigned int number = 0;

	imageDisk *image(void) const { return imageDiskList[number]; }
	bool write_protected(void) override { return image()->Is_Write_Protected(); }
	bool track(unsigned int cylinder,unsigned int head,std::vector<PC88Sector> &sectors) override {
		std::vector<imageDiskTrackSector> l;
		sectors.clear();
		if (!image()->Get_Track(cylinder,head,l)) return false;
		for (const imageDiskTrackSector &i : l) sectors.push_back(convert(i));
		return true;
	}
	bool read(unsigned int cylinder,unsigned int head,unsigned int index,uint8_t *data,unsigned int size) override {
		return image()->Read_Track_Sector(cylinder,head,index,data,size) == Int13Status::NoError;
	}
	bool write(unsigned int cylinder,unsigned int head,unsigned int index,const uint8_t *data,unsigned int size) override {
		return image()->Write_Track_Sector(cylinder,head,index,data,size) == Int13Status::NoError;
	}
private:
	static PC88Sector convert(const imageDiskTrackSector &i) {
		PC88Sector s;
		s.c = i.c; s.h = i.h; s.r = i.r; s.n = i.n;
		s.fm = i.fm;
		s.deleted = i.deleted;
		s.status = i.id_crc_error ? 0xA0 : i.data_crc_error ? 0xB0 : 0;
		s.size = i.no_data ? (uint16_t)0 : (uint16_t)(std::min)(i.data_size,(uint32_t)0x4000);
		return s;
	}
};

PC88 *pc = NULL;
Drive drives[2];
bool requested = false;			/* BOOT found a PC-88 disk */
uint64_t base_clock = 0;		/* of the PC-88 at the time base_time */
double base_time = 0;
uint32_t shown = 0;			/* the frame on the screen */
uint32_t shown_time = 0;		/* its length for RENDER_SetSize() */
double resync = -1;			/* after loading a state: this long since base_time */
uint8_t locks = 0;			/* CAPS 1, kana 2: these keys stay down */
MixerChannel *beeper = NULL;
bool beep_tone = false,beep_level = false;
unsigned int beep_phase = 0;

/* PIC_FullIndex() is this time of the PC-88 until the next call */
void set_time(uint64_t clock,double end) {
	const double left = end - (base_time + (double)(int64_t)(clock - base_clock) * 1000.0 / PC88_CLOCK);
	CPU_Cycles = left > 0 ? (cpu_cycles_count_t)(left * (double)CPU_CycleMax) : 0;
}
double slice_end = 0;

void on_sound(uint64_t when,unsigned int reg,uint8_t v) {
	set_time(when,slice_end);
	PC98_FM_OPN_Write(reg,v);
	CPU_Cycles = 0;
}

void on_beep(uint64_t when,bool tone,bool level) {
	if (beeper == NULL) return;
	set_time(when,slice_end);
	beeper->FillUp();
	CPU_Cycles = 0;
	beep_tone = tone;
	beep_level = level;
	beeper->Enable(true);
}

/* 48 kHz: 20 samples for a period of 2400 Hz */
void beep_mix(Bitu len) {
	static int16_t buffer[1024];
	while (len != 0) {
		const Bitu n = (std::min)(len,(Bitu)1024);
		for (Bitu i=0;i < n;i++) {
			buffer[i] = beep_level || (beep_tone && beep_phase < 10) ? 6000 : 0;
			if (++beep_phase >= 20) beep_phase = 0;
		}
		beeper->AddSamples_m16(n,buffer);
		len -= n;
	}
}

const uint8_t *kanji(unsigned int jis) {
	return &vga.draw.font[(((jis & 0x7F) * 128u) + ((jis >> 8) - 0x20u)) * 32u];
}

/* the key's row and bit in the matrix. 0xFF: none */
uint8_t position(KBD_KEYS k) {
	switch (k) {
		case KBD_kp0: return 0x00; case KBD_kp1: return 0x01; case KBD_kp2: return 0x02; case KBD_kp3: return 0x03;
		case KBD_kp4: return 0x04; case KBD_kp5: return 0x05; case KBD_kp6: return 0x06; case KBD_kp7: return 0x07;
		case KBD_kp8: return 0x10; case KBD_kp9: return 0x11; case KBD_kpmultiply: return 0x12; case KBD_kpplus: return 0x13;
		case KBD_kpequals: return 0x14; case KBD_kpcomma: return 0x15; case KBD_kpperiod: return 0x16; case KBD_enter: case KBD_kpenter: return 0x17;
		case KBD_leftbracket: case KBD_atsign: return 0x20;
		case KBD_a: return 0x21; case KBD_b: return 0x22; case KBD_c: return 0x23; case KBD_d: return 0x24;
		case KBD_e: return 0x25; case KBD_f: return 0x26; case KBD_g: return 0x27; case KBD_h: return 0x30;
		case KBD_i: return 0x31; case KBD_j: return 0x32; case KBD_k: return 0x33; case KBD_l: return 0x34;
		case KBD_m: return 0x35; case KBD_n: return 0x36; case KBD_o: return 0x37; case KBD_p: return 0x40;
		case KBD_q: return 0x41; case KBD_r: return 0x42; case KBD_s: return 0x43; case KBD_t: return 0x44;
		case KBD_u: return 0x45; case KBD_v: return 0x46; case KBD_w: return 0x47; case KBD_x: return 0x50;
		case KBD_y: return 0x51; case KBD_z: return 0x52;
		case KBD_rightbracket: return 0x53;							/* [ */
		case KBD_yen: case KBD_jp_yen: case KBD_grave: return 0x54;				/* yen */
		case KBD_backslash: return 0x55;							/* ] */
		case KBD_equals: case KBD_caret: return 0x56;						/* ^ */
		case KBD_minus: return 0x57;
		case KBD_0: return 0x60; case KBD_1: return 0x61; case KBD_2: return 0x62; case KBD_3: return 0x63;
		case KBD_4: return 0x64; case KBD_5: return 0x65; case KBD_6: return 0x66; case KBD_7: return 0x67;
		case KBD_8: return 0x70; case KBD_9: return 0x71;
		case KBD_quote: case KBD_colon: return 0x72;						/* : */
		case KBD_semicolon: return 0x73; case KBD_comma: return 0x74; case KBD_period: return 0x75; case KBD_slash: return 0x76;
		case KBD_jp_ro: case KBD_jp_backslash: case KBD_underscore: case KBD_extra_lt_gt: return 0x77;	/* _ */
		case KBD_home: return 0x80; case KBD_up: return 0x81; case KBD_right: return 0x82;
		case KBD_leftalt: case KBD_rightalt: return 0x84;					/* GRPH */
		case KBD_scrolllock: case KBD_kana: case KBD_jp_hiragana: return 0x85;			/* kana */
		case KBD_leftshift: case KBD_rightshift: return 0x86;
		case KBD_leftctrl: case KBD_rightctrl: return 0x87;
		case KBD_pause: case KBD_stop: return 0x90;
		case KBD_f1: return 0x91; case KBD_f2: return 0x92; case KBD_f3: return 0x93; case KBD_f4: return 0x94; case KBD_f5: return 0x95;
		case KBD_space: return 0x96; case KBD_esc: return 0x97;
		case KBD_tab: return 0xA0; case KBD_down: return 0xA1; case KBD_left: return 0xA2;
		case KBD_end: case KBD_help: return 0xA3; case KBD_printscreen: case KBD_copy: return 0xA4;
		case KBD_kpminus: return 0xA5; case KBD_kpdivide: return 0xA6; case KBD_capslock: return 0xA7;
		case KBD_pageup: return 0xB0; case KBD_pagedown: return 0xB1;
		/* the keys of later keyboards: they also hold down an older one, see PC88_Key() */
		case KBD_f6: return 0xC0; case KBD_f7: return 0xC1; case KBD_f8: return 0xC2; case KBD_f9: return 0xC3; case KBD_f10: return 0xC4;
		case KBD_backspace: return 0xC5; case KBD_insert: return 0xC6; case KBD_delete: return 0xC7;
		case KBD_jp_henkan: case KBD_xfer: return 0xD0; case KBD_jp_muhenkan: case KBD_nfer: return 0xD1;
		default: return 0xFF;
	}
}

uint8_t joystick(unsigned int which) {
	uint8_t v = 0xFF;
	if (!JOYSTICK_IsEnabled(which)) return v;
	const float x = JOYSTICK_GetMove_X(which),y = JOYSTICK_GetMove_Y(which);
	if (y <= -0.5f) v &= (uint8_t)~0x01;
	if (y >= 0.5f) v &= (uint8_t)~0x02;
	if (x <= -0.5f) v &= (uint8_t)~0x04;
	if (x >= 0.5f) v &= (uint8_t)~0x08;
	if (JOYSTICK_GetButton(which,0)) v &= (uint8_t)~0x10;
	if (JOYSTICK_GetButton(which,1)) v &= (uint8_t)~0x20;
	return v;
}

void show(void) {
	/* also after a save state was loaded, which has the state of the PC-98's screen */
	if (!vga.draw.vga_override || shown_time == 0 || (pc->frame_time > shown_time ? pc->frame_time - shown_time : shown_time - pc->frame_time) > 600) {
		VGA_SetOverride(true);
		shown_time = pc->frame_time;
		RENDER_SetSize(PC88_WIDTH,PC88_HEIGHT,32,(float)PC88_CLOCK / (float)shown_time,4.0 / 3.0);
	}
	if (!RENDER_StartUpdate()) return;
	static uint32_t line[PC88_WIDTH];
	for (unsigned int y=0;y < PC88_HEIGHT;y++) {
		for (unsigned int x=0;x < PC88_WIDTH;x++) {
			const uint32_t c = pc->picture[y][x];
			line[x] = ((c >> 16) & 255u) << GFX_Rshift | ((c >> 8) & 255u) << GFX_Gshift | (c & 255u) << GFX_Bshift;
		}
		RENDER_DrawLine(line);
	}
	RENDER_EndUpdate(false);
}

/* The file with the ROMs, or our own ones if none is set. rom=NULL: only looks whether that works */
bool load_rom(uint8_t *rom) {
	std::string path = static_cast<Section_prop *>(control->GetSection("pc98"))->Get_path("pc-88 rom")->realpath;
	const bool set = !path.empty();

	if (!set) path = "PC88.ROM";	/* in the current directory, as FONT.ROM */
	ResolvePath(path);
	FILE *fp = fopen(path.c_str(),"rb");
	if (fp == NULL) {
		if (set) { LOG_MSG("PC-88: cannot open the ROM file \"%s\"",path.c_str()); return false; }
		if (rom != NULL) {
			LOG_MSG("PC-88: no ROM file, using the built-in ROMs (without BASIC)");
			PC88_BuiltInROM(rom);
		}
		return true;
	}
	std::vector<uint8_t> data(PC88_ROM_SIZE + 1u);
	const size_t got = fread(data.data(),1,data.size(),fp);
	fclose(fp);
	if (got != PC88_ROM_SIZE) {
		LOG_MSG("PC-88: \"%s\" is not a file of 112 KB with all ROMs",path.c_str());
		return false;
	}
	if (rom != NULL) memcpy(rom,data.data(),PC88_ROM_SIZE);
	return true;
}

PC88::Mode chosen_mode(void) {
	const std::string m = static_cast<Section_prop *>(control->GetSection("pc98"))->Get_string("pc-88 mode");
	return m == "v1h" ? PC88::V1H : m == "v1s" ? PC88::V1S : m == "n" ? PC88::N80 : PC88::V2;
}

/* everything but the state of the PC-88 */
void begin(void) {
	if (pc == NULL) pc = new PC88();
	pc->sound = on_sound;
	pc->beep = on_beep;
	pc->kanji = kanji;
	memcpy(pc->font,vga.draw.font,sizeof(pc->font));
	if (beeper == NULL) beeper = MIXER_AddChannel(beep_mix,48000,"PC88BEEP");
	beep_tone = beep_level = false;
	locks = 0;
	shown_time = 0;
	resync = -1;
	base_time = PIC_FullIndex();
	base_clock = pc->now();
	shown = pc->frames;
	pc88_running = true;
}

void stop(void) {
	if (!pc88_running) return;
	pc88_running = false;
	RENDER_EndUpdate(true);
	VGA_SetOverride(false);
	if (beeper != NULL) MIXER_DelChannel(beeper);
	beeper = NULL;
	delete pc;
	pc = NULL;
}

void on_boot(Section *) {
	if (!requested) return;
	requested = false;
	drives[0].number = drives[1].number ^ 1u;
	begin();
	if (!load_rom(pc->rom)) E_Exit("PC-88: the ROM file is gone");
	PC98_FM_OPN_Reset();
	pc->reset(chosen_mode());
	base_clock = pc->now();
	LOG_MSG("PC-88: starting from drive %c",'A' + (int)drives[0].number);
}

void on_reset(Section *) {
	stop();
}

void on_exit(Section *) {
	stop();
}

}

/* BOOT: is it a disk for this, and can this machine run it? */
bool PC88_CanBoot(unsigned int drive) {
	if (!IS_PC98_ARCH || CPU_ArchitectureType != CPU_ARCHTYPE_V20 || drive > 1) return false;
	imageDisk *d = imageDiskList[drive];
	return d != NULL && d->class_id == imageDisk::ID_D88 && static_cast<imageDiskD88*>(d)->fd_type_major == imageDiskD88::DISKTYPE_2D;
}

bool PC88_HasROM(void) {
	return load_rom(NULL);
}

/* it starts at VM_EVENT_GUEST_OS_BOOT */
void PC88_RequestBoot(unsigned int drive) {
	requested = true;
	drives[1].number = drive ^ 1u;
	/* games want their second disk in the other drive: BOOT has all disks in a list for the first one */
	imageDisk *second = DiskSwap_Get((int)drive,1);
	if (imageDiskList[drive ^ 1u] == NULL && second != NULL && second != imageDiskList[drive]) {
		imageDiskList[drive ^ 1u] = second;
		second->Addref();
	}
}

void PC88_Key(KBD_KEYS key,bool pressed) {
	const uint8_t at = position(key);
	if (at == 0xFF) return;
	if (key == KBD_capslock || key == KBD_scrolllock || key == KBD_kana || key == KBD_jp_hiragana) {
		const uint8_t bit = key == KBD_capslock ? 1 : 2;
		if (pressed) { locks ^= bit; pc->key(at >> 4,at & 15,(locks & bit) != 0); }
		return;
	}
	pc->key(at >> 4,at & 15,pressed);
	switch (at) {
		case 0xC0: case 0xC1: case 0xC2: case 0xC3: case 0xC4:	/* F6-F10: SHIFT and F1-F5 */
			pc->key(8,6,pressed);
			pc->key(9,(at & 15u) + 1u,pressed);
			break;
		case 0xC5: case 0xC7: pc->key(8,3,pressed); break;	/* BS, DEL: INST/DEL */
		case 0xC6: pc->key(8,6,pressed); pc->key(8,3,pressed); break;	/* INS: with SHIFT */
		case 0x17: pc->key(14,key == KBD_enter ? 0 : 1,pressed); break;
		case 0x86: pc->key(14,key == KBD_leftshift ? 2 : 3,pressed); break;
		default: break;
	}
}

/* in place of the CPU core: until the next event is due */
Bits PC88_Run(void) {
	CPU_Cycles = 0;
	slice_end = PIC_FullIndex();
	if (resync >= 0) {
		base_time = slice_end - resync;
		resync = -1;
		PC98_FM_OPN_Reset();
		for (unsigned int r=0;r < 0xB4;r++) if (r != 0x28) PC98_FM_OPN_Write(r,pc->opn_register((uint8_t)r));
		CPU_Cycles = 0;
	}
	for (unsigned int i=0;i < 2;i++) {
		const imageDisk *d = drives[i].image();
		pc->fdc.disk[i] = d != NULL && d->class_id != imageDisk::ID_EMPTY_DRIVE ? &drives[i] : NULL;
		pc->joystick[i] = joystick(i);
	}
	const double ms = slice_end - base_time;
	/* after a pause of the emulation there is nothing to catch up with */
	const uint64_t until = base_clock + (uint64_t)((std::max)(ms,0.0) * (PC88_CLOCK / 1000.0));
	pc->run(until);
	if (ms > 1000000.0) {			/* keep the numbers small enough to be exact */
		base_time = slice_end;
		base_clock = until;
	}
	CPU_Cycles = 0;
	if (pc->frames != shown) {
		shown = pc->frames;
		show();
	}
	return CBRET_NONE;
}

void PC88_Init(void) {
	AddExitFunction(AddExitFunctionFuncPair(on_exit),true);
	AddVMEventFunction(VM_EVENT_GUEST_OS_BOOT,AddVMEventFunctionFuncPair(on_boot));
	AddVMEventFunction(VM_EVENT_RESET,AddVMEventFunctionFuncPair(on_reset));
}

/* ---- save states ---- */

namespace {
class StreamOut : public PC88State {
public:
	explicit StreamOut(std::ostream &s_) : s(s_) {}
	void bytes(void *p,size_t size) override { s.write((const char*)p,(std::streamsize)size); }
private:
	std::ostream &s;
};
class StreamIn : public PC88State {
public:
	explicit StreamIn(std::istream &s_) : s(s_) {}
	void bytes(void *p,size_t size) override { s.read((char*)p,(std::streamsize)size); if (!s) memset(p,0,size); }
private:
	std::istream &s;
};

class SerializePC88 : public SerializeGlobalPOD {
public:
	SerializePC88() : SerializeGlobalPOD("PC88") {}

	bool optional() const override { return true; }

private:
	static const uint8_t version = 1;

	void getBytes(std::ostream &stream) override {
		SerializeGlobalPOD::getBytes(stream);
		uint8_t head[3] = { version,(uint8_t)(pc88_running ? 1 : 0),(uint8_t)drives[0].number };
		StreamOut o(stream);
		o(head);
		if (!pc88_running) return;
		double ago = PIC_FullIndex() - base_time;
		uint64_t clock = base_clock;
		o(ago); o(clock); o(locks); o(beep_tone); o(beep_level);
		stream.write((const char*)pc->rom,sizeof(pc->rom));
		pc->state(o);
	}

	void setBytes(std::istream &stream) override {
		SerializeGlobalPOD::setBytes(stream);
		uint8_t head[3] = {};
		StreamIn i(stream);
		i(head);
		if (!stream || head[0] != version || !head[1]) { stop(); return; }
		begin();
		drives[0].number = head[2] & 1u;
		drives[1].number = drives[0].number ^ 1u;
		double ago = 0;
		uint8_t new_locks = 0;
		i(ago); i(base_clock); i(new_locks); i(beep_tone); i(beep_level);
		locks = new_locks;
		stream.read((char*)pc->rom,sizeof(pc->rom));
		if (!stream || !pc->state(i) || !stream) {
			LOG_MSG("PC-88: the save state is damaged, reset");
			pc->reset(chosen_mode());
			base_clock = pc->now();
			ago = 0;
		}
		resync = (std::max)(ago,0.0);
		shown = pc->frames;
		if (beep_tone || beep_level) beeper->Enable(true);
	}
} dummy_pc88;
}
