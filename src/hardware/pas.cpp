/*
 *  Media Vision Pro AudioSpectrum, Pro AudioSpectrum Plus and Pro AudioSpectrum 16.
 *
 *  Ported from 86Box src/sound/snd_pas16.c by Sarah Walker, Miran Grca,
 *  TheCollector1995, Jasmine Iwanek and win2kgamer.
 *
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

/* What this file owns, per board:
 *
 *   PAS (original)  base fixed at 388h. Two OPL2s (routed in adlib.cpp): with the FM split
 *                   on (B88h bit 7 clear) 388h is left and 38Ah right; with it off 388h
 *                   drives both. 788h always drives both. 8-bit DMA PCM clocked by the
 *                   8253 at 1388h.
 *                   National LMC1982/LMC835 serial mixer. YM3802 MIDI. No Sound Blaster.
 *   PAS Plus        base relocatable through 9A01h. OPL3 at 388h (adlib.cpp). Same PCM
 *                   and serial mixer, MIDI UART, plus a Sound Blaster 2.0 DSP whose
 *                   base/IRQ/DMA the driver sets through F789h/FB8Ah (sblaster.cpp).
 *   PAS 16          PAS Plus with 16-bit PCM, the MV508 mixer and a prescaled PCM clock.
 *
 * Everything below is addressed as an offset from the board base (388h), exactly as
 * in 86Box: B89h is 0x0801, F8Ah is 0x0C02, 1388h-138Bh (the 8253) is 0x1000-0x1003.
 *
 * Not emulated: the NCR 5380 SCSI port (reads 0FFh), MIDI input, bass/treble and the
 * CD/line/mic/speaker inputs of the output mixer, and moving the OPL along with a relocated base.
 *
 * Recording (F8Ah bit 4 clear, not in 86Box) puts what is on the input mixer into the buffer, each source with
 * its level there: FM, the CD, the PC speaker, on the PAS 16 the Sound Blaster, and the "recording source" of
 * [sblaster] as the line input or the microphone, whichever is louder.
 *
 * Direct mode (not in 86Box): with DMA off a program can write and read the samples at F88h, and in 16 bits the high
 * byte at F89h, clocked by its own timer or by the sample interrupt. No documentation of F89h was found.
 */

#include <math.h>
#include <string.h>
#include <deque>
#include "dosbox.h"
#include "inout.h"
#include "logging.h"
#include "mixer.h"
#include "control.h"
#include "dma.h"
#include "mic_input.h"
#include "pas.h"
#include "pic.h"
#include "timer.h"

void MIDI_RawOutByte(uint8_t data);
void SB_PAS_SetCompat(bool enable, Bitu base, Bitu irq, Bitu dma);
bool SB_PAS_IRQPending(void);

enum { INT_SAMP = 0x04, INT_PCM = 0x08, INT_MIDI = 0x10 };                 /* B89h/B8Bh */
enum { PCM_OUTPUT = 0x10, PCM_MONO = 0x20, PCM_ENA = 0x40, PCM_DMA_ENA = 0x80 };             /* F8Ah */
enum { SC2_16BIT = 0x04, SC2_12BIT = 0x08, SC2_MSBINV = 0x10 };           /* 8389h */
enum { FILT_UNMUTE = 0x20, FILT_GATE0 = 0x40, FILT_GATE1 = 0x80 };        /* B8Ah */

/* B88h serial mixer lines (PAS/PAS Plus), and on the original PAS the FM split switch:
 * bit 7 set = split off, 388h writes both OPL2s (AdLib compatible) */
enum { SM_DATA = 0x01, SM_CLOCK = 0x02, SM_STROBE = 0x04, SM_IDENT = 0x10, SM_FM_MONO = 0x80 };

/* Serial mixer receive states. The low bits count the bit being shifted in. */
enum {
    ST_IDLE           = 0x00,
    ST_1982_ADDR      = 0x10, /* 10h-17h: address bits 0-7 */
    ST_1982_ADDR_OVER = 0x18,
    ST_1982_DATA      = 0x20, /* 20h-2Fh: data bits 0-15 */
    ST_1982_DATA_8    = 0x28,
    ST_1982_DATA_OVER = 0x30,
    ST_835_DATA       = 0x40, /* 40h-47h: data bits 0-7 */
    ST_835_DATA_OVER  = 0x48
};

enum { LMC1982_ISELECT = 0, LMC1982_BASS = 2, LMC1982_TREBLE = 3, LMC1982_VOL_L = 4, LMC1982_VOL_R = 5, LMC1982_MODE = 6 };
enum { LMC835_MODE = 0, LMC835_FM_L = 1, LMC835_IMIXER_L = 2, LMC835_EXT_L = 3, LMC835_INT_L = 4, LMC835_MIC_L = 5, LMC835_PCM_L = 6, LMC835_SPK_L = 7, LMC835_FM_R = 8, LMC835_IMIXER_R = 9, LMC835_PCM_R = 0x0d };
enum { IM_1982_ADDR = 0, IM_1982_DATA = 1, IM_835_ADDR = 2, IM_835_DATA = 3 };

/* MV508 (PAS 16) register indices: bit 4 = mixer input, 20h = left, 40h = right */
enum { MV_MASTER_L = 0x21, MV_MASTER_R = 0x41, MV_FM_L = 0x30, MV_FM_R = 0x50,
       MV_IMIXER_L = 0x31, MV_IMIXER_R = 0x51,
       MV_EXT_L = 0x32, MV_INT_L = 0x33, MV_MIC_L = 0x34, MV_SPK_L = 0x36, /* the right ones are 20h higher */
       MV_PCM_L = 0x35, MV_PCM_R = 0x55, MV_SB_L = 0x37, MV_SB_R = 0x57 };

static const int pas_dmas[8]    = { 4, 1, 2, 3, 0, 5, 6, 7 };
static const int pas_sb_irqs[8] = { 0, 2, 3, 5, 7, 10, 11, 12 };

/* Attenuation tables, 32767 = 0 dB. */
static const uint16_t mv508_att_2db_5bit[32] = {
       25,    32,    41,    51,    65,    82,   103,   130,   164,   206,   260,   327,   412,   519,   653,   822,
     1036,  1304,  1641,  2067,  2602,  3276,  4125,  5192,  6537,  8230, 10362, 13044, 16422, 20674, 26027, 32767
};
static const uint16_t mv508_att_1db_6bit[64] = {
       18,    25,    29,    32,    36,    41,    46,    51,    58,    65,    73,    82,    92,   103,   116,   130,
      146,   164,   184,   206,   231,   260,   292,   327,   367,   412,   462,   519,   582,   653,   733,   822,
      923,  1036,  1162,  1304,  1463,  1641,  1842,  2067,  2319,  2602,  2920,  3276,  3676,  4125,  4628,  5192,
     5826,  6537,  7335,  8230,  9234, 10362, 11626, 13044, 14636, 16422, 18426, 20674, 23197, 26027, 29204, 32767
};
static const uint16_t lmc1982_att_2db_6bit[64] = {
    32767, 26027, 20674, 16422, 13044, 10362,  8230,  6537,  5192,  4125,  3276,  2602,  2067,  1641,  1304,  1036,
      822,   653,   519,   412,   327,   260,   206,   164,   130,   103,    82,    65,    51,    41,    32,    25,
       20,    16,    13,    10,     8,     6,     5,     4,     3,     3,     3,     3,     3,     3,     3,     3,
        3,     3,     3,     3,     3,     3,     3,     3,     3,     3,     3,     3,     3,     3,     3,     3
};
/* LMC835N: a stereo equalizer that these cards use as a mixer. A band connects its source through a resistor to one of two
 * points: with "boost" (bit 6 of the code) that is the input mixer, with "cut" the output mixer. Bits 5-0 select the
 * resistor, from "flat" (not connected, no sound) to 12 dB. A band with a gain of n dB adds 10^(n/20)-1 times its signal.
 * The loudest step is 1.0 here. */
static float lmc835_level[2][64]; /* steps of 1 dB and of 0.5 dB */

static void PAS_BuildLMC835Tables(void) {
    /* the codes for 0 to 12 dB, from the datasheet. Media Vision's software has 1Dh for 11 dB. */
    static const uint8_t code[13] = { 0x00, 0x20, 0x10, 0x08, 0x04, 0x02, 0x12, 0x2a, 0x16, 0x01, 0x29, 0x2d, 0x2f };
    const double full = pow(10.0, 12 / 20.0) - 1.0;
    memset(lmc835_level, 0, sizeof(lmc835_level));
    for (unsigned int i = 0; i < 13; i++) {
        lmc835_level[0][code[i]] = (float)((pow(10.0, i / 20.0) - 1.0) / full);
        lmc835_level[1][code[i]] = (float)((pow(10.0, i / 40.0) - 1.0) / full);
    }
    for (auto &l : lmc835_level) l[0x1d] = l[0x2d];
}

struct PasCounter {
    uint32_t reload = 0x10000; /* 0 written means 65536 */
    uint32_t count = 0x10000;  /* counter 1 only: clocked once per DMA transfer */
    uint16_t latch = 0;
    uint8_t mode = 0, rw = 3, wlow = 0;
    bool write_hi = false, read_hi = false, latched = false;
};

