#include    "np2glue.h"
#include	"pcm86io.h"
#include	"sound.h"
#include	"fmboard.h"


extern	PCM86CFG	pcm86cfg;


static const UINT8 pcm86bits[] = {1, 1, 1, 2, 0, 0, 0, 1};
static const SINT32 pcm86rescue[] = {PCM86_RESCUE * 32, PCM86_RESCUE * 24,
									 PCM86_RESCUE * 16, PCM86_RESCUE * 12,
									 PCM86_RESCUE *  8, PCM86_RESCUE *  6,
									 PCM86_RESCUE *  4, PCM86_RESCUE *  3};

static void IOOUTCALL pcm86_oa460(UINT port, REG8 val) {

//	TRACEOUT(("86pcm out %.4x %.2x", port, val));
	pcm86.soundflags = (pcm86.soundflags & 0xfe) | (val & 1);
	fmboard_extenable((REG8)(val & 1));
	(void)port;
}

static void IOOUTCALL pcm86_oa466(UINT port, REG8 val) {

//	TRACEOUT(("86pcm out %.4x %.2x", port, val));
	if ((val & 0xe0) == 0xa0) {
		sound_sync();
		pcm86.vol5 = (~val) & 15;
		pcm86.volume = pcm86cfg.vol * pcm86.vol5;
	}
	else if ((val & 0x80) == 0) {
		/* 000b FM and 010b line input and CD to the output, 001b and 011b to the A/D converter */
		sound_sync();
		((val & 0x20) ? pcm86.recvol : pcm86.outvol)[(val >> 6) & 1] = (~val) & 15;
	}
	(void)port;
}

static void IOOUTCALL pcm86_oa468(UINT port, REG8 val) {

	REG8	xchgbit;

//	TRACEOUT(("86pcm out %.4x %.2x", port, val));
	sound_sync();
	xchgbit = pcm86.fifo ^ val;
	// buffer reset check
	if ((xchgbit & 8) && (val & 8)) {
		pcm86.readpos = 0;				// buffer reset
		pcm86.wrtpos = 0;
		pcm86.realbuf = 0;
		pcm86.virbuf = 0;
		pcm86.overflow = 0;
		//pcm86.lastclock = CPU_CLOCK + CPU_BASECLOCK - CPU_REMCLOCK;
		//pcm86.lastclock <<= 6;
	}
	if ((xchgbit & 0x10) && (!(val & 0x10))) {
		pcm86.irqflag = 0;
//		pcm86.write = 0;
//		pcm86.reqirq = 0;
	}
	// サンプリングレート変更
	if (xchgbit & 7) {
		pcm86.rescue = pcm86rescue[val & 7] << pcm86.stepbit;
		pcm86_setpcmrate(val);
	}
#if 1	// これ重大なバグ....
	pcm86.fifo = val;
#else
	pcm86.fifo = val & (~0x10);
#endif
	if ((xchgbit & 0x80) && (val & 0x80)) {
		//pcm86.lastclock = CPU_CLOCK + CPU_BASECLOCK - CPU_REMCLOCK;
		//pcm86.lastclock <<= 6;
	}
	pcm86_setnextintr();
	(void)port;
}

static void IOOUTCALL pcm86_oa46a(UINT port, REG8 val) {

//	TRACEOUT(("86pcm out %.4x %.2x", port, val));
	sound_sync();
	if (pcm86.fifo & 0x20) {
#if 1
		if (val != 0xff) {
			pcm86.fifosize = (UINT16)((val + 1) << 7);
		}
		else {
			pcm86.fifosize = 0x7ffc;
		}
#else
		if (!val) {
			val++;
		}
		pcm86.fifosize = (WORD)(val) << 7;
#endif
	}
	else {
		pcm86.dactrl = val;
		pcm86.stepbit = pcm86bits[(val >> 4) & 7];
		pcm86.stepmask = (1 << pcm86.stepbit) - 1;
		pcm86.rescue = pcm86rescue[pcm86.fifo & 7] << pcm86.stepbit;
	}
	pcm86_setnextintr();
	(void)port;
}

