#ifndef DOSBOX_APIC_H
#define DOSBOX_APIC_H

/* The local APIC of the CPU and the I/O APIC, see apic.cpp. IOAPIC_Raise() and IOAPIC_Lower() are for pic.cpp and for
 * the HPET, which has pins above 15: the other devices use the functions in pic.h for both kinds of interrupt controllers. */

#include <stdint.h>

#define IOAPIC_BASE		0xFEC00000u
#define IOAPIC_PINS		24u
#define LAPIC_DEFAULT_BASE	0xFEE00000u
#define IOAPIC_ID		1u	/* the CPU has 0 */
#define IOAPIC_PIN_IRQ0		2u	/* where IRQ 0 is, the other ones have the pin with their number */

/* the machine has them. Decided when the BIOS starts ([cpu] enable apic, cputype) */
extern bool apic_present;

void APIC_BIOSInit(void);		/* the BIOS starts: decides apic_present, and leaves them as a BIOS does */
void APIC_PowerOff(void);		/* the machine is reset */

/* the APIC base MSR (1Bh). A write returns false if the CPU has a #GP for it */
uint64_t APIC_GetBase(void);
bool APIC_SetBase(uint64_t v);

/* CPUID leaf 1 has the bit for it: it is there and enabled in the APIC base MSR */
bool APIC_InCPUID(void);

/* cpu_long.cr8 has changed: it is the upper half of the task priority register */
void APIC_CR8Changed(void);

/* INTR of the 8259 pair gets to the CPU: directly, or through the LINT0 input or the I/O APIC */
bool APIC_PICConnected(void);

/* the interrupt that the CPU takes now, or -1 */
int APIC_Acknowledge(void);
bool APIC_HasInterrupt(void);

/* an interrupt line of a device, with the numbers of the 8259 pair */
void IOAPIC_Raise(unsigned int irq);
void IOAPIC_Lower(unsigned int irq);

/* a message signaled interrupt: the memory write of a PCI device to FEExxxxxh. False if nobody takes it */
bool APIC_MSI(uint32_t address,uint16_t data);

void APIC_LogState(void);

#endif