struct PAS_State {
    unsigned int type = 0;
    Bitu base = 0x388, new_base = 0x388;
    uint8_t board_id = 0;
    bool master_ff = false;

    uint8_t audiofilt = 0, audio_mixer = 0, irq_stat = 0, irq_ena = 0, pcm_ctrl = 0;
    uint8_t prescale_div = 0, waitstates = 0, enhancedscsi = 0, timeout_count = 0, timeout_status = 0;
    uint8_t sys_conf[4] = {};
    uint8_t io_conf[4] = {};
    uint8_t compat = 0, compat_base = 0, sb_irqdma = 0;
    Bitu sb_base = 0x220, sb_irq = 7, sb_dma = 1;

    int irq = -1, dma = 4;
    DmaChannel *dma_chan = nullptr;
    bool stereo_lr = false, dma8_ff = false;
    uint16_t dma8_dat = 0;
    unsigned int ticks = 0;
    uint16_t pcm_l = 0, pcm_r = 0;
    RecordingInput rec_in;

    /* direct mode: samples through F88h/F89h instead of DMA */
    struct DirectSample { double time; uint16_t l, r; };
    std::deque<DirectSample> direct;     /* written, not played yet */
    double direct_time = 0;              /* what is played next (PIC_FullIndex) */
    uint16_t direct_l = 0, direct_r = 0; /* the last ones written */
    int16_t direct_in[256][2] = {};      /* recording: the last input, up to direct_time */
    uint8_t direct_in_pos = 0;
    uint8_t direct_low = 0, direct_high = 0; /* of a 16-bit sample: written first, read last */
    double direct_tick = 0;              /* the timer 0 period of the last acknowledged sample interrupt */

    MixerTap tap_fm{"FM"}, tap_cd{"CDAUDIO"}, tap_spk{"SPKR"}, tap_sb{"SB"};

    PasCounter pit[3];
    pic_tickindex_t c0_start = 0;

    /* PAS Plus/16 MIDI UART */
    uint8_t midi_ctrl = 0, midi_stat = 0, midi_data = 0, fifo_stat = 0;
    bool midi_uart_out = false, midi_uart_in = false;

    /* original PAS YM3802 */
    uint8_t ym_ivr = 0, ym_rgr = 0, ym_isr = 0, ym_idx = 0;
    uint8_t ym_reg[4][16] = {};
    uint16_t ym_gen_timer = 0;

    /* LMC1982CIN + LMC835N (PAS, PAS Plus) */
    uint8_t lmc1982[8] = {};
    uint8_t lmc835[16] = {};
    uint8_t im_state = ST_IDLE;
    uint16_t im_data[4] = {};

    /* MV508 (PAS 16): bank 0 output mix, bank 1 input mix, bank 2 volumes */
    uint8_t mv_index = 0;
    uint8_t mv_regs[3][128] = {};
    bool mv_input[128] = {};   /* the source is on the input mix */

    bool use_mixer = true;
    float fm_scale = 1.0f;

    MixerObject mixobj;
    MixerChannel *chan = nullptr;
    IO_ReadHandleObject rd[64];
    IO_WriteHandleObject wr[64];
    IO_WriteHandleObject wr_9a01;
};

static PAS_State *pas = nullptr;

static void PAS_RaiseIRQ(void) {
    if (pas->irq >= 0) PIC_ActivateIRQ((Bitu)pas->irq);
}

static void PAS_LowerIRQ(void) {
    if (pas->irq >= 0) PIC_DeActivateIRQ((Bitu)pas->irq);
}

/* Render the PCM channel up to now, so a register change lands at the right sample. */
static void PAS_Sync(void) {
    if (pas->chan && pas->chan->enabled) pas->chan->FillUp();
}

/* ---- mixer ------------------------------------------------------------------ */

/* A source of the MV508 is either on the output mix or on the input mix, the last write to it decides. The input mix is
 * a source of the output mix. MVSOUND.SYS has FM on the input mix. */
static float PAS_MV508Level(unsigned int reg) {
    const float level = mv508_att_2db_5bit[pas->mv_regs[pas->mv_input[reg] ? 1 : 0][reg] & 0x1f] / 32767.0f;
    if (!pas->mv_input[reg]) return level;
    return level * mv508_att_2db_5bit[pas->mv_regs[0][(reg & 0x40) ? MV_IMIXER_R : MV_IMIXER_L] & 0x1f] / 32767.0f;
}

/* What a source on the input mixer sounds like depends on the level of the input mixer too */
static float PAS_LMC835Level(unsigned int reg) {
    const bool right = reg >= LMC835_FM_R;
    const float *t = lmc835_level[(pas->lmc835[LMC835_MODE] & (right ? 0x08 : 0x20)) ? 1 : 0];
    const float level = t[pas->lmc835[reg] & 0x3f];
    if (!(pas->lmc835[reg] & 0x40)) return level;
    return level * t[pas->lmc835[right ? LMC835_IMIXER_R : LMC835_IMIXER_L] & 0x3f];
}

/* The level of a source on the input mixer, for the A/D converter: 0 if it is on the output mixer. mv and lmc are the
 * registers for the left side. */
static float PAS_InputLevel(unsigned int mv, unsigned int lmc, unsigned int side) {
    if (!pas->use_mixer) return (mv == MV_SPK_L || mv == MV_SB_L) ? 0.0f : 1.0f;
    if (pas->type == PAS_16) {
        const unsigned int reg = mv + side * 0x20;
        return pas->mv_input[reg] ? mv508_att_2db_5bit[pas->mv_regs[1][reg] & 0x1f] / 32767.0f : 0.0f;
    }
    if (lmc == 0) return 0.0f; /* the Sound Blaster has no input on the LMC835 */
    const uint8_t v = pas->lmc835[lmc + side * 7];
    return (v & 0x40) ? lmc835_level[(pas->lmc835[LMC835_MODE] & (side ? 0x08 : 0x20)) ? 1 : 0][v & 0x3f] : 0.0f;
}

static void PAS_ApplyMixer(void) {
    if (!pas->use_mixer) return;

    float master_l, master_r, pcm_l, pcm_r, fm_l, fm_r, sb_l, sb_r;
    if (pas->type == PAS_16) {
        master_l = mv508_att_1db_6bit[pas->mv_regs[2][MV_MASTER_L] & 0x3f] / 32767.0f;
        master_r = mv508_att_1db_6bit[pas->mv_regs[2][MV_MASTER_R] & 0x3f] / 32767.0f;
        pcm_l = PAS_MV508Level(MV_PCM_L);
        pcm_r = PAS_MV508Level(MV_PCM_R);
        fm_l  = PAS_MV508Level(MV_FM_L);
        fm_r  = PAS_MV508Level(MV_FM_R);
        sb_l  = PAS_MV508Level(MV_SB_L);
        sb_r  = PAS_MV508Level(MV_SB_R);
    }
    else {
        /* LMC1982CIN: the Windows 95 driver says left and right are swapped in the wiring. */
        master_l = master_r = 0.0f;
        if ((pas->lmc1982[LMC1982_ISELECT] & 3) == 1) {
            const float vl = lmc1982_att_2db_6bit[pas->lmc1982[LMC1982_VOL_L] & 0x3f] / 32767.0f;
            const float vr = lmc1982_att_2db_6bit[pas->lmc1982[LMC1982_VOL_R] & 0x3f] / 32767.0f;
            switch (pas->lmc1982[LMC1982_MODE] & 7) {
                case 4: master_l = master_r = vr; break;          /* left mono */
                case 5: master_l = vr; master_r = vl; break;      /* stereo */
                case 6: case 7: master_l = master_r = vl; break;  /* right mono */
            }
        }
        pcm_l = PAS_LMC835Level(LMC835_PCM_L);
        pcm_r = PAS_LMC835Level(LMC835_PCM_R);
        fm_l  = PAS_LMC835Level(LMC835_FM_L);
        fm_r  = PAS_LMC835Level(LMC835_FM_R);
        sb_l = sb_r = 1.0f; /* the LMC835N has no Sound Blaster input; only master applies */
    }

    pas->chan->SetScale(pcm_l * master_l, pcm_r * master_r);
    if (MixerChannel *c = MIXER_FindChannel("FM")) c->SetScale(pas->fm_scale * fm_l * master_l, pas->fm_scale * fm_r * master_r);
    if (pas->type != PAS_ORIGINAL)
        if (MixerChannel *c = MIXER_FindChannel("SB")) c->SetScale(sb_l * master_l, sb_r * master_r);
}

/* The power-on mixer levels are unknown (86Box leaves them a TODO and its
 * MV508 guess puts master at -32 dB), so reset to 0 dB everywhere; SB and FM then play
 * at the usual DOSBox-X level until MVSOUND.SYS or a game programs the mixer. */