static void IOOUTCALL pcm86_oa46c(UINT port, REG8 val) {

//	TRACEOUT(("86pcm out %.4x %.2x", port, val));
#if 1
	if (PCM86_RECORDING) return;
	if (pcm86.virbuf < PCM86_LOGICALBUF) {
		pcm86.virbuf++;
	}
	pcm86.buffer[pcm86.wrtpos] = val;
	pcm86.wrtpos = (pcm86.wrtpos + 1) & PCM86_BUFMSK;
	pcm86.realbuf++;
	// Check buffer overflow
	if (pcm86.realbuf >= PCM86_REALBUFSIZE) {
#if 1
		pcm86.realbuf -= 4;
		pcm86.readpos = (pcm86.readpos + 4) & PCM86_BUFMSK;
#else
		pcm86.realbuf &= 3;				// align4決めウチ
		pcm86.realbuf += PCM86_REALBUFSIZE - 4;
#endif
	}
//	pcm86.write = 1;
	pcm86.reqirq = 1;
#else
	if (pcm86.virbuf < PCM86_LOGICALBUF) {
		pcm86.virbuf++;
		pcm86.buffer[pcm86.wrtpos] = val;
		pcm86.wrtpos = (pcm86.wrtpos + 1) & PCM86_BUFMSK;
		pcm86.realbuf++;
		// バッファオーバーフローの監視
		if (pcm86.realbuf >= PCM86_REALBUFSIZE) {
			pcm86.realbuf &= 3;				// align4決めウチ
			pcm86.realbuf += PCM86_REALBUFSIZE - 4;
		}
//		pcm86.write = 1;
		pcm86.reqirq = 1;
	}
#endif
	(void)port;
}

static REG8 IOINPCALL pcm86_ia460(UINT port) {

    (void)port;
	return pcm86.soundflags;
}

// Bit0 flips synchronizing with the sampling rate set by port A468h.
// but I could not think of a good way to implement it.
// NEC Windows 3.1 sound driver freeze if bit0 does not change, 
// so I have added a process to switch it on each call.
static uint8_t lrclock;

static REG8 IOINPCALL pcm86_ia466(UINT port) {

//	UINT32	past;
//	UINT32	cnt;
//	UINT32	stepclock;
	REG8	ret;
#if 0
	past = CPU_CLOCK + CPU_BASECLOCK - CPU_REMCLOCK;
	past <<= 6;
	past -= pcm86.lastclock;
	stepclock = pcm86.stepclock;
	if (past >= stepclock) {
		cnt = past / stepclock;
		pcm86.lastclock += (cnt * stepclock);
		past -= cnt * stepclock;
		if (pcm86.fifo & 0x80) {
			sound_sync();
			RECALC_NOWCLKWAIT(cnt);
		}
	}
	ret = ((past << 1) >= stepclock)?1:0;
#endif
	lrclock ^= 1;
	ret = lrclock & 1;
	if (PCM86_RECORDING) {
		sound_sync();
		if (pcm86.realbuf > PCM86_LOGICALBUF - 4) ret |= 0x80;	// full
		else if (!pcm86.realbuf) ret |= 0x40;					// empty
		if (pcm86.overflow) ret |= 0x20;
		(void)port;
		return(ret);
	}
	/* The FIFO has 32 KB. The buffer here is larger, for programs that write more, and a write never leaves it full */
	if (pcm86.realbuf >= PCM86_LOGICALBUF) {			// バッファフル
		ret |= 0x80;
	}
	else if (!pcm86.realbuf) {						// バッファ０
		ret |= 0x40;								// ちと変…
	}
	(void)port;
//	TRACEOUT(("86pcm in %.4x %.2x", port, ret));
	return(ret);
}

static REG8 IOINPCALL pcm86_ia468(UINT port) {

	REG8	ret;

	ret = pcm86.fifo & (~0x10);
#if 1
	if (pcm86gen_intrq()) {
		ret |= 0x10;
	}
#elif 1		// むしろこう？
	if (pcm86.fifo & 0x20) {
		sound_sync();
		if (pcm86.virbuf <= pcm86.fifosize) {
			if (pcm86.write) {
				pcm86.write = 0;
			}
			else {
				ret |= 0x10;
			}
		}
	}
#else
	if ((pcm86.write) && (pcm86.fifo & 0x20)) {
//		pcm86.write = 0;
		sound_sync();
		if (pcm86.virbuf <= pcm86.fifosize) {
			pcm86.write = 0;
			ret |= 0x10;
		}
	}
#endif
	(void)port;
//	TRACEOUT(("86pcm in %.4x %.2x", port, ret));
	return(ret);
}

