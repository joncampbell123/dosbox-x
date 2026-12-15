/*
 *  PC-98 N88-BASIC(86) emulation: file systems
 *
 *  Two backends behind one interface:
 *
 *  - DISK BASIC (started from a booter): the N88-BASIC disk file system on the floppy
 *    drives, accessed sector by sector through INT 1Bh. One cluster is one track on 2HD
 *    disks (half a track on 2D/2DD), the directory track holds 16-byte entries, the ID
 *    sector and three copies of a one-byte-per-cluster FAT (N88-BASIC.md, Appendix C 4).
 *
 *  - DBXBASIC.COM: files of the DOS file system. Programs saved in the tokenised form get
 *    a leading FFh byte (FEh when protected) and BSAVE files a FDh header with segment,
 *    offset and length, as the DOS versions of N88-BASIC(86) write them.
 *
 *  Files are read and written whole; the interpreter keeps open files in host memory.
 *
 *  This program is free software; you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation; either version 2 of the License, or
 *  (at your option) any later version.
 */

#include <string.h>

#include <algorithm>

#include "pc98_n88basic.h"
#include "regs.h"
#include "callback.h"
#include "dos_inc.h"

namespace n88 {

/* ------------------------------------------------------------------------------------- */
/* file names                                                                            */

/* "[d:]name[.ext]": without a dot the 7th-9th characters are the extension */
static void parse_spec(const std::string &spec,int &drive,uint8_t name[9]) {
	std::string s = spec;
	drive = 0;
	if (s.size() >= 2 && s[1] == ':' && s[0] >= '1' && s[0] <= '9') {
		drive = s[0] - '0';
		s.erase(0,2);
	}
	memset(name,' ',9);
	if (s.empty()) throw BasicError(E_BAD_FILENAME);
	const size_t dot = s.find('.');
	std::string n = (dot == std::string::npos) ? s : s.substr(0,dot);
	std::string e = (dot == std::string::npos) ? std::string() : s.substr(dot + 1);
	if (dot == std::string::npos && n.size() > 6) { e = n.substr(6); n.resize(6); }
	if (n.empty() || n.size() > 6 || e.size() > 3) throw BasicError(E_BAD_FILENAME);
	for (size_t i=0;i < n.size();i++) name[i] = (uint8_t)n[i];
	for (size_t i=0;i < e.size();i++) name[6 + i] = (uint8_t)e[i];
}

static std::string name_text(const uint8_t name[9]) {
	std::string n((const char*)name,6),e((const char*)name + 6,3);
	while (!n.empty() && n.back() == ' ') n.pop_back();
	while (!e.empty() && e.back() == ' ') e.pop_back();
	return e.empty() ? n : n + "." + e;
}

/* ------------------------------------------------------------------------------------- */
/* DISK BASIC: N88 disk file system through INT 1Bh                                      */

struct Geometry {
	bool		hd;		/* 2HD: 26 x 256 B, one cluster per track */
	unsigned int	maxcyl;		/* last cylinder (DSKI$/DSKO$ limit) */
	unsigned int	spt;		/* sectors per track */
	unsigned int	spc;		/* sectors per cluster */
	unsigned int	clusters;
	unsigned int	dircyl,dirhead;
	unsigned int	dirlast;	/* last directory sector */
	unsigned int	idsec;		/* ID sector */
	unsigned int	fatsec;		/* first of the three FAT copies */
};

/* from the module's drive parameter templates: 2HD (DA 90h), 2D 320 KB (DA 50h) and, in the
 * newer modules only, 2DD 640 KB (DA 70h) */
static const Geometry geo_2hd = { true, 76,26,26,154, 35,0, 22,23,24 };
static const Geometry geo_2d  = { false,39,16,8,160, 18,1, 12,13,14 };
static const Geometry geo_2dd = { false,79,16,16,160, 40,0, 12,13,14 };

/* the sector transfer buffer: the internal file control block area in front of the text */
static const uint16_t SECBUF = W_TEXT;

/* What the module's INT B4h init sets up: the drives (drive n is das[n-1]), the bytes of drive
 * parameter templates it copies, and the unit counts it stores at 0060:0500-0502. */
struct ModuleLayout {
	std::vector<uint8_t>	das;
	unsigned int		templates = 0;
	uint8_t			units[3] = { 0,0,0 };	/* HDD, 640 KB FDD, 1 MB FDD */
};

static unsigned int popcount16(unsigned int x) { unsigned int n = 0; for (;x;x >>= 1) n += x & 1u; return n; }
static uint8_t rol8(uint8_t x,unsigned int n) { n &= 7; return n ? (uint8_t)((x << n) | (x >> (8 - n))) : x; }
static uint16_t rol16(uint16_t x,unsigned int n) { n &= 15; return n ? (uint16_t)((x << n) | (x >> (16 - n))) : x; }

/* DISK BASIC modules with FFFFh at 1200:0002 (gamepack1, anotgen, uruma) have the newer init */
static bool module_newer(void) { return mem_readw(0x12002) == 0xFFFF; }

static ModuleLayout module_layout(void) {
	ModuleLayout m;
	const uint8_t eqlo = mem_readb(0x55C),eqhi = mem_readb(0x55D);
	uint16_t mask;
	uint8_t type[4];
	if (!module_newer()) {
		/* 1000:0B3B: 1 MB FDD units (DISK_EQUIP bits 0-3, DA 90h+unit), then 640 KB FDD units
		 * (bits 4-7, DA 50h+unit), then HDD units (bits 8-11, DA 80h+unit); with bit 1 of
		 * 0060:0505 (set by the booter) only the 640 KB units. All six templates are copied. */
		mask = (uint16_t)(eqlo | (eqhi << 8));
		if (rb(0x0505) & 0x02) mask &= 0x00F0;
		m.templates = 0x90;
		type[0] = 0x90; type[1] = 0x50; type[2] = 0x80; type[3] = 0x00;
		m.units[2] = (uint8_t)popcount16(mask & 0x000Fu);
		m.units[1] = (uint8_t)popcount16(mask & 0x00F0u);
		m.units[0] = (uint8_t)popcount16(mask & 0x0F00u);
	}
	else {
		/* anotgen's module, 1000:12CC: dual-mode drives. The unit mask comes from DISK_EQUIP
		 * and 0:0494h (1 MB units in 640 KB mode) when 0:0500h bit 0 is set, only the templates
		 * of the drive types present are copied, and the groups are arranged by rotate counts
		 * and type bytes in the module header (1000:000Ch-0012h, e.g. 640 KB units as DA 70h). */
		uint8_t al,ah;
		if (mem_readb(0x500) & 0x01) {
			al = (uint8_t)(eqlo | (mem_readb(0x494) >> 4) | (eqhi & 0xF0));
			ah = (uint8_t)(eqhi << 4);
			m.templates = 0x60;
		}
		else {
			uint16_t eq = (uint16_t)(eqlo | (eqhi << 8));
			if (rb(0x0505) & 0x02) eq &= 0xF0F0;
			al = (uint8_t)((eq & 0x0F) | ((eq >> 8) & 0xF0));
			ah = (uint8_t)((((eq >> 8) & 0x0F) << 4) | ((eq >> 4) & 0x0F));
			if (al & 0x0F) m.templates += 0x30;
			if (al & 0xF0) m.templates += 0x30;
			if (ah & 0x0F) m.templates += 0x30;
		}
		if (ah & 0xF0) m.templates += (popcount16(ah & 0xF0u) & 1u) ? 0x18 : 0x30;	/* jpo */
		mask = (uint16_t)(al | (ah << 8));
		m.units[2] = (uint8_t)popcount16(mask & 0x000Fu);
		m.units[1] = (uint8_t)popcount16(mask & 0x0FF0u);
		m.units[0] = (uint8_t)popcount16(mask & 0xF000u);
		const bool swap = (mem_readb(0x501) & 0x70) != 0;
		uint16_t dx = mask;
		if (swap) dx = (uint16_t)((dx & 0xFF00) | rol8((uint8_t)dx,4));
		dx = rol16(dx,mem_readb(0x1000C));
		dx = (uint16_t)((rol8((uint8_t)(dx >> 8),mem_readb(0x1000D)) << 8) | (dx & 0xFF));
		dx = (uint16_t)((dx & 0xFF00) | rol8((uint8_t)dx,mem_readb(0x1000E)));
		dx = rol16(dx,mem_readb(0x1000F));
		mask = dx;
		type[0] = mem_readb(swap ? 0x10011 : 0x10010);
		type[1] = mem_readb(swap ? 0x10010 : 0x10011);
		type[2] = mem_readb(0x10012);
		type[3] = 0x80;
	}
	for (unsigned int g=0;g < 4;g++)
		for (unsigned int u=0;u < 4;u++)
			if (mask & (1u << (g * 4 + u))) m.das.push_back((uint8_t)(type[g] | u));
	return m;
}

/* drive 0: the boot drive (ID sector); without any drive in DISK_EQUIP only the boot drive */
static uint8_t drive_da(int drive) {
	const uint8_t boot = mem_readb(0x584);
	const std::vector<uint8_t> v = module_layout().das;
	if (drive <= 0 || v.empty()) return boot;
	return v[(size_t)(drive - 1) % v.size()];
}

static const Geometry &drive_geo(uint8_t da) {
	switch (da & 0xF0) {
		case 0x90: return geo_2hd;
		case 0x70: return geo_2dd;
		default: return geo_2d;
	}
}

static int number_of_drives(void) {
	const size_t n = module_layout().das.size();
	return n > 0 ? (int)n : 1;
}

/* one sector through INT 1Bh; write = false reads into data. 256 bytes are transferred; fm
 * selects FM with 128-byte sectors (N=0), so two consecutive sectors are read or written. */
static void sector_io(uint8_t da,unsigned int cyl,unsigned int head,unsigned int sec,uint8_t *data,bool write,bool fm = false) {
	const uint16_t sax = reg_ax,sbx = reg_bx,scx = reg_cx,sdx = reg_dx,sbp = reg_bp,ses = SegValue(es);
	const uint32_t sfl = reg_flags;
	uint8_t err = 0;
	if (write) MEM_BlockWrite(dsa(SECBUF),data,256);
	for (unsigned int attempt=0;attempt < 4;attempt++) {
		reg_ah = write ? 0x55 : 0x56;
		if (fm) reg_ah &= 0xBF;	/* no MF bit */
		reg_al = da;
		reg_bx = 256;
		reg_ch = fm ? 0 : 1;
		reg_cl = (uint8_t)cyl;
		reg_dh = (uint8_t)head;
		reg_dl = (uint8_t)sec;
		SegSet16(es,st.ds);
		reg_bp = SECBUF;
		CALLBACK_RunRealInt(0x1B);
		if (!(reg_flags & FLAG_CF)) { err = 0; break; }
		err = reg_ah;
		if ((err & 0xF0) == 0x60 || err == 0x70) break;	/* not ready / write protected */
		reg_ah = 0x07; reg_al = da;
		CALLBACK_RunRealInt(0x1B);
	}
	if (!write && err == 0) MEM_BlockRead(dsa(SECBUF),data,256);
	reg_ax = sax; reg_bx = sbx; reg_cx = scx; reg_dx = sdx; reg_bp = sbp; SegSet16(es,ses);
	reg_flags = sfl;
	if (err == 0) return;
	if (err == 0x70) throw BasicError(E_WRITE_PROTECT);
	if ((err & 0xF0) == 0x60) throw BasicError(E_DISK_OFFLINE);
	throw BasicError(E_DISK_IO);
}

/* the module's mount (1000:0B13): INT 1Bh AH=04h (sense) up to 10 times; failing every time
 * gives "Disk offline" */
static void drive_sense(uint8_t da) {
	const uint16_t sax = reg_ax,sbx = reg_bx,scx = reg_cx,sdx = reg_dx,sbp = reg_bp,ses = SegValue(es);
	const uint32_t sfl = reg_flags;
	bool ok = false;
	for (unsigned int attempt=0;attempt < 10 && !ok;attempt++) {
		reg_ah = 0x04;
		reg_al = da;
		CALLBACK_RunRealInt(0x1B);
		ok = !(reg_flags & FLAG_CF);
	}
	reg_ax = sax; reg_bx = sbx; reg_cx = scx; reg_dx = sdx; reg_bp = sbp; SegSet16(es,ses);
	reg_flags = sfl;
	if (!ok) throw BasicError(E_DISK_OFFLINE);
}

struct Disk {
	int		drive = 1;
	uint8_t		da = 0x90;
	const Geometry	*g = &geo_2hd;
	uint8_t		fat[256];