static void PAS_ResetMixer(void) {
    memset(pas->lmc1982, 0, sizeof(pas->lmc1982));
    pas->lmc1982[LMC1982_ISELECT] = 0x01;
    pas->lmc1982[LMC1982_BASS] = pas->lmc1982[LMC1982_TREBLE] = 0x06;
    pas->lmc1982[LMC1982_MODE] = 0x05;
    memset(pas->lmc835, 0x2f, sizeof(pas->lmc835));
    pas->lmc835[LMC835_MODE] = 0x00;
    pas->im_state = ST_IDLE;

    memset(pas->mv_regs, 0, sizeof(pas->mv_regs));
    memset(pas->mv_input, 0, sizeof(pas->mv_input));
    for (unsigned int i = 0x30; i <= 0x37; i++) pas->mv_regs[0][i] = pas->mv_regs[0][i + 0x20] = 0x1f;
    pas->mv_regs[2][MV_MASTER_L] = pas->mv_regs[2][MV_MASTER_R] = 0x3f;

    /* FM, line and CD on the input mixer, as MVSOUND.SYS has them, so that they can be recorded without it */
    for (unsigned int side = 0; side < 2; side++) {
        for (const unsigned int reg : { MV_FM_L, MV_EXT_L, MV_INT_L }) {
            pas->mv_regs[1][reg + side * 0x20] = 0x1f;
            pas->mv_input[reg + side * 0x20] = true;
        }
        for (const unsigned int reg : { LMC835_FM_L, LMC835_EXT_L, LMC835_INT_L }) pas->lmc835[reg + side * 7] |= 0x40;
    }

    PAS_ApplyMixer();
}

static void PAS_LMC1982Update(void) {
    if ((pas->im_data[IM_1982_ADDR] & 0xf8) == 0x40) {
        pas->lmc1982[pas->im_data[IM_1982_ADDR] & 7] = pas->im_data[IM_1982_DATA] & 0xff;
        PAS_ApplyMixer();
    }
    pas->im_state = ST_IDLE;
}

static void PAS_LMC835Update(void) {
    pas->lmc835[LMC835_MODE] = pas->im_data[IM_835_ADDR] & 0xf0;
    const unsigned int reg = pas->im_data[IM_835_ADDR] & 0x0f;
    if (reg >= 0x01 && reg <= 0x0e) pas->lmc835[reg] = (uint8_t)pas->im_data[IM_835_DATA];
    PAS_ApplyMixer();
}

/* B88h on PAS/PAS Plus: the driver bit-bangs the LMC1982CIN and LMC835N through
 * IDENT/CLOCK/DATA/STROBE. Straight port of 86Box's state machine. */
static void PAS_SerialMixerWrite(uint8_t val) {
    const uint8_t old = pas->audio_mixer;
    const bool clock_rise = (val & SM_CLOCK) && !(old & SM_CLOCK);
    const unsigned int st = pas->im_state;

    auto shift_in = [&](unsigned int which, unsigned int bit) {
        pas->im_data[which] |= (uint16_t)((val & SM_DATA) << bit);
        pas->im_state++;
    };

    if (st == ST_IDLE || st == ST_1982_ADDR) {
        if (val & SM_IDENT) {
            if (!(val & SM_CLOCK) && (old & SM_CLOCK)) {
                pas->im_data[IM_835_DATA] = 0;
                pas->im_state = ST_835_DATA;
            }
        }
        else {
            if (st == ST_IDLE && (old & SM_IDENT)) {
                pas->im_data[IM_1982_ADDR] = 0;
                pas->im_state = ST_1982_ADDR;
            }
            if (clock_rise && pas->im_state != ST_IDLE) shift_in(IM_1982_ADDR, pas->im_state & 7);
        }
    }
    else if (st > ST_1982_ADDR && st < ST_1982_ADDR_OVER) {
        if (clock_rise) shift_in(IM_1982_ADDR, st & 7);
    }
    else if (st == ST_1982_ADDR_OVER) {
        pas->im_data[IM_1982_DATA] = 0;
        pas->im_state = ST_1982_DATA;
    }
    else if (st == ST_1982_DATA_8) {
        if (val & SM_IDENT) {
            if (!(old & SM_IDENT)) PAS_LMC1982Update(); /* 8-bit transfer ended */
            else if (clock_rise) shift_in(IM_1982_DATA, st & 0x0f);
        }
    }
    else if (st >= ST_1982_DATA && st < ST_1982_DATA_OVER) {
        if (clock_rise) shift_in(IM_1982_DATA, st & 0x0f);
    }
    else if (st == ST_1982_DATA_OVER) {
        if ((val & SM_IDENT) && !(old & SM_IDENT)) PAS_LMC1982Update();
    }
    else if (st >= ST_835_DATA && st < ST_835_DATA_OVER) {
        if (clock_rise) shift_in(IM_835_DATA, st & 7);
    }
    else if (st == ST_835_DATA_OVER) {
        if ((val & SM_STROBE) && !(old & SM_STROBE)) {
            if (pas->im_data[IM_835_DATA] & 0x80) /* an address; bit 6 is don't care */
                pas->im_data[IM_835_ADDR] = pas->im_data[IM_835_DATA] & 0x7f;
            else
                PAS_LMC835Update();
            pas->im_state = ST_IDLE;
        }
    }

    pas->audio_mixer = val;
}

/* 78Bh on PAS 16 */
static void PAS_MV508Write(uint8_t val) {
    if (val & 0x80) {
        pas->mv_index = val & 0x7f;
        return;
    }

    unsigned int bank, mask;
    if (pas->mv_index & 0x10) { bank = (val & 0x20) ? 1 : 0; mask = 0x1f; }
    else                      { bank = 2; mask = 0x3f; }

    for (const unsigned int side : { 0x20u, 0x40u }) { /* neither bit set means both sides */
        unsigned int reg = pas->mv_index;
        if (!(reg & 0x60)) reg |= side;
        pas->mv_regs[bank][reg] = val & mask;
        pas->mv_input[reg] = bank == 1;
    }

    PAS_ApplyMixer();
}

/* ---- PCM -------------------------------------------------------------------- */

static bool PAS_CompatStereo(void) {
    /* 8388h bit 1 clear: stereo alternates L/R one sample per timer 0 tick */
    return !(pas->pcm_ctrl & PCM_MONO) && !(pas->sys_conf[0] & 0x02);
}

static bool PAS_Running(void) {
    return (pas->audiofilt & FILT_GATE0) && (pas->pcm_ctrl & PCM_ENA) && (pas->pit[1].mode & 2);
}

/* Direct mode: the program writes the samples itself. Without DMA nothing clocks counter 1, a program that has
 * that one running is about to use DMA. */
static bool PAS_Direct(void) {
    return (pas->audiofilt & (FILT_GATE0 | FILT_GATE1)) == FILT_GATE0 && (pas->pcm_ctrl & (PCM_ENA | PCM_DMA_ENA)) == PCM_ENA;
}

static double PAS_ClockHz(void) {
    if (pas->type == PAS_16 && (pas->sys_conf[0] & 0x02) && pas->prescale_div)
        return ((pas->sys_conf[2] & 0x02) ? 1008000.0 : 441000.0) / pas->prescale_div;
    return (double)PIT_TICK_RATE_IBM;
}

/* ---- direct mode, F88h and F89h ---------------------------------------------- */

static constexpr unsigned int DIRECT_RATE = 96000; /* the mixer channel, finer than the times of the writes need */

/* the timer 0 period we are in */
static double PAS_DirectPeriod(void) {
    return floor((double)(PIC_FullIndex() - pas->c0_start) * PAS_ClockHz() / 1000.0 / pas->pit[0].reload);
}

/* The sample interrupt. Its status bit can be polled as well. */
static void PAS_DirectStatus(void) {
    if (PAS_Direct() && PAS_DirectPeriod() > pas->direct_tick) pas->irq_stat |= INT_SAMP;
}

static void PAS_DirectTimer(void);

static void PAS_SampleEvent(Bitu /*val*/) {
    if (!pas || !PAS_Direct() || !(pas->irq_ena & INT_SAMP)) return;
    pas->irq_stat |= INT_SAMP;
    PAS_RaiseIRQ();
    PAS_DirectTimer();
}

/* the event for the end of this period, if the interrupt is on */
static void PAS_DirectTimer(void) {
    PIC_RemoveEvents(PAS_SampleEvent);
    if (!PAS_Direct() || !(pas->irq_ena & INT_SAMP)) return;
    const double period = 1000.0 * pas->pit[0].reload / PAS_ClockHz();
    double wait = (PAS_DirectPeriod() + 1) * period - (double)(PIC_FullIndex() - pas->c0_start);
    if (wait < period * 0.01) wait += period; /* rounding, the period that has just ended */
    PIC_AddEvent(PAS_SampleEvent, (float)wait);
}

/* The next sample is of the other side */
static void PAS_DirectSide(void) {
    if (pas->pcm_ctrl & PCM_MONO) return;
    pas->stereo_lr = !pas->stereo_lr;
    pas->irq_stat = (uint8_t)((pas->irq_stat & 0xdf) | (pas->stereo_lr ? 0x20 : 0x00));
}

/* 8 bit: F88h is the sample. 16 bit: F88h is the low byte, the write of the high byte to F89h plays it. */
static void PAS_DirectWrite(bool high, uint8_t val) {
    if (!PAS_Direct() || !(pas->pcm_ctrl & PCM_OUTPUT)) return;
    uint16_t v;
    if (pas->sys_conf[1] & SC2_16BIT) {
        if (!high) { pas->direct_low = val; return; }
        v = (uint16_t)(pas->direct_low | (val << 8));
        if (pas->sys_conf[1] & SC2_12BIT) v &= 0xfff0;
    }
    else {
        if (high) return;
        v = (uint16_t)((val ^ 0x80) << 8);
    }
    if (pas->sys_conf[1] & SC2_MSBINV) v ^= 0x8000;

    if ((pas->pcm_ctrl & PCM_MONO) || !pas->stereo_lr) pas->direct_l = v;
    if ((pas->pcm_ctrl & PCM_MONO) || pas->stereo_lr) pas->direct_r = v;
    PAS_DirectSide();
    if (pas->direct.size() < 65536) pas->direct.push_back({ (double)PIC_FullIndex(), pas->direct_l, pas->direct_r });
}

