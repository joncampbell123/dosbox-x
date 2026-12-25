/* Runs the V20 test suite of Daniel Balsom (https://github.com/SingleStepTests/v20, v1_native_binary) with
 * the V20 core of DOSBox-X. See README.md. usage: v20test [-v n] file.MOO.gz... */
#define V20_STANDALONE
#include "../../cpu/core_v20.cpp"
#include <string>
#include <vector>
#include <zlib.h>
#include "masks.h"

static void IO_WriteB(Bitu,Bitu) {}

static const char *const reg_names[14] = { "ax","bx","cx","dx","cs","ss","ds","es","sp","bp","si","di","ip","flags" };
struct State { uint16_t mask = 0; uint16_t v[14] = {}; std::vector<std::pair<uint32_t,uint8_t> > ram; };

static uint32_t get32(const uint8_t *p) { uint32_t v; memcpy(&v,p,4); return v; }

/* false if a length does not fit the data */
static bool parse_state(const uint8_t *p,const uint8_t *e,State &s) {
	while (e-p >= 8) {
		const uint32_t len = get32(p+4);
		const uint8_t *q = p+8;
		if (len > (size_t)(e-q)) return false;
		if (!memcmp(p,"REGS",4) && len >= 2) {
			memcpy(&s.mask,q,2);
			size_t o = 2;
			for (int i=0;i < 14;i++) if ((s.mask >> i) & 1) { if (o+2 > len) return false; memcpy(&s.v[i],q+o,2); o += 2; }
		} else if (!memcmp(p,"RAM ",4) && len >= 4) {
			const uint32_t n = get32(q);
			if (n > (len-4)/5) return false;
			for (uint32_t i=0;i < n;i++) s.ram.push_back(std::make_pair(get32(q+4+i*5) & 0xfffff,q[8+i*5]));
		}
		p = q+len;
	}
	return true;
}

static uint16_t *reg_ptr(const int i) {
	static uint16_t ip,fl;
	switch (i) {
	case 0: return &reg_ax; case 1: return &reg_bx; case 2: return &reg_cx; case 3: return &reg_dx;
	case 4: return &R.seg[cs]; case 5: return &R.seg[ss]; case 6: return &R.seg[ds]; case 7: return &R.seg[es];
	case 8: return &reg_sp; case 9: return &reg_bp; case 10: return &reg_si; case 11: return &reg_di;
	case 12: ip = v20.ip; return &ip;
	default: fl = (uint16_t)R.flags; return &fl;
	}
}

int main(int argc,char **argv) {
	long shown = 3,total = 0,bad_total = 0,bad_files = 0;
	for (int a=1;a < argc;a++) {
		if (!strcmp(argv[a],"-v") && a+1 < argc) { shown = atol(argv[++a]); continue; }
		std::string base = argv[a];
		base = base.substr(base.rfind('/')+1);
		base = base.substr(0,base.find(".MOO"));
		unsigned int fmask = 0xffff;
		for (const auto &m : flag_masks) if (base == m.name) fmask = m.mask;
		gzFile f = gzopen(argv[a],"rb");
		if (!f) { printf("%s: cannot open\n",argv[a]); return 1; }
		std::vector<uint8_t> d; uint8_t buf[65536]; int n;
		while ((n = gzread(f,buf,sizeof(buf))) > 0) d.insert(d.end(),buf,buf+n);
		gzclose(f);
		if (d.size() < 8 || memcmp(&d[0],"MOO ",4)) { printf("%s: not a MOO file\n",argv[a]); return 1; }
		const uint8_t *p = &d[0]+8,*const e = &d[0]+d.size();
		if (get32(&d[4]) > (size_t)(e-p)) return 1;
		p += get32(&d[4]);
		long tests = 0,bad = 0;
		while (e-p >= 8) {
			const uint32_t len = get32(p+4);
			const uint8_t *q = p+8,*const te = q+len;
			if (len > (size_t)(e-q)) { printf("%s: cut off\n",argv[a]); return 1; }
			const bool is_test = !memcmp(p,"TEST",4) && len >= 4;
			p = te;
			if (!is_test) continue;
			q += 4;
			State in,out; std::string name,bytes;
			while (te-q >= 8) {
				const uint32_t l = get32(q+4); const uint8_t *s = q+8;
				if (l > (size_t)(te-s)) break;
				if (!memcmp(q,"NAME",4) && l >= 4) name.assign((const char*)s+4,l-4);
				else if (!memcmp(q,"BYTS",4) && l >= 4) for (uint32_t i=4;i < l;i++) { char t[4]; snprintf(t,4,"%02X ",s[i]); bytes += t; }
				else if (!memcmp(q,"INIT",4)) { if (!parse_state(s,s+l,in)) return 1; }
				else if (!memcmp(q,"FINA",4)) { if (!parse_state(s,s+l,out)) return 1; }
				q = s+l;
			}
			tests++;
			nwritten = 0; halted = took_interrupt = false; CPU_V20_MDWriteEnable = false; CPU_Cycles = 0x7fffffff;
			for (const auto &m : in.ram) mem[m.first] = m.second;
			for (int i=0;i < 12;i++) *reg_ptr(i) = in.v[i];
			v20.ip = in.v[12]; R.flags = in.v[13];
			V20_Step();
			std::string why; char t[80];
			for (int i=0;i < 14;i++) {
				const uint16_t want = ((out.mask >> i) & 1) ? out.v[i] : in.v[i],got = *reg_ptr(i),m = i == 13 ? (uint16_t)fmask : 0xffff;
				if ((want ^ got) & m) { snprintf(t,80," %s=%04X not %04X",reg_names[i],got,want); why += t; }
			}
			const uint32_t fl = (SegPhys(ss) + (uint16_t)(reg_sp+4)) & 0xfffff;		/* the flags an interrupt has pushed */
			for (const auto &m : out.ram) {
				uint8_t k = 0xff;
				if (took_interrupt && m.first == fl) k = (uint8_t)fmask;
				if (took_interrupt && m.first == ((fl+1) & 0xfffff)) k = (uint8_t)(fmask >> 8);
				if ((mem[m.first] ^ m.second) & k) { snprintf(t,80," [%05X]=%02X not %02X",m.first,mem[m.first],m.second); why += t; }
			}
			for (unsigned int i=0;i < nwritten;i++) {	/* writes the CPU did not do */
				bool known = false;
				for (const auto &m : out.ram) if (m.first == written[i]) { known = true; break; }
				if (!known) for (const auto &m : in.ram) if (m.first == written[i] && m.second == mem[written[i]]) { known = true; break; }
				if (!known) { snprintf(t,80," wrote [%05X]",written[i]); why += t; break; }
			}
			if (!why.empty() && ++bad <= shown) {
				printf("  %s: %s (%s)",base.c_str(),name.c_str(),bytes.c_str());
				for (int i=0;i < 14;i++) printf(" %s=%04X",reg_names[i],in.v[i]);
				printf("\n     %s\n",why.substr(0,300).c_str());
			}
			for (const auto &m : in.ram) mem[m.first] = 0;
			for (const auto &m : out.ram) mem[m.first] = 0;
			for (unsigned int i=0;i < nwritten;i++) mem[written[i]] = 0;
		}
		if (bad) { printf("%s: %ld of %ld wrong\n",base.c_str(),bad,tests); bad_files++; }
		total += tests; bad_total += bad;
	}
	printf("%ld tests, %ld wrong, in %ld files\n",total,bad_total,bad_files);
	return bad_total != 0;
}
