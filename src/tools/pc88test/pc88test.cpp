/* Runs a PC-88 disk in src/hardware/pc88.cpp without DOSBox-X: see README.md */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <map>
#include <string>
#include "pc88.h"

/* a D88 image in memory. Writes stay there */
class D88 : public PC88Disk {
public:
	std::vector<uint8_t> d;
	bool ok = false;

	explicit D88(const char *name,unsigned int number = 0) {
		FILE *f = fopen(name,"rb");
		if (!f) return;
		uint8_t b[65536];
		size_t n;
		while ((n = fread(b,1,sizeof(b),f)) != 0) d.insert(d.end(),b,b + n);
		fclose(f);
		while (number-- > 0 && d.size() >= 0x2B0) { const uint32_t s = get(0x1C,4); if (s == 0 || s > d.size()) { d.clear(); break; } d.erase(d.begin(),d.begin() + s); }
		ok = d.size() >= 0x2B0;
	}
	uint32_t get(size_t a,unsigned int n) const { uint32_t v = 0; for (unsigned int i=0;i < n;i++) if (a + i < d.size()) v |= (uint32_t)d[a + i] << (i * 8u); return v; }
	size_t find(unsigned int c,unsigned int h,unsigned int index) const {
		const unsigned int t = c * 2u + h;
		size_t p = t < 164 ? get(0x20 + t * 4u,4) : 0;
		if (p == 0 || p + 16 > d.size()) return 0;
		if (index >= get(p + 4,2)) return 0;
		while (index-- > 0) p += 16 + get(p + 14,2);
		return p + 16 <= d.size() ? p : 0;
	}
	bool write_protected(void) override { return d[0x1A] != 0; }
	bool track(unsigned int c,unsigned int h,std::vector<PC88Sector> &s) override {
		for (unsigned int i=0;i < 128;i++) {
			const size_t p = find(c,h,i);
			if (p == 0) break;
			s.push_back({d[p],d[p + 1],d[p + 2],d[p + 3],(d[p + 6] & 0x40) != 0,d[p + 7] != 0,d[p + 8],(uint16_t)get(p + 14,2)});
		}
		return !s.empty();
	}
	bool read(unsigned int c,unsigned int h,unsigned int i,uint8_t *to,unsigned int n) override {
		const size_t p = find(c,h,i);
		if (p == 0 || p + 16 + n > d.size()) return false;
		memcpy(to,&d[p + 16],n);
		return true;
	}
	bool write(unsigned int c,unsigned int h,unsigned int i,const uint8_t *from,unsigned int n) override {
		const size_t p = find(c,h,i);
		if (p == 0 || p + 16 + n > d.size()) return false;
		memcpy(&d[p + 16],from,n);
		return true;
	}
};

static bool load(const char *name,uint8_t *to,size_t n) {
	FILE *f = fopen(name,"rb");
	if (!f) { perror(name); return false; }
	n = fread(to,1,n,f);
	fclose(f);
	return n != 0;
}

static std::map<uint32_t,unsigned long> calls;	/* ROM addresses that code in RAM goes to */
static uint16_t before;
static bool log_calls,log_all;
static uint64_t opn_writes;

/* the PC-98 font as a 2048x2048 bitmap (ANEX86.BMP): 8x16 characters in the first 16 lines, then 128 x 128 characters by JIS code */
static std::vector<uint8_t> bitmap;
static uint8_t dots(unsigned int x,unsigned int y) { return (uint8_t)~bitmap[62u + (2047u - y) * 256u + x]; }
static const uint8_t *kanji(unsigned int jis) {
	static uint8_t k[32];
	for (unsigned int i=0;i < 32;i++) k[i] = dots(((jis >> 8) - 0x20u) * 2u + (i & 1),(jis & 127) * 16u + i / 2u);
	return k;
}

static bool in_rom(PC88 &m,uint16_t a) { return a < 0x8000 && m.cpu.peek(a) != m.ram[a]; }
static void trace(PC88 &m) {
	const uint16_t a = m.cpu.pc;
	if (log_calls && a < 0x8000 && before >= 0x8000 && in_rom(m,a)) {
		const uint16_t ret = (uint16_t)(m.cpu.peek(m.cpu.sp) | (m.cpu.peek((uint16_t)(m.cpu.sp + 1)) << 8));
		if (ret == (uint16_t)(before + 3)) calls[a]++;
	}
	if (log_all) fprintf(stderr,"d %04x af %04x bc %04x de %04x hl %04x\n%04x af %04x bc %04x de %04x hl %04x sp %04x\n",m.sub.pc,m.sub.af(),m.sub.bc(),m.sub.de(),m.sub.hl(),a,m.cpu.af(),m.cpu.bc(),m.cpu.de(),m.cpu.hl(),m.cpu.sp);
	before = a;
}

static void picture(PC88 &m,const char *name) {
	FILE *f = fopen(name,"wb");
	if (!f) return;
	fprintf(f,"P6 %d %d 255\n",PC88_WIDTH,PC88_HEIGHT);
	for (unsigned int y=0;y < PC88_HEIGHT;y++) for (unsigned int x=0;x < PC88_WIDTH;x++) {
		const uint32_t c = m.picture[y][x];
		fputc((int)(c >> 16) & 255,f); fputc((int)(c >> 8) & 255,f); fputc((int)c & 255,f);
	}
	fclose(f);
}