/* The input a tenth of a millisecond ago: what is newer may not be there yet, the mixer works in whole samples */
static uint16_t PAS_DirectInput(unsigned int side) {
    double back = (pas->direct_time - ((double)PIC_FullIndex() - 0.1)) * DIRECT_RATE / 1000.0;
    if (back < 0) back = 0;
    if (back > 254) back = 254;
    const unsigned int i = (unsigned int)back;
    const int newer = pas->direct_in[(uint8_t)(pas->direct_in_pos - i)][side], older = pas->direct_in[(uint8_t)(pas->direct_in_pos - i - 1)][side];
    return (uint16_t)(int16_t)floor(newer + (older - newer) * (back - i) + 0.5);
}

static uint8_t PAS_DirectRead(bool high) {
    if (!PAS_Direct() || (pas->pcm_ctrl & PCM_OUTPUT)) return 0xff;
    const bool wide = (pas->sys_conf[1] & SC2_16BIT) != 0;
    if (high) return wide ? pas->direct_high : 0xff;
    PAS_Sync();
    uint16_t v = (pas->pcm_ctrl & PCM_MONO) ? (uint16_t)(((int16_t)PAS_DirectInput(0) + (int16_t)PAS_DirectInput(1)) / 2) : PAS_DirectInput(pas->stereo_lr ? 1 : 0);
    if (pas->sys_conf[1] & SC2_MSBINV) v ^= 0x8000;
    PAS_DirectSide();
    if (!wide) return (uint8_t)((v >> 8) ^ 0x80);
    if (pas->sys_conf[1] & SC2_12BIT) v &= 0xfff0;
    pas->direct_high = (uint8_t)(v >> 8);
    return (uint8_t)v;
}

/* The time of the first of n frames. The mixer asks for up to a millisecond at a time. */
static double PAS_DirectStart(Bitu n) {
    const double len = n * 1000.0 / DIRECT_RATE, now = (double)PIC_FullIndex(), end = pas->direct_time + len;
    return (end > now || end < now - 2.0) ? now - len - 0.05 : pas->direct_time;
}

/* n frames of what was written, every frame is the average over its time */
static void PAS_DirectPlay(int16_t (*buf)[2], Bitu n) {
    const double step = 1000.0 / DIRECT_RATE;
    double t = PAS_DirectStart(n);

    for (Bitu i = 0; i < n; i++) {
        const double end = t + step;
        double l = 0, r = 0;
        while (!pas->direct.empty() && pas->direct.front().time < end) {
            const PAS_State::DirectSample &d = pas->direct.front();
            if (d.time > t) {
                l += (int16_t)pas->pcm_l * (d.time - t);
                r += (int16_t)pas->pcm_r * (d.time - t);
                t = d.time;
            }
            pas->pcm_l = d.l;
            pas->pcm_r = d.r;
            pas->direct.pop_front();
        }
        buf[i][0] = (int16_t)((l + (int16_t)pas->pcm_l * (end - t)) / step);
        buf[i][1] = (int16_t)((r + (int16_t)pas->pcm_r * (end - t)) / step);
        t = end;
    }
    pas->direct_time = t;
}

/* what this card can record from the other channels of the mixer */
static void PAS_EnableTaps(bool on) {
    pas->tap_fm.Enable(on);
    pas->tap_cd.Enable(on);
    pas->tap_spk.Enable(on);
    pas->tap_sb.Enable(on && pas->type == PAS_16);
}

/* The PCM channel runs at the timer 0 rate and its callback clocks the card, so the
 * channel only exists while the card is actually fetching samples. */
static void PAS_UpdateChannel(void) {
    if (PAS_Direct()) {
        PAS_EnableTaps(!(pas->pcm_ctrl & PCM_OUTPUT));
        pas->chan->SetFreq(DIRECT_RATE);
        pas->chan->Enable(true);
        PAS_DirectTimer();
        return;
    }
    pas->direct.clear();
    pas->direct_l = pas->pcm_l;
    pas->direct_r = pas->pcm_r;
    if (!PAS_Running()) {
        pas->chan->Enable(false);
        PAS_EnableTaps(false);
        return;
    }

    double rate = PAS_ClockHz() / pas->pit[0].reload;
    if (PAS_CompatStereo()) rate /= 2;
    /* The real card tops out at 88.2 kHz; the cap only guards the mixer
     * against a driver probing tiny divisors with PCM left running. */
    if (rate > 200000.0) rate = 200000.0;
    pas->chan->SetFreq((Bitu)(rate * 1000.0 + 0.5), 1000);
    pas->chan->Enable(true);
}

static void PAS_UpdateFilter(void) {
    Bitu cutoff;
    switch (pas->audiofilt & 0x1f) {
        case 0x01: cutoff = 17897; break;
        case 0x02: cutoff = 15909; break;
        case 0x09: cutoff = 11931; break;
        case 0x11: cutoff = 8948; break;
        case 0x19: cutoff = 5965; break;
        case 0x04: cutoff = 2982; break;
        default:   cutoff = 0; break;
    }
    pas->chan->SetLowpassFreq(cutoff, 2);
}

static uint16_t PAS_DmaRead(void) {
    if (!(pas->pcm_ctrl & PCM_DMA_ENA) || !pas->dma_chan || pas->dma_chan->masked) return 0;
    uint8_t buf[2] = { 0, 0 };
    if (pas->dma_chan->Read(1, buf) != 1) return 0;
    return (uint16_t)(buf[0] | (buf[1] << 8));
}

/* One 8-bit sample. On a 16-bit channel one DMA word carries two samples. */
static uint16_t PAS_ReadSample8(void) {
    if (pas->dma >= 5 && pas->dma8_ff) {
        pas->dma8_dat >>= 8;
    }
    else {
        pas->dma8_dat = PAS_DmaRead();
        pas->ticks++;
    }
    if (pas->dma >= 5) pas->dma8_ff = !pas->dma8_ff;
    return (uint16_t)(((pas->dma8_dat & 0xff) ^ 0x80) << 8);
}

static uint16_t PAS_ReadSample(void) {
    uint16_t r;
    if (pas->sys_conf[1] & SC2_16BIT) {
        if (pas->dma >= 5) {
            r = PAS_DmaRead();
            pas->ticks += 1;
        }
        else {
            r = PAS_DmaRead();
            r |= (uint16_t)(PAS_DmaRead() << 8);
            pas->ticks += 2;
        }
        if (pas->sys_conf[1] & SC2_12BIT) r &= 0xfff0;
    }
    else {
        r = PAS_ReadSample8();
    }
    if (pas->sys_conf[1] & SC2_MSBINV) r ^= 0x8000;
    return r;
}

/* Programs that play without bit 4 of F8Ah are left alone: only a DMA channel that is set up to write to memory records. */
static bool PAS_Recording(void) {
    return !(pas->pcm_ctrl & PCM_OUTPUT) && pas->dma_chan && pas->dma_chan->transfer_mode == DMAT_WRITE;
}

static void PAS_DmaWrite(uint16_t v) {
    uint8_t buf[2] = { (uint8_t)v, (uint8_t)(v >> 8) };
    if ((pas->pcm_ctrl & PCM_DMA_ENA) && !pas->dma_chan->masked) pas->dma_chan->Write(1, buf);
    pas->ticks++;
}

/* the reverse of PAS_ReadSample */
static void PAS_WriteSample(int16_t sample) {
    uint16_t v = (uint16_t)sample;
    if (pas->sys_conf[1] & SC2_MSBINV) v ^= 0x8000;
    if (pas->sys_conf[1] & SC2_16BIT) {
        if (pas->sys_conf[1] & SC2_12BIT) v &= 0xfff0;
        PAS_DmaWrite(v);
        if (pas->dma < 5) PAS_DmaWrite(v >> 8);
    }
    else {
        const uint16_t b = (uint16_t)((v >> 8) ^ 0x80);
        if (pas->dma < 5) {
            PAS_DmaWrite(b);
        }
        else if (!pas->dma8_ff) { /* two samples in a DMA word */
            pas->dma8_dat = b;
            pas->dma8_ff = true;
        }
        else {
            PAS_DmaWrite((uint16_t)(pas->dma8_dat | (b << 8)));
            pas->dma8_ff = false;
        }
    }
}

/* Counter 1 counts DMA transfers; each time it runs out the buffer interrupt fires. */
static void PAS_ClockCounter1(void) {
    PasCounter &c = pas->pit[1];
    if (!(pas->audiofilt & FILT_GATE1)) return;
    if (--c.count != 0) return;
    c.count = c.reload;
    if ((pas->pcm_ctrl & PCM_ENA) && (pas->irq_ena & INT_PCM)) {
        pas->irq_stat |= INT_PCM;
        PAS_RaiseIRQ();
    }
}

static void PAS_UpdateMidiIRQ(void);

