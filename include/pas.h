/*
 * Media Vision Pro AudioSpectrum cards (pas.cpp) and their built-in DOS driver (pasdrv.cpp)
 */

#ifndef DOSBOX_PAS_H
#define DOSBOX_PAS_H

#include <stdint.h>

enum { PAS_ORIGINAL = 1, PAS_PLUS = 2, PAS_16 = 3 };

/* ---- pas.cpp: the card */

struct PASCard {
	unsigned int	type;		/* PAS_ORIGINAL, ... */
	unsigned int	base;		/* 388h */
	int		irq,dma;	/* of the card's own sound, not of its Sound Blaster. -1: none, for the DMA channel 4 */
	unsigned int	sb_irq,sb_dma;
};

bool PAS_GetCard(PASCard &card);			/* false: there is no such card */
/* The IRQ and DMA channel that the Plus and the 16 start with, -1 for the default. For the original card they come with
 * irq= and dma=, as with jumpers. */
void PAS_SetDefaults(int irq,int dma);

/* A register, by its address on a card at 388h. The same as a port access of a program. */
uint8_t PAS_ReadPort(unsigned int port);
void PAS_WritePort(unsigned int port,uint8_t val);
/* The serial mixer chips of the original card and the Plus, without sending the bits through port B88h */
void PAS_SetSerialSource(unsigned int channel,uint8_t code);	/* LMC835: 1-7 left, 8-14 right */
void PAS_SetSerialVolume(unsigned int reg,uint8_t val);		/* LMC1982 */

/* ---- pasdrv.cpp: the DOS driver */

void PASDriver_Init(void);
void PASDriver_Key(uint8_t scancode);			/* INT 9 is done with a key */
void PASDriver_Setup(void);				/* when the DOS kernel starts */

#endif