class Memory : public PC88State {
public:
	std::vector<uint8_t> data;
	size_t pos = 0;
	bool load = false;
	void bytes(void *p,size_t size) override {
		if (!load) data.insert(data.end(),(const uint8_t*)p,(const uint8_t*)p + size);
		else { memcpy(p,data.data() + pos,size); pos += size; }
	}
};

int main(int argc,char **argv) {
	static PC88 m;
	const char *dump = NULL,*out = "pc88",*disk[2] = { NULL,NULL };
	unsigned int disks = 0,frames = 600,every = 0,state_at = 0;
	PC88::Mode mode = PC88::V2;
	bool rom = false;
	struct Key { unsigned int frame,row,bit; };
	std::vector<Key> keys;

	for (int i=1;i < argc;i++) {
		const std::string a = argv[i];
		const char *v = i + 1 < argc ? argv[i + 1] : "";
		if (a == "-rom") { if (!load(v,m.rom,sizeof(m.rom))) return 2; rom = true; i++; }
		else if (a == "-font") {
			bitmap.resize(62u + 2048u * 256u);
			if (!load(v,bitmap.data(),bitmap.size())) return 2;
			for (unsigned int c=0;c < 4096;c++) m.font[c] = dots(c / 16u,c % 16u);
			m.kanji = kanji;
			i++;
		}
		else if (a == "-mode") { mode = !strcmp(v,"v1s") ? PC88::V1S : !strcmp(v,"v1h") ? PC88::V1H : !strcmp(v,"n") ? PC88::N80 : PC88::V2; i++; }
		else if (a == "-frames") { frames = (unsigned int)atoi(v); i++; }
		else if (a == "-every") { every = (unsigned int)atoi(v); i++; }
		else if (a == "-out") { out = v; i++; }
		else if (a == "-key") { Key k; if (sscanf(v,"%u:%u:%u",&k.frame,&k.row,&k.bit) == 3) keys.push_back(k); i++; }
		else if (a == "-calls") log_calls = true;
		else if (a == "-trace") log_all = true;
		else if (a == "-state") { state_at = (unsigned int)atoi(v); i++; }
		else if (a == "-dump") { dump = v; i++; }
		else if (disks < 2) disk[disks++] = argv[i];
	}
	for (unsigned int i=0;i < 2;i++) {
		const std::string n = disk[i] ? disk[i] : "";
		const size_t hash = n.rfind('#');
		if (n.empty()) continue;
		D88 *d = hash == std::string::npos ? new D88(n.c_str()) : new D88(n.substr(0,hash).c_str(),(unsigned int)atoi(n.c_str() + hash + 1));
		if (d->ok) m.fdc.disk[i] = d; else fprintf(stderr,"%s: not a D88 image\n",n.c_str());
	}
	if (log_calls || log_all) m.trace = trace;
	m.sound = [](uint64_t,unsigned int,uint8_t) { opn_writes++; };
	if (!rom) PC88_BuiltInROM(m.rom);
	m.reset(mode);
	uint32_t last = 0;
	while (m.frames < frames) {
		m.run(m.now() + 4000);
		if (m.frames == last) continue;
		last = m.frames;
		if (state_at && last == state_at) {	/* save, do something else, load: the end has to be the same as without */
			Memory s;
			m.state(s);
			m.reset(PC88::V1H);
			m.run(m.now() + PC88_CLOCK);
			s.load = true;
			if (!m.state(s) || s.pos != s.data.size()) { fprintf(stderr,"the state does not load\n"); return 1; }
			last = m.frames;
		}
		for (const Key &k : keys) { if (last == k.frame) m.key(k.row,k.bit,true); if (last == k.frame + 6) m.key(k.row,k.bit,false); }
		if (every && last % every == 0) { char n[600]; snprintf(n,sizeof(n),"%s.%05u.ppm",out,last); picture(m,n); }
	}
	if (!every) picture(m,(std::string(out) + ".ppm").c_str());
	if (dump != NULL) {	/* both memories as the CPUs see them */
		FILE *f = fopen(dump,"wb");
		if (f) {
			for (unsigned int a=0;a < 0x10000;a++) fputc(m.cpu.peek((uint16_t)a),f);
			for (unsigned int a=0;a < 0x10000;a++) fputc(m.sub.peek((uint16_t)a),f);
			fclose(f);
		}
	}
	unsigned int dots = 0;
	for (unsigned int y=0;y < PC88_HEIGHT;y++) for (unsigned int x=1;x < PC88_WIDTH;x++) if (m.picture[y][x] != m.picture[y][x - 1]) dots++;
	printf("%u frames, pc %04x sp %04x i %02x im %u, disk unit pc %04x, %lu writes to the sound chip, %u changes in the picture\n",
		m.frames,m.cpu.pc,m.cpu.sp,m.cpu.i,m.cpu.im,m.sub.pc,(unsigned long)opn_writes,dots);
	for (const auto &c : calls) printf("ROM %04x %lu\n",c.first,c.second);
	return 0;
}