static REG8 IOINPCALL pcm86_ia46a(UINT port) {

	(void)port;
//	TRACEOUT(("86pcm in %.4x %.2x", port, pcm86.dactrl));
	return(pcm86.dactrl);
}

static REG8 IOINPCALL pcm86_ia46c(UINT port) {

	REG8	ret = 0;

	if (PCM86_RECORDING) {
		if (!pcm86.realbuf) sound_sync();
		if (pcm86.realbuf) {
			ret = pcm86.buffer[pcm86.readpos & PCM86_BUFMSK];
			pcm86.readpos = (pcm86.readpos + 1) & PCM86_BUFMSK;
			pcm86.realbuf--;
		}
	}
	(void)port;
	return(ret);
}

static void IOOUTCALL pcm86_oa66e(UINT port, REG8 val) {

	sound_sync();
	pcm86.mute = val & 1;
	(void)port;
}

static REG8 IOINPCALL pcm86_ia66e(UINT port) {

	(void)port;
	return(pcm86.mute);
}

static const IOOUT pcm86_o1[4] = {
			pcm86_oa460,	NULL,	NULL,	NULL };

static const IOINP pcm86_i1[4] = {
			pcm86_ia460,	NULL,	NULL,	NULL};

static const IOOUT pcm86_o2[4] = {
			pcm86_oa466,	pcm86_oa468,	pcm86_oa46a,	pcm86_oa46c };

static const IOINP pcm86_i2[4] = {
			pcm86_ia466,	pcm86_ia468,	pcm86_ia46a,	pcm86_ia46c};

static const IOOUT pcm86_o3[4] = {
			pcm86_oa66e,	NULL,	NULL,	NULL };

static const IOINP pcm86_i3[4] = {
			pcm86_ia66e,	NULL,	NULL,	NULL};

void pcm86io_bind(void) {

	//sound_streamregist(&pcm86, (SOUNDCB)pcm86gen_getpcm);
	cbuscore_attachsndex(0xa460, pcm86_o1, pcm86_i1);
	cbuscore_attachsndex(0xa466, pcm86_o2, pcm86_i2);
	cbuscore_attachsndex(0xa66e, pcm86_o3, pcm86_i3);
}

void pcm86io_setid(unsigned int baseio)
{
	if(baseio == 0x288) {
		// PC-9801-86 port=028xh
		pcm86.soundflags = 0x50;
	} else {
		// PC-9801-86 port=018xh
		pcm86.soundflags = 0x40;
	}
}

// AVSDRV.SYS helper
void pcm86io_setfreq(unsigned char val)
{
	pcm86.rescue = pcm86rescue[val & 7] << pcm86.stepbit;
	pcm86_setpcmrate(val);
}

void pcm86io_outpcm(unsigned char val)
{
	pcm86.buffer[pcm86.wrtpos] = val;
	pcm86.wrtpos = (pcm86.wrtpos + 1) & PCM86_BUFMSK;
	pcm86.realbuf++;
	if (pcm86.realbuf >= PCM86_REALBUFSIZE) {
		pcm86.realbuf -= 4;
		pcm86.readpos = (pcm86.readpos + 4) & PCM86_BUFMSK;
	}
	pcm86.reqirq = 1;
}

void pcm86io_setvol(unsigned char val)
{
	pcm86.vol5 = val & 15;
	pcm86.volume = pcm86cfg.vol * pcm86.vol5;
}

void pcm86io_setpcm(unsigned char val)
{
	pcm86.dactrl = (pcm86.dactrl & 0x0f) | 0xb0;
	if((val & 0x80) == 0) {
		pcm86.dactrl |= 0x40;
	}
	pcm86.stepbit = pcm86bits[(pcm86.dactrl >> 4) & 7];
	pcm86.stepmask = (1 << pcm86.stepbit) - 1;
	pcm86.rescue = pcm86rescue[pcm86.fifo & 7] << pcm86.stepbit;
}