/* One timer 0 output edge. in: the input when recording, else NULL */
static void PAS_Tick(const int16_t *in) {
    const bool readable = pas->dma_chan && !pas->dma_chan->masked;
    if (!readable && pas->type != PAS_ORIGINAL) return;
    if (pas->type != PAS_ORIGINAL) PAS_UpdateMidiIRQ();

    pas->ticks = 0;
    if (in) {
        pas->pcm_l = pas->pcm_r = 0;
        if (pas->pcm_ctrl & PCM_MONO) {
            PAS_WriteSample((int16_t)(((int)in[0] + in[1]) / 2));
        }
        else if (pas->sys_conf[0] & 0x02) {
            PAS_WriteSample(in[0]);
            PAS_WriteSample(in[1]);
        }
        else {
            PAS_WriteSample(in[pas->stereo_lr ? 1 : 0]);
            pas->stereo_lr = !pas->stereo_lr;
            pas->irq_stat = (uint8_t)((pas->irq_stat & 0xdf) | (pas->stereo_lr ? 0x20 : 0x00));
        }
    }
    else if (pas->pcm_ctrl & PCM_MONO) {
        pas->pcm_l = pas->pcm_r = PAS_ReadSample();
    }
    else if (pas->sys_conf[0] & 0x02) {
        pas->pcm_l = PAS_ReadSample();
        pas->pcm_r = PAS_ReadSample();
    }
    else {
        const uint16_t s = PAS_ReadSample();
        if (pas->stereo_lr) pas->pcm_r = s;
        else pas->pcm_l = s;
        pas->stereo_lr = !pas->stereo_lr;
        pas->irq_stat = (uint8_t)((pas->irq_stat & 0xdf) | (pas->stereo_lr ? 0x20 : 0x00));
    }
    if (!readable) pas->pcm_l = pas->pcm_r = 0;

    for (unsigned int i = 0; i < pas->ticks; i++) PAS_ClockCounter1();

    pas->irq_stat |= INT_SAMP;
    if (pas->irq_ena & INT_SAMP) PAS_RaiseIRQ();
}

/* what the A/D converter hears: n frames (up to 512) */
static void PAS_RecordInput(int16_t (*in)[2], Bitu n, double rate) {
    float sum[512][2], t[512][2];

    REC_GenerateInput(pas->rec_in, &in[0][0], (unsigned int)n, rate);
    for (unsigned int side = 0; side < 2; side++) {
        const float line = PAS_InputLevel(MV_EXT_L, LMC835_EXT_L, side), mic = PAS_InputLevel(MV_MIC_L, LMC835_MIC_L, side);
        for (Bitu i = 0; i < n; i++) sum[i][side] = (float)in[i][side] * (line > mic ? line : mic);
    }

    const MixerChannel *cd = MIXER_FindChannel("CDAUDIO"); /* the scale of this one is the volume of the drive */
    const struct { MixerTap &tap; unsigned int mv, lmc; float scale[2]; } from[4] = {
        { pas->tap_fm, MV_FM_L, LMC835_FM_L, { pas->fm_scale, pas->fm_scale } },
        { pas->tap_cd, MV_INT_L, LMC835_INT_L, { cd ? cd->scale[0] : 0.0f, cd ? cd->scale[1] : 0.0f } },
        { pas->tap_spk, MV_SPK_L, LMC835_SPK_L, { 1.0f, 1.0f } },
        { pas->tap_sb, MV_SB_L, 0, { 1.0f, 1.0f } }
    };
    for (const auto &f : from) {
        const float l = f.scale[0] * PAS_InputLevel(f.mv, f.lmc, 0), r = f.scale[1] * PAS_InputLevel(f.mv, f.lmc, 1);
        if (l == 0.0f && r == 0.0f) continue;
        f.tap.Read(t, n, rate);
        for (Bitu i = 0; i < n; i++) { sum[i][0] += t[i][0] * l; sum[i][1] += t[i][1] * r; }
    }
    for (Bitu i = 0; i < n; i++) for (unsigned int side = 0; side < 2; side++) {
        const float v = floorf(sum[i][side] + 0.5f);
        in[i][side] = v > 32767.0f ? 32767 : v < -32768.0f ? -32768 : (int16_t)v;
    }
}

static void PAS_DirectCallBack(Bitu len) {
    int16_t buf[512][2];

    while (len > 0) {
        const Bitu n = len < 512 ? len : 512;
        if (pas->pcm_ctrl & PCM_OUTPUT) {
            PAS_DirectPlay(buf, n);
            if (!(pas->audiofilt & FILT_UNMUTE)) memset(buf, 0, n * sizeof(buf[0]));
        }
        else {
            PAS_RecordInput(buf, n, DIRECT_RATE);
            pas->direct_time = PAS_DirectStart(n) + n * 1000.0 / DIRECT_RATE;
            for (Bitu i = 0; i < n; i++) {
                pas->direct_in_pos++;
                pas->direct_in[pas->direct_in_pos][0] = buf[i][0];
                pas->direct_in[pas->direct_in_pos][1] = buf[i][1];
            }
            memset(buf, 0, n * sizeof(buf[0]));
        }
        pas->chan->AddSamples_s16(n, &buf[0][0]);
        len -= n;
    }
}

static void PAS_CallBack(Bitu len) {
    if (PAS_Direct()) { PAS_DirectCallBack(len); return; }

    int16_t buf[512][2], in[512][2];
    const unsigned int ticks_per_frame = PAS_CompatStereo() ? 2 : 1;

    while (len > 0) {
        const Bitu n = len < 512 ? len : 512;
        const bool rec = PAS_Running() && PAS_Recording();
        PAS_EnableTaps(rec);
        if (rec) PAS_RecordInput(in, n, PAS_ClockHz() / pas->pit[0].reload / ticks_per_frame);
        for (Bitu i = 0; i < n; i++) {
            if (PAS_Running())
                for (unsigned int t = 0; t < ticks_per_frame; t++) PAS_Tick(rec ? in[i] : nullptr);
            const bool on = (pas->audiofilt & FILT_UNMUTE) != 0;
            buf[i][0] = on ? (int16_t)pas->pcm_l : 0;
            buf[i][1] = on ? (int16_t)pas->pcm_r : 0;
        }
        pas->chan->AddSamples_s16(n, &buf[0][0]);
        len -= n;
    }
}

static void PAS_DMA_CallBack(DmaChannel * /*chan*/, DMAEvent event) {
    /* a guest polling the DMA counter wants the transfer up to now */
    if (event == DMA_READ_COUNTER) PAS_Sync();
}

static void PAS_SetDMA(int dma) {
    if (pas->dma_chan && pas->dma_chan->callback == PAS_DMA_CallBack) pas->dma_chan->Register_Callback(nullptr);
    pas->dma = dma;
    pas->dma_chan = (dma == 4) ? nullptr : GetDMAChannel((uint8_t)dma);
    if (pas->dma_chan) pas->dma_chan->Register_Callback(PAS_DMA_CallBack);
}

static void PAS_ResetPCM(void) {
    pas->pcm_ctrl = 0;
    pas->stereo_lr = false;
    pas->irq_stat &= 0xd7;
    if (!pas->irq_stat) PAS_LowerIRQ();
}

/* ---- 8253 at base+1000h ------------------------------------------------------ */

static uint16_t PAS_CounterValue(unsigned int n) {
    const PasCounter &c = pas->pit[n];
    if (n == 1) return (uint16_t)c.count;
    if (n == 0 && (pas->audiofilt & FILT_GATE0)) {
        const double elapsed = (double)(PIC_FullIndex() - pas->c0_start) * PAS_ClockHz() / 1000.0;
        return (uint16_t)(c.reload - (uint32_t)fmod(elapsed, (double)c.reload));
    }
    return (uint16_t)c.reload;
}

static void PAS_CounterLoaded(unsigned int n) {
    PasCounter &c = pas->pit[n];
    if (n == 1) c.count = c.reload;
    if (n == 0) {
        pas->c0_start = PIC_FullIndex();
        pas->direct_tick = 0;
        PAS_UpdateChannel();
    }
}

static Bitu PAS_PITRead(unsigned int n) {
    PAS_Sync();
    PasCounter &c = pas->pit[n];
    if (!c.latched) c.latch = PAS_CounterValue(n);

    uint8_t ret;
    switch (c.rw) {
        case 1: ret = c.latch & 0xff; c.latched = false; break;
        case 2: ret = c.latch >> 8; c.latched = false; break;
        default:
            ret = c.read_hi ? (c.latch >> 8) : (c.latch & 0xff);
            if (c.read_hi) c.latched = false;
            c.read_hi = !c.read_hi;
            break;
    }
    return ret;
}

static void PAS_PITWrite(unsigned int n, uint8_t val) {
    PAS_Sync();
    PasCounter &c = pas->pit[n];
    switch (c.rw) {
        case 1: c.reload = val; break;
        case 2: c.reload = (uint32_t)val << 8; break;
        default:
            if (!c.write_hi) { c.wlow = val; c.write_hi = true; return; }
            c.reload = c.wlow | ((uint32_t)val << 8);
            c.write_hi = false;
            break;
    }
    if (c.reload == 0) c.reload = 0x10000;
    PAS_CounterLoaded(n);
}

