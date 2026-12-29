#ifndef DOSBOX_HPET_H
#define DOSBOX_HPET_H

/* the High Precision Event Timer, see hpet.cpp */

#include <stdint.h>

#define HPET_BASE		0xFED00000u
#define HPET_CLOCK_FS		69841279u	/* femtoseconds per tick: 14.31818 MHz */
#define HPET_ID			0x8086A201u	/* Intel, legacy replacement, 64 bits, three timers, revision 1 */

/* the machine has it. Decided when the BIOS starts ([dosbox] hpet) */
extern bool hpet_present;

/* IRQ 0 and IRQ 8 belong to it, not to the PIT and the RTC */
extern bool hpet_legacy;

void HPET_BIOSInit(bool acpi);		/* the BIOS starts, with or without ACPI */
void HPET_PowerOff(void);		/* the machine is reset */

#endif