	void open(int d) {
		if (d == 0) d = 1;
		if (d < 1 || d > number_of_drives()) throw BasicError(E_BAD_DRIVE);
		drive = d;
		da = drive_da(d);
		g = &drive_geo(da);
		/* the module's mount (older 1000:0577, newer 1000:0740): sense, the ID sector, the
		 * first FAT copy that can be read (none: "Bad allocation table"), and the directory
		 * track's cluster must be marked FEh in it */
		drive_sense(da);
		uint8_t buf[256];
		sector_io(da,g->dircyl,g->dirhead,g->idsec,buf,false);
		bool have_fat = false;
		for (unsigned int i=0;i < 3 && !have_fat;i++) {
			try {
				sector_io(da,g->dircyl,g->dirhead,g->fatsec + i,buf,false);
				have_fat = true;
			}
			catch (BasicError &e) {
				if (e.code == E_DISK_OFFLINE) throw;
			}
		}
		if (!have_fat) throw BasicError(E_BAD_FAT);
		memcpy(fat,buf,256);
		const unsigned int dircl = (g->dircyl * 2 + g->dirhead) * (g->spt / g->spc);
		if (fat[dircl] != 0xFE) throw BasicError(E_BAD_FAT);
	}
	void write_fat(void) {
		for (unsigned int i=0;i < 3;i++) sector_io(da,g->dircyl,g->dirhead,g->fatsec + i,fat,true);
	}
	/* cluster n, sector k (0-based) -> CHS */
	void cl_chs(unsigned int n,unsigned int k,unsigned int &c,unsigned int &h,unsigned int &r) const {
		const unsigned int per_track = g->spt / g->spc;
		const unsigned int track = n / per_track;
		c = track >> 1; h = track & 1;
		r = (n % per_track) * g->spc + k + 1;
	}
	void dir_sector(unsigned int i,uint8_t *buf,bool write) {
		sector_io(da,g->dircyl,g->dirhead,i + 1,buf,write);
	}
	/* finds the entry: sector index and slot, false if not there */
	bool find(const uint8_t name[9],unsigned int &si,unsigned int &slot,uint8_t entry[16]) {
		uint8_t buf[256];
		for (unsigned int s=0;s < g->dirlast;s++) {
			dir_sector(s,buf,false);
			for (unsigned int e=0;e < 16;e++) {
				const uint8_t *p = buf + e * 16;
				if (p[0] == 0xFF) return false;
				if (p[0] == 0x00) continue;
				if (memcmp(p,name,9) == 0) { si = s; slot = e; memcpy(entry,p,16); return true; }
			}
		}
		return false;
	}
	void read_chain(unsigned int start,std::vector<uint8_t> &out) {
		out.clear();
		unsigned int n = start,guard = 0;
		uint8_t buf[256];
		for (;;) {
			if (n >= g->clusters || ++guard > 256) throw BasicError(E_BAD_FAT);
			const uint8_t f = fat[n];
			unsigned int count = g->spc;
			if (f >= 0xC0 && f <= 0xDF) count = f - 0xC0u;
			else if (f >= g->clusters) throw BasicError(E_BAD_FAT);
			if (count > g->spc) count = g->spc;
			for (unsigned int k=0;k < count;k++) {
				unsigned int c,h,r;
				cl_chs(n,k,c,h,r);
				sector_io(da,c,h,r,buf,false);
				out.insert(out.end(),buf,buf + 256);
			}
			if (f >= 0xC0) break;
			n = f;
		}
	}
	/* the sectors a file uses: full clusters, the last one as its FAT entry C0h+n says */
	unsigned int chain_sectors(unsigned int start) const {
		unsigned int n = start,guard = 0,total = 0;
		while (n < g->clusters && ++guard <= 256) {
			const uint8_t f = fat[n];
			if (f >= 0xC0) { total += (f <= 0xDF) ? (std::min)(f - 0xC0u,g->spc) : 0u; break; }
			total += g->spc;
			n = f;
		}
		return total;
	}
	void free_chain(unsigned int start) {
		unsigned int n = start,guard = 0;
		while (n < g->clusters && ++guard <= 256) {
			const uint8_t f = fat[n];
			fat[n] = 0xFF;
			if (f >= 0xC0) break;
			n = f;
		}
	}
	unsigned int free_clusters(void) const {
		unsigned int n = 0;
		for (unsigned int i=0;i < g->clusters;i++) if (fat[i] == 0xFF) n++;
		return n;
	}
	/* a free cluster, nearest to the directory track first */
	int alloc(void) const {
		const unsigned int per_track = g->spt / g->spc;
		const int dircl = (int)((g->dircyl * 2 + g->dirhead) * per_track);
		for (int d=1;d < (int)g->clusters;d++) {
			const int a = dircl + d,b = dircl - d;
			if (a < (int)g->clusters && fat[a] == 0xFF) return a;
			if (b >= 0 && fat[b] == 0xFF) return b;
		}
		return -1;
	}
};

static bool disk_load(const std::string &spec,FileData &out) {
	int drive; uint8_t name[9];
	parse_spec(spec,drive,name);
	Disk d; d.open(drive);
	unsigned int si,slot; uint8_t e[16];
	if (!d.find(name,si,slot,e)) return false;
	out.attr = e[9];
	d.read_chain(e[10],out.data);
	return true;
}

static void disk_kill_entry(Disk &d,unsigned int si,unsigned int slot,const uint8_t e[16]) {
	uint8_t buf[256];
	d.free_chain(e[10]);
	d.dir_sector(si,buf,false);
	buf[slot * 16] = 0x00;
	d.dir_sector(si,buf,true);
}

static void disk_save(const std::string &spec,const FileData &f) {
	int drive; uint8_t name[9];
	parse_spec(spec,drive,name);
	Disk d; d.open(drive);
	unsigned int si,slot; uint8_t e[16];
	if (d.find(name,si,slot,e)) {
		if (e[9] & 0x10) throw BasicError(E_WRITE_PROTECT);
		disk_kill_entry(d,si,slot,e);
	}
	/* a directory slot: the first deleted one, or the end marker */
	uint8_t buf[256];
	int fsi = -1,fslot = -1;
	bool end = false;
	for (unsigned int s=0;s < d.g->dirlast && fsi < 0;s++) {
		d.dir_sector(s,buf,false);
		for (unsigned int k=0;k < 16;k++) {
			if (buf[k * 16] == 0x00 || buf[k * 16] == 0xFF) {
				end = buf[k * 16] == 0xFF;
				fsi = (int)s; fslot = (int)k;
				break;
			}
		}
	}
	if (fsi < 0) throw BasicError(E_DISK_FULL);
	/* clusters */
	const size_t sectors = (f.data.size() + 255) / 256;
	const size_t need = sectors == 0 ? 1 : (sectors + d.g->spc - 1) / d.g->spc;
	if (need > d.free_clusters()) throw BasicError(E_DISK_FULL);
	std::vector<int> chain;
	for (size_t i=0;i < need;i++) {
		const int c = d.alloc();
		d.fat[c] = 0xC0;	/* taken */
		chain.push_back(c);
	}
	for (size_t i=0;i < need;i++) {
		const size_t first = i * d.g->spc;
		const size_t count = (sectors > first) ? (std::min)((size_t)d.g->spc,sectors - first) : 0;
		for (size_t k=0;k < count;k++) {
			uint8_t sec[256];
			memset(sec,0,256);
			const size_t o = (first + k) * 256;
			memcpy(sec,f.data.data() + o,(std::min)((size_t)256,f.data.size() - o));
			unsigned int c,h,r;
			d.cl_chs((unsigned int)chain[i],(unsigned int)k,c,h,r);
			sector_io(d.da,c,h,r,sec,true);
		}
		d.fat[chain[i]] = (i + 1 < need) ? (uint8_t)chain[i + 1] : (uint8_t)(0xC0 + count);
	}
	d.write_fat();
	d.dir_sector((unsigned int)fsi,buf,false);
	uint8_t *p = buf + fslot * 16;
	memcpy(p,name,9);
	p[9] = f.attr;
	p[10] = (uint8_t)chain[0];
	memset(p + 11,0xFF,5);
	if (end && fslot + 1 < 16) buf[(fslot + 1) * 16] = 0xFF;
	d.dir_sector((unsigned int)fsi,buf,true);
	if (end && fslot + 1 >= 16 && (unsigned int)fsi + 1 < d.g->dirlast) {
		d.dir_sector((unsigned int)fsi + 1,buf,false);
		buf[0] = 0xFF;
		d.dir_sector((unsigned int)fsi + 1,buf,true);
	}
}

static void disk_kill(const std::string &spec) {
	int drive; uint8_t name[9];
	parse_spec(spec,drive,name);
	Disk d; d.open(drive);
	unsigned int si,slot; uint8_t e[16];
	if (!d.find(name,si,slot,e)) throw BasicError(E_FILE_NOT_FOUND);
	if (e[9] & 0x10) throw BasicError(E_WRITE_PROTECT);
	disk_kill_entry(d,si,slot,e);
	d.write_fat();
}

static void disk_rename(const std::string &from,const std::string &to) {
	int d1,d2; uint8_t n1[9],n2[9];
	parse_spec(from,d1,n1);
	parse_spec(to,d2,n2);
	if ((d1 ? d1 : 1) != (d2 ? d2 : 1)) throw BasicError(E_RENAME_ACROSS);
	Disk d; d.open(d1);
	unsigned int si,slot; uint8_t e[16];
	if (d.find(n2,si,slot,e)) throw BasicError(E_FILE_EXISTS);
	if (!d.find(n1,si,slot,e)) throw BasicError(E_FILE_NOT_FOUND);
	if (e[9] & 0x10) throw BasicError(E_WRITE_PROTECT);
	uint8_t buf[256];
	d.dir_sector(si,buf,false);
	memcpy(buf + slot * 16,n2,9);
	d.dir_sector(si,buf,true);
}

static void disk_list(int drive,std::vector<DirItem> &out,unsigned int &free_cl) {
	Disk d; d.open(drive);
	uint8_t buf[256];
	for (unsigned int s=0;s < d.g->dirlast;s++) {
		d.dir_sector(s,buf,false);
		for (unsigned int e=0;e < 16;e++) {
			const uint8_t *p = buf + e * 16;
			if (p[0] == 0xFF) { s = d.g->dirlast; break; }
			if (p[0] == 0x00) continue;
			DirItem it;
			it.name = name_text(p);
			memcpy(it.raw,p,9);
			it.attr = p[9];
			it.sectors = d.chain_sectors(p[10]);
			it.spc = d.g->spc;
			out.push_back(it);
		}
	}
	free_cl = d.free_clusters();
}

bool disk_id_sector(uint8_t data[256]) {
	try {
		const uint8_t da = drive_da(0);
		const Geometry &g = drive_geo(da);
		sector_io(da,g.dircyl,g.dirhead,g.idsec,data,false);
		return true;
	}
	catch (BasicError &) {
		return false;
	}
}

/* ------------------------------------------------------------------------------------- */
/* DBXBASIC: DOS files                                                                   */

static std::string dos_name(const std::string &spec) {
	int drive; uint8_t name[9];
	parse_spec(spec,drive,name);	/* validates the N88 name */
	std::string s = spec;
	if (s.size() >= 2 && s[1] == ':' && s[0] >= '1' && s[0] <= '9') {
		/* N88 drive numbers 1-4 -> DOS drives A:-D: */
		s[0] = (char)('A' + (s[0] - '1'));
	}
	const std::string base = name_text(name);
	return (drive ? s.substr(0,2) : std::string()) + base;
}

static bool dos_read_all(const std::string &fn,std::vector<uint8_t> &out) {
	uint16_t h;
	if (!DOS_OpenFile(fn.c_str(),OPEN_READ,&h)) return false;
	out.clear();
	uint8_t buf[4096];
	for (;;) {
		uint16_t n = sizeof(buf);
		if (!DOS_ReadFile(h,buf,&n) || n == 0) break;
		out.insert(out.end(),buf,buf + n);
		if (out.size() > 0x100000) break;
	}
	DOS_CloseFile(h);
	return true;
}

static bool dos_load(const std::string &spec,FileData &out) {
	std::vector<uint8_t> raw;
	if (!dos_read_all(dos_name(spec),raw)) return false;
	out.data.clear();
	out.attr = 0x00;
	if (!raw.empty() && raw[0] == 0xFF) { out.attr = 0x80; out.data.assign(raw.begin() + 1,raw.end()); }
	else if (!raw.empty() && raw[0] == 0xFE) { out.attr = 0xA0; out.data.assign(raw.begin() + 1,raw.end()); }
	else if (raw.size() >= 7 && raw[0] == 0xFD) {
		/* FDh, word segment, word offset, word length */
		const uint16_t off = (uint16_t)(raw[3] | (raw[4] << 8)),len = (uint16_t)(raw[5] | (raw[6] << 8));
		out.attr = 0x01;
		out.data.push_back((uint8_t)off); out.data.push_back((uint8_t)(off >> 8));
		const uint16_t end = (uint16_t)(off + len);
		out.data.push_back((uint8_t)end); out.data.push_back((uint8_t)(end >> 8));
		out.data.insert(out.data.end(),raw.begin() + 7,raw.begin() + 7 + (std::min)((size_t)len,raw.size() - 7));
	}
	else out.data = raw;
	return true;
}

static void dos_save(const std::string &spec,const FileData &f) {
	std::vector<uint8_t> raw;
	if (f.attr & 0x01) {
		const uint16_t off = f.data.size() >= 4 ? (uint16_t)(f.data[0] | (f.data[1] << 8)) : 0;
		const uint16_t len = (uint16_t)(f.data.size() >= 4 ? f.data.size() - 4 : 0);
		const uint16_t seg = (uint16_t)rw(W_DEFSEG);
		const uint8_t h[7] = { 0xFD,(uint8_t)seg,(uint8_t)(seg >> 8),(uint8_t)off,(uint8_t)(off >> 8),(uint8_t)len,(uint8_t)(len >> 8) };
		raw.assign(h,h + 7);
		if (f.data.size() > 4) raw.insert(raw.end(),f.data.begin() + 4,f.data.end());
	}
	else if (f.attr & 0x80) {
		raw.push_back((f.attr & 0x20) ? 0xFE : 0xFF);
		raw.insert(raw.end(),f.data.begin(),f.data.end());
	}
	else raw = f.data;
	uint16_t h;
	if (!DOS_CreateFile(dos_name(spec).c_str(),0,&h)) throw BasicError(E_DISK_IO);
	size_t o = 0;
	while (o < raw.size()) {
		uint16_t n = (uint16_t)(std::min)((size_t)32768,raw.size() - o);
		if (!DOS_WriteFile(h,raw.data() + o,&n) || n == 0) { DOS_CloseFile(h); throw BasicError(E_DISK_FULL); }
		o += n;
	}
	DOS_CloseFile(h);
}

/* ------------------------------------------------------------------------------------- */
/* interface                                                                             */

/* ---- DSKI$/DSKO$: one sector by drive, surface, track and sector (module INT C6h DI=2Bh/2Ch,
 * INT B0h AH=8 and the physical I/O at 1000:0A37) ---- */

bool fs_sectors_available(void) { return st.disk; }

/* bytes the module's INT B4h init takes at 0060:1D00 in front of the program text: the drive
 * parameter templates, a 14h-byte drive table per drive, a FAT buffer per drive (FDD 100h;
 * HDD 600h, from the 8000h template when INT B1h is the default IRET [I for the newer module]),
 * an 18h-byte parameter block per run of drives of the same type plus one, then per file (and
 * the internal file 0) a 28h-byte FCB and a 256-byte buffer. Also stores the unit counts and
 * the number of drives at 0060:0500-0503 as the module does. */
unsigned int fs_module_setup(unsigned int files) {
	const ModuleLayout m = module_layout();
	std::vector<uint8_t> v = m.das;
	for (unsigned int i=0;i < 3;i++) wb((uint16_t)(0x0500 + i),m.units[i]);
	wb(0x0503,(uint8_t)v.size());
	if (v.empty()) v.push_back(mem_readb(0x584));
	unsigned int n = m.templates + (unsigned int)v.size() * 0x14;
	unsigned int blocks = 1;	/* runs of drives of one type */
	for (size_t i=0;i < v.size();i++) {
		n += ((v[i] & 0xF0) == 0x80) ? 0x600 : 0x100;
		if (i > 0 && (v[i] & 0xF0) != (v[i - 1] & 0xF0)) blocks++;
	}
	n += blocks * 0x18;
	return n + (files + 1) * (0x28 + 0x100);
}

/* selects and mounts the drive as the module does (INT B0h AH=9) before the other arguments
 * are read */
void fs_sector_drive(int drive) {
	if (drive < 1 || drive > number_of_drives()) throw BasicError(E_BAD_DRIVE);
	Disk d;
	d.open(drive);
}

void fs_sector_io(int drive,unsigned int surface,unsigned int track,unsigned int sector,uint8_t data[256],bool write) {
	const uint8_t da = drive_da(drive);
	/* the limits of the module's template for a two-sided disk */
	const Geometry &g = drive_geo(da);
	if (track > g.maxcyl || sector == 0 || sector > g.spt || surface > 1)
		throw BasicError(E_BAD_TRACK);
	/* track 0 surface 0 of a 2HD disk is FM with 128-byte sectors */
	sector_io(da,track,surface,sector,data,write,g.hd && track == 0 && surface == 0);
}

bool fs_available(void) { return st.disk || st.dos; }

bool fs_load(const std::string &spec,FileData &out) {
	if (!fs_available()) throw BasicError(E_FEATURE);
	return st.disk ? disk_load(spec,out) : dos_load(spec,out);
}

void fs_save(const std::string &spec,const FileData &f) {
	if (!fs_available()) throw BasicError(E_FEATURE);
	if (st.disk) disk_save(spec,f); else dos_save(spec,f);
}

void fs_kill(const std::string &spec) {
	if (!fs_available()) throw BasicError(E_FEATURE);
	if (st.disk) { disk_kill(spec); return; }
	if (!DOS_UnlinkFile(dos_name(spec).c_str())) throw BasicError(E_FILE_NOT_FOUND);
}

void fs_rename(const std::string &from,const std::string &to) {
	if (!fs_available()) throw BasicError(E_FEATURE);
	if (st.disk) { disk_rename(from,to); return; }
	if (!DOS_Rename(dos_name(from).c_str(),dos_name(to).c_str())) throw BasicError(E_FILE_NOT_FOUND);
}

void fs_list(int drive,std::vector<DirItem> &out,unsigned int &free_clusters) {
	if (!fs_available()) throw BasicError(E_FEATURE);
	out.clear();
	free_clusters = 0;
	if (st.disk) { disk_list(drive,out,free_clusters); return; }
	throw BasicError(E_FEATURE);
}

int fs_drives(void) { return st.disk ? number_of_drives() : 4; }

}