static void PAS_PITControl(uint8_t val) {
    const unsigned int n = val >> 6;
    if (n == 3) return; /* 8254 read-back: not on the PAS's 8253 */
    PAS_Sync();
    PasCounter &c = pas->pit[n];
    const uint8_t rw = (val >> 4) & 3;
    if (rw == 0) { /* counter latch */
        c.latch = PAS_CounterValue(n);
        c.latched = true;
        c.read_hi = false;
        return;
    }
    c.rw = rw;
    c.mode = (val >> 1) & 7;
    if (c.mode > 5) c.mode -= 4;
    c.write_hi = c.read_hi = c.latched = false;
    PAS_UpdateChannel();
}

/* ---- MIDI --------------------------------------------------------------------- */

static void PAS_UpdateMidiIRQ(void) {
    if ((pas->midi_uart_out && (pas->midi_stat & 0x18)) || (pas->midi_uart_in && (pas->midi_stat & 0x04))) {
        pas->irq_stat |= INT_MIDI;
        if (pas->irq_ena & INT_MIDI) PAS_RaiseIRQ();
    }
}

static void PAS_YM3802TimerEvent(Bitu /*val*/) {
    if (!pas || !pas->ym_gen_timer) return;
    PIC_AddEvent(PAS_YM3802TimerEvent, pas->ym_gen_timer * 0.008);
    if (pas->ym_reg[2][0] & 0x80) {
        pas->irq_stat |= INT_MIDI;
        pas->ym_ivr |= 0x0e;
        pas->ym_isr |= 0x80;
        if (pas->irq_ena & INT_MIDI) PAS_RaiseIRQ();
    }
}

/* YM3802 registers 4-7 are banked by RGR bits 0-3; ym_reg[0..3] hold registers 4..7. */
static Bitu PAS_YM3802Read(unsigned int off) {
    switch (off) {
        case 0x1400: return pas->ym_ivr | (pas->ym_isr ? 0 : 0x10);
        case 0x1401: return pas->ym_rgr;
        case 0x1402: return pas->ym_isr;
        case 0x1800: return (pas->ym_idx == 5) ? 0xc0 : pas->ym_reg[0][pas->ym_idx]; /* TX FIFO empty */
        case 0x1801: return pas->ym_reg[1][pas->ym_idx];
        case 0x1802: return (pas->ym_idx == 3) ? 0x00 : pas->ym_reg[2][pas->ym_idx]; /* no MIDI input */
        case 0x1803: return pas->ym_reg[3][pas->ym_idx];
    }
    return 0xff;
}

static void PAS_YM3802Write(unsigned int off, uint8_t val) {
    const unsigned int i = pas->ym_idx;
    switch (off) {
        case 0x1401: {
            const uint8_t old = pas->ym_rgr;
            pas->ym_rgr = val;
            pas->ym_idx = val & 0x0f;
            if (old == 0x80 && val == 0x00) { /* reset */
                PIC_RemoveEvents(PAS_YM3802TimerEvent);
                pas->irq_stat &= 0xef;
                pas->ym_ivr = pas->ym_isr = 0;
                pas->ym_gen_timer = 0;
                memset(pas->ym_reg, 0, sizeof(pas->ym_reg));
            }
            break;
        }
        case 0x1403: /* ICR */
            pas->ym_ivr = pas->ym_reg[0][0] & 0xe0;
            pas->ym_isr &= (uint8_t)~val;
            if (!pas->ym_isr) pas->irq_stat &= 0x0f;
            if (!(pas->irq_stat & 0x0f) && !pas->ym_isr) PAS_LowerIRQ();
            break;
        case 0x1800:
            pas->ym_reg[0][i] = val;
            if (i == 0) pas->ym_ivr = (uint8_t)((val & 0xe0) | (pas->ym_ivr & 0x1f));
            if (i == 8) pas->ym_gen_timer = (uint16_t)((pas->ym_gen_timer & 0x3f00) | val);
            break;
        case 0x1801:
            pas->ym_reg[1][i] = val;
            if (i == 8) {
                pas->ym_gen_timer = (uint16_t)((pas->ym_gen_timer & 0x00ff) | ((val & 0x3f) << 8));
                PIC_RemoveEvents(PAS_YM3802TimerEvent);
                if ((val & 0x80) && pas->ym_gen_timer) PIC_AddEvent(PAS_YM3802TimerEvent, pas->ym_gen_timer * 0.008);
            }
            break;
        case 0x1802:
            pas->ym_reg[2][i] = val;
            if (i == 5 && (pas->ym_reg[1][5] & 0x01)) MIDI_RawOutByte(val);
            break;
        case 0x1803:
            pas->ym_reg[3][i] = val;
            break;
    }
}

/* ---- board registers ---------------------------------------------------------- */

static Bitu PAS_Read(Bitu port, Bitu iolen);
static void PAS_Write(Bitu port, Bitu val, Bitu iolen);

static void PAS_InstallPorts(bool on) {
    for (unsigned int k = 0; k < 64; k++) {
        pas->rd[k].Uninstall();
        pas->wr[k].Uninstall();
    }
    if (!on) return;
    /* base+0 is the OPL (adlib.cpp), and on the original PAS so is base+400h */
    for (unsigned int k = (pas->type == PAS_ORIGINAL) ? 2 : 1; k < 64; k++) {
        pas->rd[k].Install(pas->base + k * 0x400, PAS_Read, IO_MB, 4);
        pas->wr[k].Install(pas->base + k * 0x400, PAS_Write, IO_MB, 4);
    }
}

static void PAS_ApplySBCompat(void) {
    SB_PAS_SetCompat((pas->compat & 0x02) != 0, pas->sb_base, pas->sb_irq, pas->sb_dma);
}

/* 86Box pas16_reset_regs */
static void PAS_ResetRegs(void) {
    PAS_Sync();
    PAS_LowerIRQ();
    pas->sys_conf[0] &= 0xfd;
    pas->sys_conf[1] = pas->sys_conf[2] = 0;
    pas->prescale_div = 0;
    pas->audiofilt = 0;
    PAS_ResetPCM();
    pas->dma8_ff = false;
    pas->irq_ena = pas->irq_stat = 0;
    PAS_ResetMixer();
    PAS_UpdateFilter();
    PAS_UpdateChannel();
}

static int PAS_IRQConvert(unsigned int code) {
    if (code == 0) return -1;
    if (code <= 6) return (int)code + 1;
    if (code <= 9) return (int)code + 3;
    if (code <= 0x0b) return (int)code + 4; /* 14, 15: there is no code for 13 */
    return -1;
}

static Bitu PAS_Read(Bitu port, Bitu /*iolen*/) {
    const unsigned int off = (unsigned int)((port - pas->base) & 0xffff);
    const bool orig = pas->type == PAS_ORIGINAL;

    switch (off) {
        case 0x0800: return (pas->type == PAS_16) ? pas->audio_mixer : 0xff;
        case 0x0801: PAS_Sync(); PAS_DirectStatus(); return PAS_Direct() ? pas->irq_stat : (pas->irq_stat & 0xdf);
        case 0x0802: return pas->audiofilt;
        case 0x0803: return orig ? pas->irq_ena : (pas->irq_ena | 0x20); /* board revision bits read-only */
        case 0x0c00: case 0x0c01: return PAS_DirectRead(off & 1);
        case 0x0c02: return pas->pcm_ctrl;

        case 0x1000: case 0x1001: case 0x1002: return PAS_PITRead(off & 3);

        case 0x2401: return 0x00; /* board revision */
        case 0x4000: return pas->timeout_count;
        case 0x4001: return pas->timeout_status;
        case 0x7c01: return pas->enhancedscsi & ~0x01;
        case 0xbc00: return pas->waitstates;
        case 0xbc02: return pas->prescale_div;
        /* operation mode: bits 1-0 CD interface (3 = SCSI), bit 2 stereo FM, bit 3 16-bit */
        case 0xec03: return (pas->type == PAS_16) ? 0x0f : 0x07;
        case 0xfc00: return (pas->type == PAS_16) ? 0x0c : 0x01; /* board model */
        case 0xfc03: return (pas->type == PAS_16) ? 0x31 : 0x11; /* master mode: AT bus, XT/AT timing */
    }

    if (orig) {
        if ((off >= 0x1400 && off <= 0x1402) || (off >= 0x1800 && off <= 0x1803)) return PAS_YM3802Read(off);
        return 0xff;
    }

    switch (off) {
        case 0x1401: case 0x1403: return pas->midi_ctrl;
        case 0x1402: case 0x1802: {
            uint8_t ret = 0;
            if (pas->midi_uart_in) {
                /* loopback test: the driver writes AAh and reads it back */
                if (pas->midi_data == 0xaa && (pas->midi_ctrl & 0x04)) ret = pas->midi_data;
                pas->midi_stat &= ~0x04;
                PAS_UpdateMidiIRQ();
            }
            return ret;
        }
        case 0x1800: return pas->midi_stat;
        case 0x1801: return pas->fifo_stat;

        case 0x8000: case 0x8001: case 0x8002: case 0x8003: return pas->sys_conf[off & 3];
        case 0xf000: case 0xf001: case 0xf002: case 0xf003: return pas->io_conf[off & 3];

        case 0xf400: return (pas->compat & 0xf3) | (SB_PAS_IRQPending() ? 0x04 : 0x00);
        case 0xf401: return pas->compat_base;
        case 0xf802: return pas->sb_irqdma;
    }
    return 0xff;
}

static void PAS_Write(Bitu port, Bitu val_, Bitu /*iolen*/) {
    const unsigned int off = (unsigned int)((port - pas->base) & 0xffff);
    const uint8_t val = (uint8_t)val_;
    const bool orig = pas->type == PAS_ORIGINAL;

    switch (off) {
        case 0x0403:
            if (pas->type == PAS_16) PAS_MV508Write(val);
            return;
        case 0x0800:
            if (pas->type != PAS_16) {
                PAS_SerialMixerWrite(val);
            }
            else if (!(val & 0x01)) {
                PAS_Sync();
                pas->audio_mixer = val;
                PAS_ResetPCM();
                PAS_UpdateChannel();
            }
            return;
        case 0x0801:
            PAS_Sync();
            pas->irq_stat &= (uint8_t)~val;
            if (val & INT_SAMP) pas->direct_tick = PAS_DirectPeriod();
            if (orig || !(pas->irq_stat & 0x1f)) PAS_LowerIRQ();
            return;
        case 0x0802:
            PAS_Sync();
            if (orig && (val & FILT_UNMUTE) && !(pas->audiofilt & FILT_UNMUTE)) pas->irq_ena = pas->irq_stat = 0;
            if ((val & FILT_GATE0) && !(pas->audiofilt & FILT_GATE0)) {
                pas->c0_start = PIC_FullIndex();
                pas->direct_tick = 0;
            }
            if ((val & FILT_GATE1) && !(pas->audiofilt & FILT_GATE1)) pas->pit[1].count = pas->pit[1].reload;
            pas->stereo_lr = false;
            pas->dma8_ff = false;
            pas->audiofilt = val;
            PAS_UpdateFilter();
            PAS_UpdateChannel();
            return;
        case 0x0803:
            PAS_Sync();
            pas->irq_ena = val & 0x1f;
            pas->irq_stat &= (uint8_t)((val & 0x1f) | 0xe0);
            if (!(pas->irq_stat & 0x1f)) PAS_LowerIRQ();
            PAS_DirectTimer();
            return;
        case 0x0c00: case 0x0c01:
            PAS_DirectWrite(off & 1, val);
            return;
        case 0x0c02:
            PAS_Sync();
            if ((val & PCM_ENA) && !(pas->pcm_ctrl & PCM_ENA)) {
                pas->stereo_lr = false;
                pas->irq_stat &= 0xd7;
                pas->dma8_ff = false; /* 8-bit samples on a 16-bit channel */
            }
            pas->pcm_ctrl = val;
            PAS_UpdateChannel();
            return;

        case 0x1000: case 0x1001: case 0x1002: PAS_PITWrite(off & 3, val); return;
        case 0x1003: PAS_PITControl(val); return;

        case 0x4000: pas->timeout_count = val; return;
        case 0x4001: pas->timeout_status = val & 0x7f; return;
        case 0x7c01: pas->enhancedscsi = val; return;
        case 0xbc00: pas->waitstates = val; return;
        case 0xbc02:
            PAS_Sync();
            pas->prescale_div = val;
            PAS_UpdateChannel();
            return;
    }

    if (orig) {
        if ((off >= 0x1401 && off <= 0x1403) || (off >= 0x1800 && off <= 0x1803)) PAS_YM3802Write(off, val);
        return;
    }

    switch (off) {
        case 0x1401: case 0x1403:
            pas->midi_ctrl = val;
            if ((val & 0x60) == 0x60) pas->midi_uart_out = pas->midi_uart_in = false;
            else if ((val & 0x1c) == 0x04) pas->midi_uart_in = true;
            else pas->midi_uart_out = true;
            PAS_UpdateMidiIRQ();
            return;
        case 0x1402: case 0x1802:
            pas->midi_data = val;
            if (pas->midi_uart_out) MIDI_RawOutByte(val);
            return;
        case 0x1800:
            pas->midi_stat = val;
            PAS_UpdateMidiIRQ();
            return;
        case 0x1801:
            pas->fifo_stat = val;
            return;

        case 0x8000:
            PAS_Sync();
            if ((val & 0xc0) && !(pas->sys_conf[0] & 0xc0)) {
                /* board reset: also where a base written to 9A01h takes effect */
                PAS_ResetRegs();
                PAS_InstallPorts(false);
                pas->base = pas->new_base;
                PAS_InstallPorts(true);
                pas->sys_conf[0] = 0;
            }
            else {
                pas->sys_conf[0] = val;
            }
            PAS_UpdateChannel();
            return;
        case 0x8001: PAS_Sync(); pas->sys_conf[1] = val; return;
        case 0x8002: PAS_Sync(); pas->sys_conf[2] = val; PAS_UpdateChannel(); return;
        case 0x8003: pas->sys_conf[3] = val; return;

        case 0xf000: pas->io_conf[0] = val; return; /* bit 6 joystick enable: DOSBox-X's joystick stays put */
        case 0xf001:
            PAS_Sync();
            pas->io_conf[1] = val;
            PAS_SetDMA(pas_dmas[val & 7]);
            return;
        case 0xf002:
            pas->io_conf[2] = val;
            PAS_LowerIRQ();
            pas->irq = PAS_IRQConvert(val & 0x0f);
            return;
        case 0xf003: pas->io_conf[3] = val; return;

        case 0xf400: /* bit 1 SB emulation, bit 0 MPU-401 emulation (DOSBox-X's [midi] MPU stays put) */
            pas->compat = val & 0xf3;
            PAS_ApplySBCompat();
            return;
        case 0xf401:
            pas->compat_base = val;
            pas->sb_base = 0x200 | ((val & 0x0f) << 4);
            PAS_ApplySBCompat();
            return;
        case 0xf802: {
            pas->sb_irqdma = val;
            const int irq = pas_sb_irqs[(val >> 3) & 7];
            pas->sb_irq = irq ? (Bitu)irq : 0xff;
            pas->sb_dma = (val >> 6) & 3;
            PAS_ApplySBCompat();
            return;
        }
    }
}

/* 9A01h: master address pointer, shared by every PAS in the machine. Write the board
 * ID (BCh for the first board), then the new base >> 2. */
static void PAS_Write9A01(Bitu /*port*/, Bitu val, Bitu /*iolen*/) {
    if (pas->master_ff && pas->board_id == 0xbc)
        pas->new_base = (val & 0xff) << 2;
    else if (!pas->master_ff)
        pas->board_id = (uint8_t)val;
    pas->master_ff = !pas->master_ff;
}

/* ---- init --------------------------------------------------------------------- */

static int pas_def_irq = -1, pas_def_dma = -1;

void PAS_SetDefaults(int irq, int dma) {
    pas_def_irq = irq;
    pas_def_dma = dma;
}

/* the recording source can change at any time */
static void PAS_OnPropChange(Section *sec) {
    if (pas) pas->rec_in.source = MIC_SourceFromString(static_cast<Section_prop*>(sec)->Get_string("recording source"));
}

/* irq/dma are the [sblaster] values: the original PAS's jumpered native IRQ/DMA, or
 * the Sound Blaster emulation's starting IRQ/DMA on the PAS Plus/16. */
void PAS_Init(unsigned int type, Bitu sb_base, Bitu irq, Bitu dma, bool use_mixer) {
    PAS_BuildLMC835Tables();

    pas = new PAS_State();
    pas->type = type;
    pas->use_mixer = use_mixer;

    Section *section = control->GetSection("sblaster");
    static bool prop_handler = false;
    if (!prop_handler) section->onpropchange.push_back(&PAS_OnPropChange);
    prop_handler = true;
    PAS_OnPropChange(section);

    pas->chan = pas->mixobj.Install(PAS_CallBack, 22050, "PAS");
    pas->chan->Enable(false);
    if (MixerChannel *fm = MIXER_FindChannel("FM")) pas->fm_scale = fm->scale[0];

    if (type == PAS_ORIGINAL) {
        pas->irq = (irq == 0xff) ? -1 : (int)irq;
        PAS_SetDMA((dma == 0xff) ? 4 : (int)dma);
        /* Power up with the FM split off, so AdLib-only software is not
         * left-only without MVSOUND.SYS. The real board's reset state is unverified. */
        pas->audio_mixer = SM_FM_MONO;
    }
    else {
        /* 86Box defaults; MVSOUND.SYS reprograms them through F389h/F38Ah */
        const int def_irq = pas_def_irq >= 0 ? pas_def_irq : ((type == PAS_16) ? 10 : 5);
        const int def_dma = pas_def_dma >= 0 ? pas_def_dma : 3;
        for (uint8_t i = 1; i <= 0x0b; i++) if (PAS_IRQConvert(i) == (def_irq == 9 ? 2 : def_irq)) pas->io_conf[2] = i;
        for (uint8_t i = 0; i < 8; i++) if (pas_dmas[i] == def_dma) pas->io_conf[1] = i;
        pas->irq = PAS_IRQConvert(pas->io_conf[2]);
        PAS_SetDMA(pas_dmas[pas->io_conf[1]]);

        pas->sb_base = sb_base;
        pas->sb_irq = irq;
        pas->sb_dma = dma;
        pas->compat = 0x02; /* Sound Blaster emulation on */
        pas->compat_base = (uint8_t)(0x30 | ((sb_base >> 4) & 0x0f)); /* MPU-401 at 330h */
        uint8_t irq_code = 0;
        for (uint8_t i = 1; i < 8; i++) if ((Bitu)pas_sb_irqs[i] == irq) irq_code = i;
        pas->sb_irqdma = (uint8_t)((irq_code << 3) | ((dma & 3) << 6));

        pas->wr_9a01.Install(0x9a01, PAS_Write9A01, IO_MB);
    }

    PAS_ResetRegs();
    PAS_InstallPorts(true);

    LOG(LOG_SB, LOG_NORMAL)("Pro AudioSpectrum%s at %03Xh, IRQ %d, DMA %d",
        type == PAS_16 ? " 16" : (type == PAS_PLUS ? " Plus" : ""), (unsigned int)pas->base, pas->irq, pas->dma);
}

/* ---- for the built-in DOS driver, pasdrv.cpp ---- */

bool PAS_GetCard(PASCard &card) {
    if (!pas) return false;
    card.type = pas->type;
    card.base = (unsigned int)pas->base;
    card.irq = pas->irq;
    card.dma = pas->dma;
    card.sb_irq = (unsigned int)pas->sb_irq;
    card.sb_dma = (unsigned int)pas->sb_dma;
    return true;
}

uint8_t PAS_ReadPort(unsigned int port) {
    return pas ? (uint8_t)PAS_Read(port - 0x388 + pas->base, 1) : 0xff;
}

void PAS_WritePort(unsigned int port, uint8_t val) {
    if (pas) PAS_Write(port - 0x388 + pas->base, val, 1);
}

void PAS_SetSerialSource(unsigned int channel, uint8_t code) {
    if (!pas || channel < 0x01 || channel > 0x0e) return;
    pas->lmc835[LMC835_MODE] = 0; /* 1 dB steps */
    pas->lmc835[channel] = code & 0x7f;
    PAS_ApplyMixer();
}

void PAS_SetSerialVolume(unsigned int reg, uint8_t val) {
    if (!pas || reg > 7) return;
    pas->lmc1982[reg] = val;
    PAS_ApplyMixer();
}

/* adlib.cpp: does 388h drive only the left OPL2 (FM split on, B88h bit 7 clear)? */
bool PAS_FMSplit(void) {
    return pas && pas->type == PAS_ORIGINAL && !(pas->audio_mixer & SM_FM_MONO);
}

void PAS_ShutDown(void) {
    if (!pas) return;
    PIC_RemoveEvents(PAS_YM3802TimerEvent);
    PIC_RemoveEvents(PAS_SampleEvent);
    PAS_LowerIRQ();
    if (pas->dma_chan && pas->dma_chan->callback == PAS_DMA_CallBack) pas->dma_chan->Register_Callback(nullptr);
    if (MixerChannel *fm = MIXER_FindChannel("FM")) fm->SetScale(pas->fm_scale);
    delete pas;
    pas = nullptr;
}

/* ---- save states ---- */

void *PAS_YM3802TimerEvent_PIC_Event = (void*)((uintptr_t)PAS_YM3802TimerEvent); /* for the event table of pic.cpp */
void *PAS_SampleEvent_PIC_Event = (void*)((uintptr_t)PAS_SampleEvent);

namespace {

/* Loaded after the DMA controllers, the mixer and the Sound Blaster (both in "Mixer"), and before the DOS driver and the PIC:
 * the components are in alphabetical order. The PIC's state has the level of the IRQ line and the MIDI timer event. */
class SerializePAS : public SerializeGlobalPOD {
public:
    SerializePAS() : SerializeGlobalPOD("PAS") {}

    bool optional() const override { return true; }

    /* The DMA state has no callback for this card. One that is there belongs to another card on the same channel. */
    void missing() override {
        if (pas && pas->dma_chan && pas->dma_chan->callback == nullptr) PAS_SetDMA(pas->dma);
    }

private:
    static const uint8_t version = 1;

    struct Out {
        std::ostream &f;
        template <class T> void operator()(T &v) {
            const int32_t n = (int32_t)v;
            f.write(reinterpret_cast<const char*>(&n), sizeof(n));
        }
        void real(pic_tickindex_t &v) {
            const double n = (double)v;
            f.write(reinterpret_cast<const char*>(&n), sizeof(n));
        }
        void bytes(void *p, size_t n) { f.write(static_cast<const char*>(p), (std::streamsize)n); }
    };
    struct In {
        std::istream &f;
        template <class T> void operator()(T &v) {
            int32_t n = 0;
            f.read(reinterpret_cast<char*>(&n), sizeof(n));
            v = (T)n;
        }
        void real(pic_tickindex_t &v) {
            double n = 0;
            f.read(reinterpret_cast<char*>(&n), sizeof(n));
            v = (pic_tickindex_t)n;
        }
        void bytes(void *p, size_t n) { f.read(static_cast<char*>(p), (std::streamsize)n); }
    };

    /* the registers, in one direction or the other */
    template <class S> static void state(S &s) {
        PAS_State &p = *pas;

        s(p.base); s(p.new_base); s(p.board_id); s(p.master_ff);
        s(p.audiofilt); s(p.audio_mixer); s(p.irq_stat); s(p.irq_ena); s(p.pcm_ctrl);
        s(p.prescale_div); s(p.waitstates); s(p.enhancedscsi); s(p.timeout_count); s(p.timeout_status);
        s.bytes(p.sys_conf, sizeof(p.sys_conf)); s.bytes(p.io_conf, sizeof(p.io_conf));
        s(p.compat); s(p.compat_base); s(p.sb_irqdma); s(p.sb_base); s(p.sb_irq); s(p.sb_dma);
        s(p.irq); s(p.dma); s(p.stereo_lr); s(p.dma8_ff); s(p.dma8_dat); s(p.pcm_l); s(p.pcm_r);
        for (PasCounter &c : p.pit) {
            s(c.reload); s(c.count); s(c.latch); s(c.mode); s(c.rw); s(c.wlow); s(c.write_hi); s(c.read_hi); s(c.latched);
        }
        s.real(p.c0_start);
        s(p.midi_ctrl); s(p.midi_stat); s(p.midi_data); s(p.fifo_stat); s(p.midi_uart_out); s(p.midi_uart_in);
        s(p.ym_ivr); s(p.ym_rgr); s(p.ym_isr); s(p.ym_idx); s.bytes(p.ym_reg, sizeof(p.ym_reg)); s(p.ym_gen_timer);
        s.bytes(p.lmc1982, sizeof(p.lmc1982)); s.bytes(p.lmc835, sizeof(p.lmc835)); s(p.im_state);
        for (uint16_t &d : p.im_data) s(d);
        s(p.mv_index); s.bytes(p.mv_regs, sizeof(p.mv_regs));
        for (bool &i : p.mv_input) s(i);
    }

    void getBytes(std::ostream &stream) override {
        SerializeGlobalPOD::getBytes(stream);
        const uint8_t head[2] = { version, (uint8_t)(pas ? pas->type : 0) };
        stream.write(reinterpret_cast<const char*>(head), sizeof(head));
        if (!pas) return;
        Out o = { stream };
        state(o);
        bool owner = pas->dma_chan && pas->dma_chan->callback == PAS_DMA_CallBack;
        o(owner);
        pas->chan->SaveState(stream);
    }

    void setBytes(std::istream &stream) override {
        SerializeGlobalPOD::setBytes(stream);
        uint8_t head[2] = { 0, 0 };
        stream.read(reinterpret_cast<char*>(head), sizeof(head));
        if (head[0] != version || head[1] != (pas ? pas->type : 0)) {
            LOG_MSG("Pro AudioSpectrum: the save state is from a machine with another sound card, state not loaded");
            missing();
            return;
        }
        if (!pas) return;

        PAS_InstallPorts(false);
        In i = { stream };
        state(i);
        bool owner = false;
        i(owner);

        /* these are used as indexes or divisors */
        for (PasCounter &c : pas->pit) {
            if (c.reload == 0 || c.reload > 0x10000) c.reload = 0x10000;
            if (c.count == 0 || c.count > 0x10000) c.count = 0x10000;
        }
        pas->ym_idx &= 0x0f;
        pas->mv_index &= 0x7f;
        if (pas->irq < -1 || pas->irq > 15) pas->irq = -1;
        if (pas->dma < 0 || pas->dma > 7) pas->dma = 4;

        PAS_InstallPorts(true);
        if (owner) PAS_SetDMA(pas->dma);
        else pas->dma_chan = (pas->dma == 4) ? nullptr : GetDMAChannel((uint8_t)pas->dma);
        if (pas->type != PAS_ORIGINAL) PAS_ApplySBCompat();

        pas->direct.clear();
        pas->direct_l = pas->pcm_l;
        pas->direct_r = pas->pcm_r;
        pas->direct_tick = PAS_DirectPeriod();

        const bool enabled = pas->chan->enabled;
        pas->chan->LoadState(stream);
        pas->chan->enabled = enabled; /* PAS_UpdateChannel() starts or stops it */
        PAS_UpdateFilter();
        PAS_UpdateChannel();
        PAS_ApplyMixer();
    }
} dummy_pas;

}
