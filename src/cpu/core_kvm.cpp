/*
 *  Copyright (C) 2002-2021  The DOSBox Team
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

/* The KVM CPU core (see core_kvm.h and KVM-TODO.md) */

#include "dosbox.h"

#if C_KVM

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <cpuid.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include <linux/kvm.h>
#include <x86intrin.h>

#include <algorithm>
#include <string>
#include <vector>

#include "callback.h"
#include "control.h"
#include "core_kvm.h"
#include "cpu.h"
#include "cpu_state.h"
#include "debug.h"
#include "fpu.h"
#include "inout.h"
#include "lazyflags.h"
#include "logging.h"
#include "mem.h"
#include "paging.h"
#include "pic.h"
#include "apic.h"
#include "regs.h"
#include "setup.h"
#include "vga.h"
#include "voodoo.h"

#ifndef sigev_notify_thread_id
#define sigev_notify_thread_id _sigev_un._tid
#endif

Bitu MEM_PageMask(void);
void On_Software_CPU_Reset();
extern bool cpu_triple_fault_reset;

/* Guest physical address of the 3 pages that Intel hosts need for the TSS KVM uses to run real
 * mode code without unrestricted guest support (KVM_SET_TSS_ADDR), and of the page KVM uses for
 * its identity map below it (KVM's default, 0xfffbc000). No memory slot may cover
 * 0xfffbc000-0xfffbffff. DOSBox-X maps nothing there (the ROM BIOS alias is at 0xffff0000). */
static const unsigned long kvm_tss_addr = 0xfffbd000ul;

static struct {
	int		dev = -1;	/* /dev/kvm */
	int		vm = -1;
	int		vcpu = -1;
	struct kvm_run*	run = NULL;	/* the vCPU's shared kvm_run area */
	size_t		run_size = 0;
	int		memslots = 0;	/* how many memory slots the host allows */
	bool		exit_registered = false;
	bool		failed = false;	/* gave up, running the normal core instead */

	/* The CPU state is in the vCPU (and DOSBox-X's copy is out of date) between KVM_PutState()
	 * and CPU_SyncState() or CPU_SyncRegisters(), which call KVM_SyncHook() (see cpu.h):
	 * in_kvm for the registers, rest_in_kvm for the FPU, debug registers and MSRs */
	bool		in_kvm = false;
	bool		rest_in_kvm = false;
	bool		sync_regs = false;	/* registers through kvm_run (KVM_CAP_SYNC_REGS) */
	bool		exit_on_emulation_failure = false;	/* KVM_CAP_EXIT_ON_EMULATION_FAILURE is on */
	bool		emulate_one = false;	/* KVM could not emulate an instruction: the normal core runs it */
	bool		emulate_dr = false;	/* the same for an access to a debug register, see kvm_dnow */
	/* An x87 exception without CR0.NE, on the normal core (KVM_X87Run()), and the emulated time (ms)
	 * from which CR0.TS has been set there, -1 while it is clear */
	bool		x87 = false;
	pic_tickindex_t	x87_ts = -1;
	uint64_t	x87_rip = 0;	/* where the last time slice ended (KVM_X87Stopped()) */
	bool		flush_tlb = false;	/* the vCPU's TLB may be out of date (see KVM_FlushGuestTLB()) */
	uint32_t	tlb_count = 0;		/* PAGING_ClearTLBCount when the registers were fetched */
	bool		set_tsc = false;	/* the vCPU's TSC is to become the host's plus tsc_offset (KVM_SetTSC()) */
	int64_t		tsc_offset = 0;
	/* It goes on with the emulated time while a state is saved or loaded and on the emulated core: it had tsc_value
	 * at the emulated time tsc_time, and tsc_offset follows when the guest runs in KVM again (KVM_StartTSC()) */
	bool		tsc_held = false;
	int64_t		tsc_value = 0,tsc_last = 0; /* what it had last: it never goes back */
	pic_tickindex_t	tsc_time = 0;
	/* for KVM_FollowTSC(), in counts of the host's TSC */
	bool		tsc_follow = false;	/* tsc_base is valid */
	double		tsc_base = 0;		/* the TSC less the emulated time when it was */
	int64_t		tsc_back = 0;		/* how far the guest's TSC has been held back since the start */
	uint64_t	tsc_left = 0;		/* the host's TSC when the guest was last left */

	/* Coalesced MMIO: writes to the video memory window are queued in this ring instead of
	 * each exiting, and applied when KVM_RUN returns (see KVM_FlushWrites()) */
	struct kvm_coalesced_mmio_ring*	ring = NULL;
	uint32_t	ring_max = 0;
	uint32_t	voodoo_window = 0;	/* where the Voodoo's window is (KVM_QueueVoodoo()), 0 if nowhere */
	bool		pio_queue = false;	/* port writes are queued too (KVM_CAP_COALESCED_PIO) */
	bool		vga_data_queued = false;	/* also the VGA sequencer and graphics controller data ports */

	/* An I/O or MMIO exit is the middle of an instruction: KVM finishes it (with the data the
	 * handler put in kvm_run) at the next KVM_RUN, and until then the vCPU state is not
	 * consistent. See KVM_CompletePending(). */
	bool		pending = false;
	/* The access of the last I/O or MMIO exit (KVM_EXIT_IO or KVM_EXIT_MMIO) is not done yet:
	 * the emulated time ran out with it, so the events that were due first run first. See
	 * KVM_HandleDeferredAccess(). */
	uint32_t	deferred_access = 0;
	bool		guest_if = false;	/* the guest's IF as of the last exit */
	bool		check_shadow = false;	/* a signal ended the last KVM_RUN, between any two instructions (see KVM_IFHook()) */
	uint64_t	ran_ns = 0,overhead_ns = 0;	/* KVM host time, nanoseconds: the guest's and the exits', lately (see KVM_CyclesFloor()) */

	/* KVM may still be delivering an event (see KVM_DropEvent()): only after a KVM_RUN that a
	 * signal ended (an exit for I/O, MMIO, a callback or HLT happens between instructions,
	 * and an interrupt window opens only when nothing is being delivered), and after a full
	 * state fetch, whose state DOSBox-X may replace entirely (save states, the debugger) */
	bool		event_in_flight = true;
	/* The guest stopped where it takes no interrupt although IF is set, after an STI for example (a callback's INT3 can
	 * follow one). That goes when DOSBox-X replaces the registers: an Intel CPU does not enter a guest that has it with
	 * IF clear (KVM_EXIT_FAIL_ENTRY), as in an interrupt that DOSBox-X has given to the guest. */
	bool		in_shadow = false;

	/* KVM host time, nanoseconds: what going into the guest and out again costs, which is not
	 * charged to the guest (see KVM_Overhead()): for port I/O, MMIO, callback (debug), HLT and
	 * interrupt window exits, and for each write queued in the coalesced MMIO ring, one
	 * instruction each or a string instruction's (burst) */
	struct Cost {
		uint64_t	avg = 0,min = 0;
	}		exit_cost[5];
	/* what a write queued in the coalesced MMIO ring costs at the most: an exit that KVM
	 * handles itself (KVM_MeasureQueuedWrite()). KVM host time: nanoseconds. */
	uint64_t	queued_write = 0;
	uint64_t	last_exit_cost = 0;	/* the estimate for the last exit, 0 for a signal */
	/* KVM_RUNs that ended on time, less those during which the host ran something else, see KVM_Run() */
	unsigned int	on_time = 32;
	/* requested IRQs that only the PIC masks hold back, and since when (see KVM_MaskedIRQBudget()) */
	bool		pic_masks_queued = false;
	uint64_t	apic_base = 0;		/* what the vCPU has in this MSR */
	unsigned int	masked_irqs = 0;
	double		masked_since = 0;

	uint64_t	exit_guest = 0;	/* running average of the guest time of a short KVM_RUN, as capped (see KVM_Overhead()) */
	bool		run_first = false; /* an IRQ waits until the guest got something done, see KVM_RunFirst() */
	bool		ran_first = false; /* it did, the IRQ comes at the next chance */
	int64_t		exit_credit = 0; /* KVM host time: nanoseconds (0 or less) that quicker exits left for slower ones, with fixed cycles (see KVM_Overhead()) */

	/* statistics, logged when DOSBox-X exits */
	uint64_t	runs = 0,io = 0,mmio = 0,x87s = 0,coalesced = 0,callbacks = 0,int3 = 0,hlt = 0,windows = 0,slices = 0,puts = 0,gets = 0,emulated = 0;
} kvm;

/* Planar and unchained VGA on an emulated core (KVM-TODO.md, step 26). In those modes every
 * guest access to video memory is an exit (a queued write still exits inside the kernel), and
 * a game drawing in them runs many times slower than on the dynamic core. While such exits
 * take a large share of the guest's time, CPU_Core_KVM_Run() runs the guest on an emulated
 * core instead, and goes back to KVM when its video memory accesses would no longer cost much
 * under KVM. The same goes for the 3dfx Voodoo: a Glide program writes thousands of registers
 * per frame, many with x87 stores, which KVM cannot emulate on MMIO (KVM_EmulateOne()). */
static struct {
	CPU_Decoder*	core = NULL;	/* the emulated core, NULL: always KVM ([cpu] kvm vga core) */
	CPU_Decoder*	trap = NULL;	/* its trap flag decoder */
	int		dyn = 0;	/* 1: dynamic_x86, 2: dynamic_rec, whose code cache is reset when going back */
	bool		active = false;	/* the emulated core runs the guest */

	/* KVM host time, nanoseconds: how long the guest ran in KVM since the last check, and the
	 * estimate of how much of that was exits for video memory (A0000-BFFFF) and the Voodoo */
	uint64_t	win_ns = 0,vga_ns = 0;

	/* on the emulated core: the emulated time (ms) of the last check, and the video memory
	 * accesses through the memory handlers then */
	pic_tickindex_t	check = 0,since = 0;
	uint32_t	writes = 0,reads = 0;
	uint32_t	voodoo = 0;	/* and to the Voodoo, both */
	unsigned int	quiet = 0;	/* checks in a row with few accesses */

	/* with auto-adjusted cycles, KVM's (nanoseconds) and the emulated core's (instructions),
	 * swapped when switching */
	cpu_cycles_count_t	kvm_cyclemax = 0,emu_cyclemax = 0;

	uint64_t	stretches = 0;
	pic_tickindex_t	emulated_ms = 0;	/* emulated time on the emulated core, for the statistics */
} kvm_vga;

/* KVM host time, nanoseconds: how long the guest has to run in KVM before checking, how much of
 * that video memory exits must take to switch, and what share they would take on the emulated
 * core (estimated from its accesses per emulated millisecond) to stay there. How long the
 * emulated core runs between checks: emulated milliseconds. */
static const uint64_t kvm_vga_window_ns = 20000000u;
static const unsigned int kvm_vga_switch_percent = 40,kvm_vga_stay_percent = 25;
static const pic_tickindex_t kvm_vga_period_ms = 50;
/* KVM host time, nanoseconds: how far a KVM_RUN may run past the slice timer before the
 * rest is taken for time the host ran something else (KVM_KeepUp(), KVM_CyclesFloor()) */
static const uint64_t kvm_preempt_margin = 20000u;
/* see KVM_RunFirst(): below how many cycles per emulated millisecond, and how many instructions */
static const cpu_cycles_count_t kvm_few_cycles = 200000;
static const cpu_cycles_count_t kvm_first_cycles = 64;
/* KVM host time, nanoseconds: see KVM_CyclesFloor() */
static const uint64_t kvm_min_guest_ns = 200000u;
/* how many such periods in a row without much use of video memory or the Voodoo it takes to go back.
 * A game that draws 15 frames per second (Duke Nukem) has periods without any between two frames, and
 * with one period it went back and forth twice a second and lost 8% of its frames. */
static const unsigned int kvm_vga_quiet = 4;

/* Guest physical memory as KVM memory slots (see KVM-TODO.md, step 8). A slot maps a run of
 * pages that are host memory to KVM (read-only for MEM_PAGE_READONLY); other pages have no slot,
 * so the guest's accesses to them exit as MMIO to the page handlers. */
struct KVM_Slot {
	uint32_t	id;
	Bitu		page,pages;
	HostPt		host;
	bool		readonly;
	bool		dirtylog;	/* KVM logs the pages the guest writes (the mode 13h shadow) */
};

static struct {
	std::vector<KVM_Slot>	slots;		/* sorted by page */
	std::vector<uint32_t>	free_ids;
	uint32_t		next_id = 0;
	Bitu			pages = 0;	/* guest physical pages covered */
	bool			dirty = true;	/* pages [dirty_lo,dirty_hi] need reclassifying */
	Bitu			dirty_lo = 0,dirty_hi = ~(Bitu)0;
	bool			paging = false;	/* guest paging state the first MB layout is for */

	/* pages left as MMIO because their handler was not known yet (see KVM_ApplyMapChanges()),
	 * one bit per page of the 4GB */
	std::vector<uint64_t>	deferred = std::vector<uint64_t>(0x100000u / 64u,0);
} kvm_mem;

/* KVM's own pages (identity map and TSS, see kvm_tss_addr) */
static inline bool KVM_ReservedPage(Bitu page) {
	return page >= (0xfffbc000ul >> 12u) && page <= (0xfffbf000ul >> 12u);
}

static void KVM_MarkDirty(Bitu lo,Bitu hi) {
	if (!kvm_mem.dirty) {
		kvm_mem.dirty = true;
		kvm_mem.dirty_lo = lo;
		kvm_mem.dirty_hi = hi;
	}
	else {
		if (lo < kvm_mem.dirty_lo) kvm_mem.dirty_lo = lo;
		if (hi > kvm_mem.dirty_hi) kvm_mem.dirty_hi = hi;
	}
}

static void KVM_MapChange(MEM_MapChangeKind kind,Bitu page,Bitu pages) {
	if (pages == 0) {
		if (kind == MEM_MAPCHANGE_FIRSTMB) KVM_MarkDirty(0,LINK_START-1u);
		else KVM_MarkDirty(0,~(Bitu)0);
	}
	else {
		KVM_MarkDirty(page,page+pages-1u);
	}
}

/* What guest physical page 'page' is in KVM's view. Without paging, DOSBox-X remaps the first
 * MB+64KB through paging.firstmb[] (EMS), which KVM's guest physical address space must show. */
/* Chained 256-colour memory (mode 13h) through the memory handler makes every guest write an
 * exit that KVM handles itself, since chain 4 does not map linearly onto VGA memory. While the
 * plain chained handler covers A0000-AFFFF (VGA_ChainedShadowable()), a 64KB shadow in the
 * guest's byte order is mapped there instead, with dirty logging: the pages the guest wrote go
 * to VGA memory when the core returns (and before the memory map changes), so that drawing,
 * callbacks and everything else in DOSBox-X see them, and the shadow is loaded again before
 * the guest runs when DOSBox-X wrote video memory through the memory handlers. */
static struct {
	HostPt			mem = NULL;	/* 64KB, page-aligned */
	bool			active = false;	/* mapped at A0000-AFFFF */
	VGA_ChainedShadowMap	map;		/* where its bytes are in VGA memory */
	uint32_t		writes = 0;	/* VGA_MemWriteCount when it was last loaded */
} kvm_shadow;

static MEM_PageInfo KVM_PageAt(Bitu page) {
	if (page < LINK_START && paging.firstmb[page] != page) {
		/* With paging the page is what is below the EMS page. The guest hardly uses that, but it can turn paging
		 * off without an exit and go on with the EMS page: nothing is mapped, so that its first access exits
		 * (KVM_HandleMMIO()) */
		if (kvm_mem.paging) {
			MEM_PageInfo info = MEM_ClassifyPage(page);
			info.kind = MEM_PAGE_DEVICE;
			info.host = NULL;
			return info;
		}
		page = paging.firstmb[page];
	}
	if (kvm_shadow.active && page >= 0xA0u && page < 0xB0u) {
		MEM_PageInfo info = MEM_ClassifyPage(page);
		info.kind = MEM_PAGE_RAM;
		info.host = kvm_shadow.mem + (page - 0xA0u) * 4096u;
		return info;
	}
	return MEM_ClassifyPage(page);
}

/* The pages of the shadow the guest wrote since the last time, to VGA memory */
static void KVM_ShadowStore(void) {
	if (!kvm_shadow.active) return;
	for (const auto &sl : kvm_mem.slots) {
		if (!sl.dirtylog) continue;
		uint64_t bitmap[1] = {0};	/* one bit per page, at most 16 */
		struct kvm_dirty_log log;
		memset(&log,0,sizeof(log));
		log.slot = sl.id;
		log.dirty_bitmap = bitmap;
		if (ioctl(kvm.vm,KVM_GET_DIRTY_LOG,&log) < 0) return;
		for (Bitu i=0;i < sl.pages && i < 64u;i++) {
			if (bitmap[0] & ((uint64_t)1u << i))
				VGA_ChainedShadowStore(kvm_shadow.map,kvm_shadow.mem + (sl.page + i - 0xA0u) * 4096u,(unsigned int)(sl.page + i - 0xA0u));
		}
	}
}

/* All of the shadow from VGA memory */
static void KVM_ShadowLoad(void) {
	for (unsigned int page=0;page < 16u;page++)
		VGA_ChainedShadowLoad(kvm_shadow.map,kvm_shadow.mem + page * 4096u,page);
	kvm_shadow.writes = VGA_MemWriteCount;
}

/* The map changed at A0000-AFFFF: store what the guest wrote with the old mapping, then
 * decide again whether to map the shadow, and load it */
static void KVM_ShadowUpdate(void) {
	KVM_ShadowStore();
	kvm_shadow.active = false;
	VGA_ChainedShadowMap m;
	if (!VGA_ChainedShadowable(m)) return;
	if (kvm_shadow.mem == NULL) {
		void *p = mmap(NULL,0x10000,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
		if (p == MAP_FAILED) return;
		kvm_shadow.mem = (HostPt)p;
	}
	kvm_shadow.map = m;
	kvm_shadow.active = true;
	KVM_ShadowLoad();
}

static bool KVM_SetSlot(uint32_t id,Bitu page,Bitu pages,HostPt host,bool readonly,bool dirtylog) {
	struct kvm_userspace_memory_region r;
	memset(&r,0,sizeof(r));
	r.slot = id;
	r.flags = (readonly ? KVM_MEM_READONLY : 0) | (dirtylog ? KVM_MEM_LOG_DIRTY_PAGES : 0);
	r.guest_phys_addr = (uint64_t)page << 12u;
	r.memory_size = (uint64_t)pages << 12u;	/* 0 deletes the slot */
	r.userspace_addr = (uint64_t)(uintptr_t)host;
	if (ioctl(kvm.vm,KVM_SET_USER_MEMORY_REGION,&r) < 0) {
		LOG_MSG("KVM: KVM_SET_USER_MEMORY_REGION slot %u pages %lx+%lx: %s",(unsigned int)id,
			(unsigned long)page,(unsigned long)pages,strerror(errno));
		return false;
	}
	return true;
}

/* Bring the memory slots up to date with the memory map. Called before each KVM_RUN. */
/* The VGA sequencer and graphics controller data ports (3C5h, 3CFh: map mask, bit mask,
 * set/reset, write mode, read map select, ...) are queued as well while no page of A0000-BFFFF
 * is mapped directly (planar 16-colour modes, mode X, text modes). All video memory accesses
 * then exit or are queued, so they are applied in order with the port writes, also when a
 * port write changes the memory map; the slots follow at the next KVM_RUN. While pages are
 * mapped directly (the mode 13h shadow, the SVGA bank map), a data port write has to take
 * effect before the guest's next access, and only the index ports are queued. */
static void KVM_QueueVGAData(bool on) {
	if (!kvm.pio_queue || on == kvm.vga_data_queued) return;
	for (const uint16_t port : {(uint16_t)0x3C4,(uint16_t)0x3CE}) {
		struct kvm_coalesced_mmio_zone zone;
		memset(&zone,0,sizeof(zone));
		zone.addr = port;
		zone.size = 2;
		zone.pio = 1;
		ioctl(kvm.vm,KVM_UNREGISTER_COALESCED_MMIO,&zone); /* the zones within: index, or index and data */
		zone.size = on ? 2 : 1;
		ioctl(kvm.vm,KVM_REGISTER_COALESCED_MMIO,&zone);
	}
	kvm.vga_data_queued = on;
}

/* Writes to the 3dfx Voodoo's registers, frame buffer and texture memory are queued too: the
 * guest sees nothing of what they do until it reads a register, which exits after the queued
 * writes are applied. The window follows the PCI base address register. */
static void KVM_QueueVoodoo(void) {
	const uint32_t base = VOODOO_PCI_GetWindow();
	if (base == kvm.voodoo_window) return;
	struct kvm_coalesced_mmio_zone zone;
	memset(&zone,0,sizeof(zone));
	zone.size = VOODOO_LFB_SIZE;
	if (kvm.voodoo_window != 0 && kvm.ring != NULL) {
		zone.addr = kvm.voodoo_window;
		ioctl(kvm.vm,KVM_UNREGISTER_COALESCED_MMIO,&zone);
	}
	if (base != 0 && kvm.ring != NULL) {
		zone.addr = base;
		ioctl(kvm.vm,KVM_REGISTER_COALESCED_MMIO,&zone); /* without it, the writes exit */
	}
	kvm.voodoo_window = base;
}

/* Memory whose accesses cost exits and count for running the guest on an emulated core (kvm_vga):
 * A0000-BFFFF and the Voodoo */
static inline bool KVM_VideoDevice(PhysPt64 a) {
	return (a >= 0xA0000u && a < 0xC0000u) ||
		(kvm.voodoo_window != 0 && a >= kvm.voodoo_window && a < (PhysPt64)kvm.voodoo_window + VOODOO_LFB_SIZE);
}

/* Whether paging is on, wherever the guest's state is. The guest turns it on and off without an exit. Without
 * KVM_CAP_SYNC_REGS it is what DOSBox-X saw last. */
static inline bool KVM_GuestPaging(void) {
	if (kvm.in_kvm && kvm.sync_regs) return (kvm.run->s.regs.sregs.cr0 & CR0_PAGING) != 0;
	return paging.enabled;
}

/* paging.firstmb[] maps something: EMS pages */
static bool KVM_FirstMBRemapped(void) {
	for (uint32_t i=0;i < LINK_START;i++) if (paging.firstmb[i] != i) return true;
	return false;
}

static bool KVM_ApplyMapChanges(void) {
	/* everything the address lines reach, up to 4GB, and the RAM above */
	Bitu pages = MEM_PageMask() + 1u;
	if (pages == 0 || pages > 0x100000u) pages = 0x100000u + MEM_TotalPagesAt4GB();
	if (kvm_mem.pages != pages) {
		kvm_mem.pages = pages;
		KVM_MarkDirty(0,~(Bitu)0);
	}

	const bool guest_paging = KVM_GuestPaging();
	if (kvm_mem.paging != guest_paging) {
		kvm_mem.paging = guest_paging;
		if (KVM_FirstMBRemapped()) KVM_MarkDirty(0,LINK_START-1u);
	}
	if (!kvm_mem.dirty) return true;
	kvm_mem.dirty = false;
	KVM_QueueVoodoo();

	Bitu lo = kvm_mem.dirty_lo,hi = kvm_mem.dirty_hi;
	if (hi >= kvm_mem.pages) hi = kvm_mem.pages - 1u;
	if (lo > hi) return true;

	/* the mode 13h shadow: all of A0000-AFFFF again */
	if (lo <= 0xAFu && hi >= 0xA0u) {
		if (lo > 0xA0u) lo = 0xA0u;
		if (hi < 0xAFu) hi = 0xAFu;
		KVM_ShadowUpdate();
	}

	/* slots that overlap the range are rebuilt whole */
	for (const auto &sl : kvm_mem.slots) {
		if (sl.page <= hi && (sl.page+sl.pages-1u) >= lo) {
			if (sl.page < lo) lo = sl.page;
			if ((sl.page+sl.pages-1u) > hi) hi = sl.page+sl.pages-1u;
		}
	}

	/* the runs of host memory in [lo,hi] */
	std::vector<KVM_Slot> runs;
	KVM_Slot run = {0,0,0,NULL,false,false};
	/* Above the first MB: a page whose handler is not known yet (MEM_PageHandlerKnown()) is not
	 * looked up, which would ask every device about it and makes the first build of all 4GB
	 * slow; it is MMIO until the guest touches it (see KVM_HandleMMIO()). Not so for RAM, where it is
	 * a page that had translated code when the state was saved that is now loaded: the guest may only
	 * run code there, which is no MMIO access, and each instruction would be emulated. Most of the rest is one
	 * handler that has no memory behind it (nothing there, or a device that is all I/O): a page
	 * whose handler is the last one seen that is not readable is not looked at further. */
	PageHandler *no_memory = NULL;
	const Bitu ram = MEM_TotalPages();
	for (Bitu page = lo;page <= hi;page++) {
		if (page >= LINK_START && page < 0x100000u) {
			const uint64_t bit = (uint64_t)1u << (page & 63u);
			if (page >= ram && !MEM_PageHandlerKnown(page)) {
				kvm_mem.deferred[page >> 6u] |= bit;
				if (run.pages != 0) runs.push_back(run);
				run.pages = 0;
				continue;
			}
			kvm_mem.deferred[page >> 6u] &= ~bit;
		}
		if (page >= LINK_START && no_memory != NULL && MEM_GetPageHandler(page) == no_memory) {
			if (run.pages != 0) runs.push_back(run);
			run.pages = 0;
			continue;
		}
		const MEM_PageInfo info = KVM_PageAt(page);
		if (page >= LINK_START && !(info.handler->getFlags() & PFLAG_READABLE)) no_memory = info.handler;
		const bool mappable = info.kind != MEM_PAGE_DEVICE && info.host != NULL &&
			((uintptr_t)info.host & 0xFFFu) == 0 && !KVM_ReservedPage(page);
		const bool readonly = info.kind == MEM_PAGE_READONLY;

		const bool dirtylog = kvm_shadow.active && info.host >= kvm_shadow.mem && info.host < kvm_shadow.mem + 0x10000u;

		if (run.pages != 0 && mappable && readonly == run.readonly && dirtylog == run.dirtylog &&
			info.host == run.host + (page - run.page) * 4096u) {
			run.pages++;
			continue;
		}
		if (run.pages != 0) runs.push_back(run);
		run.pages = 0;
		if (mappable) {
			run.page = page;
			run.pages = 1;
			run.host = info.host;
			run.readonly = readonly;
			run.dirtylog = dirtylog;
		}
	}
	if (run.pages != 0) runs.push_back(run);

	/* keep the slots that have not changed, delete the others, add the new runs */
	std::vector<KVM_Slot> kept;
	for (const auto &sl : kvm_mem.slots) {
		const bool in_range = sl.page >= lo && (sl.page+sl.pages-1u) <= hi;
		bool same = !in_range;
		if (in_range) {
			for (auto r = runs.begin();r != runs.end();++r) {
				if (r->page == sl.page && r->pages == sl.pages && r->host == sl.host && r->readonly == sl.readonly &&
					r->dirtylog == sl.dirtylog) {
					runs.erase(r);
					same = true;
					break;
				}
			}
		}
		if (same) {
			kept.push_back(sl);
		}
		else {
			if (!KVM_SetSlot(sl.id,sl.page,0,sl.host,sl.readonly,false)) return false;
			kvm_mem.free_ids.push_back(sl.id);
		}
	}
	for (auto &r : runs) {
		if (!kvm_mem.free_ids.empty()) {
			r.id = kvm_mem.free_ids.back();
			kvm_mem.free_ids.pop_back();
		}
		else {
			if (kvm_mem.next_id >= (uint32_t)kvm.memslots) {
				LOG_MSG("KVM: out of memory slots");
				return false;
			}
			r.id = kvm_mem.next_id++;
		}
		if (!KVM_SetSlot(r.id,r.page,r.pages,r.host,r.readonly,r.dirtylog)) return false;
		kept.push_back(r);
	}
	std::sort(kept.begin(),kept.end(),[](const KVM_Slot &a,const KVM_Slot &b) { return a.page < b.page; });
	kvm_mem.slots.swap(kept);

	bool vga_direct = false;
	for (const auto &sl : kvm_mem.slots) {
		if (sl.page <= 0xBFu && (sl.page+sl.pages-1u) >= 0xA0u) vga_direct = true;
	}
	KVM_QueueVGAData(!vga_direct);
	return true;
}

/* Moving the CPU state between DOSBox-X and the vCPU (step 11) */
static void KVM_SegmentToKVM(const CPU_FullSegment &f,struct kvm_segment &k) {
	k.base = f.base;
	k.limit = f.limit;
	k.selector = f.selector;
	k.type = f.type;
	k.present = f.present ? 1 : 0;
	k.dpl = f.dpl;
	k.db = f.db ? 1 : 0;
	k.s = f.s ? 1 : 0;
	k.l = 0;
	k.g = f.g ? 1 : 0;
	k.avl = f.avl ? 1 : 0;
	k.unusable = f.unusable ? 1 : 0;
	/* a code or data segment in use is marked accessed, as the CPU does when it loads one */
	if (f.s && !f.unusable) k.type |= 1;
}

static void KVM_SegmentFromKVM(const struct kvm_segment &k,CPU_FullSegment &f) {
	f.base = (uint32_t)k.base;
	f.limit = k.limit;
	f.selector = k.selector;
	f.type = k.type;
	f.present = k.present != 0;
	f.dpl = k.dpl;
	f.db = k.db != 0;
	f.s = k.s != 0;
	f.g = k.g != 0;
	f.avl = k.avl != 0;
	f.unusable = k.unusable != 0;
}

/* Long mode: all of the segment registers in their full size (cpu_long, see cpu_state.h) */
static void KVM_LongSegmentToKVM(const CPU_LongSegment &l,struct kvm_segment &k) {
	k.base = l.base; k.limit = l.limit; k.selector = l.selector;
	k.type = l.type; k.dpl = l.dpl;
	k.s = l.s; k.present = l.present; k.db = l.db; k.l = l.l; k.g = l.g; k.avl = l.avl; k.unusable = l.unusable;
}

static void KVM_LongSegmentFromKVM(const struct kvm_segment &k,CPU_LongSegment &l) {
	l.base = k.base; l.limit = k.limit; l.selector = k.selector;
	l.type = k.type; l.dpl = k.dpl;
	l.s = k.s; l.present = k.present; l.db = k.db; l.l = k.l; l.g = k.g; l.avl = k.avl; l.unusable = k.unusable;
	l.padding = 0;
}

/* EFER.LMA */
static const uint64_t kvm_efer_lma = 0x400u;

/* The guest is in long mode, wherever its state is. The vCPU's needs KVM_CAP_SYNC_REGS, without it there is no long mode. */
static inline bool KVM_InLongMode(void) {
	if (kvm.in_kvm) return kvm.sync_regs && (kvm.run->s.regs.sregs.efer & kvm_efer_lma) != 0;
	return cpu_long.active != 0;
}

/* cpu_long into the vCPU's registers, in the order of the general registers (REGI_) */
static uint64_t *KVM_RegOrder(struct kvm_regs &r,const unsigned int i) {
	uint64_t * const p[16] = {
		(uint64_t*)&r.rax,(uint64_t*)&r.rcx,(uint64_t*)&r.rdx,(uint64_t*)&r.rbx,(uint64_t*)&r.rsp,(uint64_t*)&r.rbp,(uint64_t*)&r.rsi,(uint64_t*)&r.rdi,
		(uint64_t*)&r.r8,(uint64_t*)&r.r9,(uint64_t*)&r.r10,(uint64_t*)&r.r11,(uint64_t*)&r.r12,(uint64_t*)&r.r13,(uint64_t*)&r.r14,(uint64_t*)&r.r15 };
	return p[i];
}

static void KVM_LongToKVM(struct kvm_regs &r,struct kvm_sregs &sr) {
	for (unsigned int i=0;i < 16;i++) *KVM_RegOrder(r,i) = cpu_long.reg[i];
	r.rip = cpu_long.rip;
	r.rflags = cpu_long.rflags | 2u;

	static const unsigned int order[6] = {es,cs,ss,ds,fs,gs};
	struct kvm_segment * const k[6] = {&sr.es,&sr.cs,&sr.ss,&sr.ds,&sr.fs,&sr.gs};
	for (unsigned int i=0;i < 6;i++) KVM_LongSegmentToKVM(cpu_long.seg[order[i]],*k[i]);
	KVM_LongSegmentToKVM(cpu_long.tr,sr.tr);
	KVM_LongSegmentToKVM(cpu_long.ldt,sr.ldt);
	sr.gdt.base = cpu_long.gdt_base; sr.gdt.limit = (uint16_t)cpu_long.gdt_limit;
	sr.idt.base = cpu_long.idt_base; sr.idt.limit = (uint16_t)cpu_long.idt_limit;
	sr.cr0 = cpu_long.cr0; sr.cr2 = cpu_long.cr2; sr.cr3 = cpu_long.cr3; sr.cr4 = cpu_long.cr4;
	sr.cr8 = cpu_long.cr8;
}

static void KVM_LongFromKVM(struct kvm_regs &r,const struct kvm_sregs &sr) {
	for (unsigned int i=0;i < 16;i++) cpu_long.reg[i] = *KVM_RegOrder(r,i);
	cpu_long.rip = r.rip;
	cpu_long.rflags = r.rflags;

	static const unsigned int order[6] = {es,cs,ss,ds,fs,gs};
	const struct kvm_segment * const k[6] = {&sr.es,&sr.cs,&sr.ss,&sr.ds,&sr.fs,&sr.gs};
	for (unsigned int i=0;i < 6;i++) KVM_LongSegmentFromKVM(*k[i],cpu_long.seg[order[i]]);
	KVM_LongSegmentFromKVM(sr.tr,cpu_long.tr);
	KVM_LongSegmentFromKVM(sr.ldt,cpu_long.ldt);
	cpu_long.gdt_base = sr.gdt.base; cpu_long.gdt_limit = sr.gdt.limit;
	cpu_long.idt_base = sr.idt.base; cpu_long.idt_limit = sr.idt.limit;
	cpu_long.cr0 = sr.cr0; cpu_long.cr2 = sr.cr2; cpu_long.cr3 = sr.cr3; cpu_long.cr4 = sr.cr4;
	/* cpu_long.cr8 is up to date, see KVM_Run() */
}

/* An interrupt that the vCPU was delivering when a signal ended KVM_RUN goes back to DOSBox-X with the state: it is not in
 * the registers, and the PIC does not have it any more */
static bool KVM_TakeBackIRQ(void) {
	struct kvm_vcpu_events ev;
	if (ioctl(kvm.vcpu,KVM_GET_VCPU_EVENTS,&ev) < 0) return false;
	if (!ev.interrupt.injected || ev.interrupt.soft) return true;
	CPU_QueuedIRQ = ev.interrupt.nr;
	ev.interrupt.injected = 0;
	return ioctl(kvm.vcpu,KVM_SET_VCPU_EVENTS,&ev) >= 0;
}

/* The MSRs the state has: SYSENTER CS, ESP, EIP, PAT */
struct KVM_MSRs {
	alignas(8) uint8_t	buf[sizeof(struct kvm_msrs) + 6 * sizeof(struct kvm_msr_entry)];
	struct kvm_msrs*	h;
	struct kvm_msr_entry*	e;

	KVM_MSRs() {
		memset(buf,0,sizeof(buf));
		h = (struct kvm_msrs*)buf;
		e = (struct kvm_msr_entry*)(buf + sizeof(struct kvm_msrs));
		h->nmsrs = 4;
		e[0].index = 0x174; e[1].index = 0x175; e[2].index = 0x176; e[3].index = 0x277;
	}
};

/* An interrupt that was being delivered at an exit has its bit set in the special registers there, and KVM never clears
 * the bits of kvm_run->s.regs again. Registers that go back into the vCPU with one would deliver it once more, with IF clear
 * or not. What is in flight is in the events: KVM_TakeBackIRQ() and KVM_DropEvent(). */
static void KVM_ClearIRQBitmap(void) {
	memset(kvm.run->s.regs.sregs.interrupt_bitmap,0,sizeof(kvm.run->s.regs.sregs.interrupt_bitmap));
}

/* The general registers and segment registers. With KVM_CAP_SYNC_REGS they go through
 * kvm_run->s.regs: KVM stores them there on every return from KVM_RUN and loads what
 * kvm_dirty_regs marks before the next, so no ioctl is needed. */
static bool KVM_ReadRegs(struct kvm_regs &r,struct kvm_sregs &sr) {
	if (kvm.sync_regs) {
		KVM_ClearIRQBitmap();
		r = kvm.run->s.regs.regs;
		sr = kvm.run->s.regs.sregs;
		return true;
	}
	return ioctl(kvm.vcpu,KVM_GET_REGS,&r) >= 0 && ioctl(kvm.vcpu,KVM_GET_SREGS,&sr) >= 0;
}

static bool KVM_WriteRegs(const struct kvm_regs &r,const struct kvm_sregs &sr) {
	if (kvm.sync_regs) {
		kvm.run->s.regs.regs = r;
		kvm.run->kvm_dirty_regs |= KVM_SYNC_X86_REGS;
		/* loading the segment registers is the expensive part, and they often stay the same */
		if (memcmp(&kvm.run->s.regs.sregs,&sr,sizeof(sr)) != 0) {
			kvm.run->s.regs.sregs = sr;
			kvm.run->kvm_dirty_regs |= KVM_SYNC_X86_SREGS;
		}
		return true;
	}
	return ioctl(kvm.vcpu,KVM_SET_SREGS,&sr) >= 0 && ioctl(kvm.vcpu,KVM_SET_REGS,&r) >= 0;
}

/* An event the vCPU was delivering when KVM_RUN returned: a software interrupt or an exception
 * whose delivery was cut short (for example by a page fault on the stack, after which KVM saw the
 * timer signal). KVM delivers it again at the next KVM_RUN, on top of whatever state is there.
 * The instruction that raised it has not completed, RIP still points at it. When DOSBox-X has
 * changed the state (it delivered an interrupt), the event would be delivered in the wrong place,
 * with the wrong return address on the stack, so drop it: the guest runs the instruction again
 * when it comes back to it, which raises the event again. An NMI is kept as pending instead.
 * KVM_GET_VCPU_EVENTS does not report software interrupts and software exceptions (INT n,
 * INT3, INTO) at all, but KVM_SET_VCPU_EVENTS replaces them too, so the events are always
 * written back here, with nothing being delivered. */
static bool KVM_DropEvent(void) {
	struct kvm_vcpu_events ev;
	if (ioctl(kvm.vcpu,KVM_GET_VCPU_EVENTS,&ev) < 0) return false;

	ev.exception.injected = 0;
	ev.interrupt.injected = 0;
	ev.interrupt.shadow = 0;
	ev.flags |= KVM_VCPUEVENT_VALID_SHADOW;
	if (ev.nmi.injected) {
		ev.nmi.injected = 0;
		ev.nmi.pending = 1;
		ev.flags |= KVM_VCPUEVENT_VALID_NMI_PENDING;
	}

	return ioctl(kvm.vcpu,KVM_SET_VCPU_EVENTS,&ev) >= 0;
}

/* those of the 64-bit types for SYSCALL and SWAPGS, and with cputype=core_i7 for RDTSCP. Returns how many */
static bool kvm_rdtscp = false;
static int KVM_K8_MSRs(KVM_MSRs &m) {
	static const uint32_t index[6] = { 0xC0000081u,0xC0000082u,0xC0000083u,0xC0000084u,0xC0000102u,0xC0000103u };
	m.h->nmsrs = kvm_rdtscp ? 6 : 5;
	for (unsigned int i=0;i < 6;i++) { m.e[i].index = index[i]; m.e[i].data = 0; }
	return (int)m.h->nmsrs;
}

/* SYSCALL and SYSRET of the AMD K6 run in the vCPU, their MSRs are DOSBox-X's (see KVM_SetMSRFilter()) */
static bool KVM_PutSyscallMSRs(void) {
	void CPU_K6_GetSyscallMSRs(uint64_t &efer,uint64_t &star);
	uint64_t efer,star;
	CPU_K6_GetSyscallMSRs(efer,star);
	KVM_MSRs m;
	m.h->nmsrs = 2;
	m.e[0].index = 0xC0000080u; m.e[0].data = efer;
	m.e[1].index = 0xC0000081u; m.e[1].data = star;
	/* also in the registers that may go into the vCPU at the next KVM_RUN, they would set the old one again */
	if (kvm.sync_regs) kvm.run->s.regs.sregs.efer = efer;
	return ioctl(kvm.vcpu,KVM_SET_MSRS,m.h) == 2;
}

/* The x87 and SSE registers. Not with KVM_GET_FPU and KVM_SET_FPU: those do not have MXCSR, and they use
 * the registers' memory without looking at the XSAVE header that says which parts are in it. The CPU does
 * not write a part that has its initial values (all XMM registers 0, for example), KVM_GET_FPU returned the
 * old values then, and what KVM_SET_FPU wrote into such a part never got into the CPU.
 * The region is the XSAVE area: the FXSAVE layout, and the header at 512. */
/* The opcode and the instruction and operand pointers of the last x87 instruction are not part of CPU_FullState. They go back
 * to the vCPU as they were if the x87 state is still the same, else they are those of DOSBox-X's own x87 code. */
static struct {
	bool		valid = false;
	uint8_t		state[6 + 128];	/* the x87 state that they came with */
	uint8_t		ptr[18];	/* the opcode, the pointers: 64-bit offsets */

	static void get_state(uint8_t *to,const uint8_t *x) { memcpy(to,x,6); memcpy(to+6,x+32,128); }
} kvm_x87_last;

static bool KVM_PutFPU(const CPU_FullState &st) {
	struct kvm_xsave x;
	uint8_t *p = (uint8_t*)x.region;
	const uint16_t ftw = st.ftw;
	const uint64_t parts = 3; /* x87 and SSE */

	memset(&x,0,sizeof(x));
	memcpy(p,&st.fcw,2); memcpy(p+2,&st.fsw,2); memcpy(p+4,&ftw,2);
	memcpy(p+24,&st.mxcsr,4);
	for (unsigned int i=0;i < 8;i++) {
		memcpy(p+32+i*16,st.st[i],10);
		memcpy(p+160+i*16,st.xmm[i],16);
		if (CPU_HasLongMode) memcpy(p+288+i*16,cpu_long.xmm[i],16); /* XMM8-XMM15 */
	}
	uint8_t now[sizeof(kvm_x87_last.state)];
	kvm_x87_last.get_state(now,p);
	if (!kvm_x87_last.valid || memcmp(now,kvm_x87_last.state,sizeof(now)) != 0) {
		FPU_ResolvePointers();
		memset(kvm_x87_last.ptr,0,sizeof(kvm_x87_last.ptr));
		memcpy(kvm_x87_last.ptr,&fpu.fop,2); memcpy(kvm_x87_last.ptr+2,&fpu.fip,4); memcpy(kvm_x87_last.ptr+10,&fpu.fdp,4);
	}
	memcpy(p+6,kvm_x87_last.ptr,18);
	memcpy(p+512,&parts,8);
	return ioctl(kvm.vcpu,KVM_SET_XSAVE,&x) >= 0;
}

static bool KVM_FetchFPU(CPU_FullState &st) {
	struct kvm_xsave x;
	const uint8_t *p = (const uint8_t*)x.region;

	if (ioctl(kvm.vcpu,KVM_GET_XSAVE,&x) < 0) return false;
	memcpy(&st.fcw,p,2); memcpy(&st.fsw,p+2,2); st.ftw = p[4];
	memcpy(kvm_x87_last.ptr,p+6,18);
	memcpy(&st.mxcsr,p+24,4);
	for (unsigned int i=0;i < 8;i++) {
		memcpy(st.st[i],p+32+i*16,10);
		memcpy(st.xmm[i],p+160+i*16,16);
		if (CPU_HasLongMode) memcpy(cpu_long.xmm[i],p+288+i*16,16);
	}
	/* as KVM_PutFPU() writes it */
	uint8_t image[160];
	const uint16_t ftw = st.ftw;
	memset(image,0,sizeof(image));
	memcpy(image,p,4); memcpy(image+4,&ftw,2);
	for (unsigned int i=0;i < 8;i++) memcpy(image+32+i*16,st.st[i],10);
	kvm_x87_last.get_state(kvm_x87_last.state,image);
	kvm_x87_last.valid = true;
	return true;
}

/* The registers outside long mode. r and sr come with what the vCPU has. */
static void KVM_LegacyToKVM(const CPU_FullState &st,struct kvm_regs &r,struct kvm_sregs &sr) {
	const struct kvm_regs old_r = r;
	const struct kvm_sregs old_sr = sr;

	memset(&r,0,sizeof(r));
	r.rax = st.eax; r.rcx = st.ecx; r.rdx = st.edx; r.rbx = st.ebx;
	r.rsp = st.esp; r.rbp = st.ebp; r.rsi = st.esi; r.rdi = st.edi;
	if (CPU_HasLongMode) {
		for (unsigned int i=8;i < 16;i++) *KVM_RegOrder(r,i) = cpu_long.reg[i];
	}
	r.rip = st.eip;
	r.rflags = st.eflags | 2u;

	for (unsigned int i=0;i < 6;i++) {
		static const unsigned int order[6] = {es,cs,ss,ds,fs,gs};
		struct kvm_segment *k[6] = {&sr.es,&sr.cs,&sr.ss,&sr.ds,&sr.fs,&sr.gs};
		KVM_SegmentToKVM(st.seg[order[i]],*k[i]);
		/* virtual 8086 mode: the CPU requires what loading the selector gives (VM entry checks) */
		if (st.eflags & FLAG_VM) {
			k[i]->base = (uint64_t)k[i]->selector << 4u;
			k[i]->limit = 0xFFFF;
			k[i]->type = 3; k[i]->s = 1; k[i]->dpl = 3; k[i]->present = 1;
			k[i]->db = 0; k[i]->g = 0; k[i]->avl = 0; k[i]->unusable = 0;
		}
	}
	KVM_SegmentToKVM(st.tr,sr.tr);
	if (st.tr.unusable) {
		/* no task register loaded: the CPU still needs a usable busy TSS there */
		sr.tr.base = 0; sr.tr.limit = 0xFFFF; sr.tr.type = 0xB; sr.tr.present = 1;
		sr.tr.s = 0; sr.tr.unusable = 0;
	}
	KVM_SegmentToKVM(st.ldt,sr.ldt);

	/* Where DOSBox-X has not loaded a segment register since the state was fetched (same
	 * selector, base and limit, same mode), keep the vCPU's own descriptor cache. DOSBox-X
	 * does not keep the access rights and rebuilds them from the mode and the descriptor
	 * tables, which is wrong where the cache does not match them: between setting or
	 * clearing CR0.PE and the far jump after it (a real mode CS became a not present
	 * segment, and the guest triple faulted), or after the guest changed a descriptor that
	 * is loaded. Not when DOSBox-X changed the mode itself (its EMM386 entering virtual 8086
	 * mode loads the same selectors), and not in virtual 8086 mode, where the normalised
	 * segments above are exact. */
	if (!(old_sr.efer & kvm_efer_lma) && (old_sr.cr0 & 1u) == (st.cr0 & 1u) && (old_r.rflags & FLAG_VM) == (st.eflags & FLAG_VM) && !(st.eflags & FLAG_VM)) {
		struct kvm_segment *n[8] = {&sr.es,&sr.cs,&sr.ss,&sr.ds,&sr.fs,&sr.gs,&sr.tr,&sr.ldt};
		const struct kvm_segment *o[8] = {&old_sr.es,&old_sr.cs,&old_sr.ss,&old_sr.ds,&old_sr.fs,&old_sr.gs,&old_sr.tr,&old_sr.ldt};
		for (unsigned int i=0;i < 8;i++) {
			if (n[i]->selector == o[i]->selector && n[i]->base == o[i]->base && n[i]->limit == o[i]->limit)
				*n[i] = *o[i];
		}
	}
	sr.gdt.base = st.gdt.base; sr.gdt.limit = st.gdt.limit;
	sr.idt.base = st.idt.base; sr.idt.limit = st.idt.limit;
	sr.cr0 = st.cr0; sr.cr2 = st.cr2; sr.cr3 = st.cr3; sr.cr4 = st.cr4;
}

/* Put the state into the vCPU: the registers (general, segment, control, flags) and/or the rest
 * (FPU, debug registers, MSRs), which only changes when DOSBox-X itself runs the guest or
 * replaces the state, so it is moved only when needed */
static bool KVM_PutState(bool regs,bool rest) {
	CPU_FullState st;
	CPU_GetFullState(st);

	if (regs) {
		struct kvm_regs r;
		struct kvm_sregs sr;
		if (!KVM_ReadRegs(r,sr)) return false;
		const struct kvm_regs old_r = r;
		const struct kvm_sregs old_sr = sr;

		if (cpu_long.active) KVM_LongToKVM(r,sr);
		else KVM_LegacyToKVM(st,r,sr);
		if (!CPU_IsK6()) sr.efer = (sr.efer & ~(uint64_t)0xD01u) | (st.nxe ? 0x800u : 0u) | (st.sce ? 1u : 0u) |
			(st.lme ? 0x100u : 0u) | (cpu_long.active ? kvm_efer_lma : 0u);
		if (memcmp(&r,&old_r,sizeof(r)) != 0 || memcmp(&sr,&old_sr,sizeof(sr)) != 0) {
			if (kvm.event_in_flight || kvm.in_shadow) {
				if (!KVM_DropEvent()) return false;
				kvm.event_in_flight = kvm.in_shadow = false;
			}
			/* what KVM said about interrupts was for the old state */
			kvm.run->if_flag = kvm.run->ready_for_interrupt_injection = (r.rflags & FLAG_IF) ? 1 : 0;
		}
		if (!KVM_WriteRegs(r,sr)) return false;
	}

	if (rest) {
		if (!KVM_PutFPU(st)) return false;

		struct kvm_debugregs d;
		memset(&d,0,sizeof(d));
		for (unsigned int i=0;i < 4;i++) d.db[i] = cpu_long.active ? cpu_long.dr[i] : st.dr[i];
		d.dr6 = st.dr[6]; d.dr7 = st.dr[7];
		if (ioctl(kvm.vcpu,KVM_SET_DEBUGREGS,&d) < 0) return false;

		KVM_MSRs m;
		m.e[0].data = st.sysenter_cs;
		m.e[1].data = cpu_long.active ? cpu_long.sysenter_esp : st.sysenter_esp;
		m.e[2].data = cpu_long.active ? cpu_long.sysenter_eip : st.sysenter_eip;
		m.e[3].data = st.pat;
		if (ioctl(kvm.vcpu,KVM_SET_MSRS,m.h) != 4) return false;
		if (CPU_IsK6() && !KVM_PutSyscallMSRs()) return false;
		if (CPU_Is64BitType()) {
			const int n = KVM_K8_MSRs(m);
			m.e[0].data = st.star; m.e[1].data = st.lstar; m.e[2].data = st.cstar;
			m.e[3].data = st.sfmask; m.e[4].data = st.kernel_gs_base; m.e[5].data = st.tsc_aux;
			if (ioctl(kvm.vcpu,KVM_SET_MSRS,m.h) != n) return false;
		}
	}

	return true;
}

/* Bring the state from the vCPU into DOSBox-X: the registers and/or the rest (see above) */
static bool KVM_GetState(bool regs,bool rest) {
	CPU_FullState st;
	CPU_GetFullState(st);	/* keeps what is not fetched (and DR4/DR5) */

	if (regs) {
		struct kvm_regs r;
		struct kvm_sregs sr;
		if (!KVM_ReadRegs(r,sr)) return false;

		/* in long mode the full state goes there, and the low halves below are for reading only */
		cpu_long.active = (CPU_HasLongMode && (sr.efer & kvm_efer_lma)) ? 1 : 0;
		if (cpu_long.active) {
			KVM_LongFromKVM(r,sr);
			if (kvm.event_in_flight && !KVM_TakeBackIRQ()) return false;
		}
		else if (CPU_HasLongMode) {
			for (unsigned int i=8;i < 16;i++) cpu_long.reg[i] = *KVM_RegOrder(r,i);
		}

		st.eax = (uint32_t)r.rax; st.ecx = (uint32_t)r.rcx; st.edx = (uint32_t)r.rdx; st.ebx = (uint32_t)r.rbx;
		st.esp = (uint32_t)r.rsp; st.ebp = (uint32_t)r.rbp; st.esi = (uint32_t)r.rsi; st.edi = (uint32_t)r.rdi;
		st.eip = (uint32_t)r.rip;
		st.eflags = (uint32_t)r.rflags;

		static const unsigned int order[6] = {es,cs,ss,ds,fs,gs};
		const struct kvm_segment *k[6] = {&sr.es,&sr.cs,&sr.ss,&sr.ds,&sr.fs,&sr.gs};
		for (unsigned int i=0;i < 6;i++)
			KVM_SegmentFromKVM(*k[i],st.seg[order[i]]);
		KVM_SegmentFromKVM(sr.tr,st.tr);
		KVM_SegmentFromKVM(sr.ldt,st.ldt);
		/* a null selector is no task register or LDT for DOSBox-X */
		if ((st.tr.selector & 0xFFFCu) == 0) st.tr.unusable = true;
		if ((st.ldt.selector & 0xFFFCu) == 0) st.ldt.unusable = true;
		st.gdt.base = (uint32_t)sr.gdt.base; st.gdt.limit = sr.gdt.limit;
		st.idt.base = (uint32_t)sr.idt.base; st.idt.limit = sr.idt.limit;
		st.cr0 = (uint32_t)sr.cr0; st.cr2 = (uint32_t)sr.cr2; st.cr3 = (uint32_t)sr.cr3; st.cr4 = (uint32_t)sr.cr4;
		if (!CPU_IsK6()) st.nxe = (sr.efer & 0x800u) != 0;
		if (CPU_Is64BitType()) {
			st.sce = (sr.efer & 1u) != 0;
			st.lme = (sr.efer & 0x100u) != 0;
		}
		if (!(st.cr0 & 1u)) st.cpl = 0;
		else if (st.eflags & FLAG_VM) st.cpl = 3;
		else st.cpl = sr.ss.dpl;
	}

	if (rest) {
		struct kvm_debugregs d;
		if (!KVM_FetchFPU(st)) return false;
		if (ioctl(kvm.vcpu,KVM_GET_DEBUGREGS,&d) < 0) return false;

		for (unsigned int i=0;i < 4;i++) {
			st.dr[i] = (uint32_t)d.db[i];
			cpu_long.dr[i] = d.db[i];
		}
		st.dr[6] = (uint32_t)d.dr6; st.dr[7] = (uint32_t)d.dr7;

		KVM_MSRs m;
		if (ioctl(kvm.vcpu,KVM_GET_MSRS,m.h) != 4) return false;
		st.sysenter_cs = (uint32_t)m.e[0].data;
		st.sysenter_esp = (uint32_t)m.e[1].data;
		st.sysenter_eip = (uint32_t)m.e[2].data;
		cpu_long.sysenter_esp = m.e[1].data;
		cpu_long.sysenter_eip = m.e[2].data;
		st.pat = m.e[3].data;
		if (CPU_Is64BitType()) {
			const int n = KVM_K8_MSRs(m);
			if (ioctl(kvm.vcpu,KVM_GET_MSRS,m.h) != n) return false;
			st.star = m.e[0].data; st.lstar = m.e[1].data; st.cstar = m.e[2].data;
			st.sfmask = m.e[3].data; st.kernel_gs_base = m.e[4].data;
			if (kvm_rdtscp) st.tsc_aux = m.e[5].data;
		}
	}

	CPU_SetFullState(st);

	/* The guest may have changed its page tables while it ran (and invalidated TLB entries or
	 * reloaded CR3 with the same value, which DOSBox-X does not see), so DOSBox-X's own TLB,
	 * which callbacks and devices use for linear addresses, may be out of date */
	if (regs && (st.cr0 & CR0_PAGING)) PAGING_ClearTLB();
	if (regs) kvm.tlb_count = PAGING_ClearTLBCount;
	return true;
}

/* A one-shot timer ends KVM_RUN when the time slice is up: its signal sets immediate_exit,
 * which also covers it arriving just before KVM_RUN */
static struct {
	bool		created = false;
	timer_t		timer;
	uint64_t	deadline = 0;	/* KVM host time: when it fires, nanoseconds (PIC_HostTimeNow()), 0 = disarmed */
	volatile sig_atomic_t fired = 0;	/* it fired, maybe outside KVM_RUN (see KVM_Run()) */
} kvm_timer;

static void KVM_TimerSignal(int sig) {
	(void)sig;
	kvm_timer.fired = 1;
	if (kvm.run != NULL) kvm.run->immediate_exit = 1;
}

static bool KVM_TimerCreate(void) {
	struct sigaction sa;
	memset(&sa,0,sizeof(sa));
	sa.sa_handler = KVM_TimerSignal;
	sa.sa_flags = SA_RESTART; /* other system calls the signal interrupts carry on */
	sigemptyset(&sa.sa_mask);
	const int sig = SIGRTMIN + 4;
	if (sigaction(sig,&sa,NULL) < 0) return false;

	struct sigevent sev;
	memset(&sev,0,sizeof(sev));
	sev.sigev_notify = SIGEV_THREAD_ID;
	sev.sigev_signo = sig;
	sev.sigev_notify_thread_id = (pid_t)syscall(SYS_gettid); /* the thread that runs the vCPU */
	if (timer_create(CLOCK_MONOTONIC,&sev,&kvm_timer.timer) < 0) return false;
	kvm_timer.created = true;
	return true;
}

/* Arm the timer to fire 'ns' nanoseconds from now (KVM host time), unless it already fires
 * about then: the timer is armed once per slice, not for every KVM_RUN. It is moved earlier when
 * the slice gets shorter (an earlier PIC event), and later when it would fire more than a
 * quarter of the time early (at least 20 us): the exits during the slice are not charged to the
 * guest (KVM_Overhead()), so the slice takes longer than its budget, and a timer firing early
 * costs an exit of its own. */
static void KVM_TimerArm(uint64_t ns) {
	const uint64_t deadline = PIC_HostTimeNow() + ns; /* KVM host time: nanoseconds */
	if (kvm_timer.deadline != 0 && kvm_timer.deadline <= deadline &&
		deadline - kvm_timer.deadline <= std::max(ns / 4u,(uint64_t)20000u)) return;

	/* PIC_HostTimeNow() is CLOCK_MONOTONIC (steady_clock), so the deadline is absolute */
	struct itimerspec its;
	memset(&its,0,sizeof(its));
	its.it_value.tv_sec = (time_t)(deadline / 1000000000u);
	its.it_value.tv_nsec = (long)(deadline % 1000000000u);
	timer_settime(kvm_timer.timer,TIMER_ABSTIME,&its,NULL);
	kvm_timer.deadline = deadline;
}

static void KVM_TimerDisarm(void) {
	if (kvm_timer.deadline == 0) return;
	struct itimerspec its;
	memset(&its,0,sizeof(its));
	timer_settime(kvm_timer.timer,0,&its,NULL);
	kvm_timer.deadline = 0;
	kvm_timer.fired = 0;
	if (kvm.run != NULL) kvm.run->immediate_exit = 0;
}

static void KVM_FlushWrites(void);
static void KVM_HandleIO(void);
static void KVM_HandleMMIO(void);
#ifdef KVM_CAP_X86_USER_SPACE_MSR
static void KVM_HandleMSR(void);
#endif

/* The I/O or MMIO access of an exit that came when the emulated time had run out (see KVM_Run())
 * is done after the events that were due, before anything else uses the vCPU or the exit data */
static void KVM_HandleDeferredAccess(void) {
	const uint32_t reason = kvm.deferred_access;
	if (reason == 0) return;
	kvm.deferred_access = 0;
	if (reason == KVM_EXIT_IO) KVM_HandleIO();
	else KVM_HandleMMIO();
}

/* Finish the instruction of the last I/O or MMIO exit without running anything else: KVM_RUN
 * with immediate_exit set (the method the KVM API documentation gives), until it returns EINTR.
 * A string instruction with a REP prefix exits again for each further element, which is
 * handled here too. Before the state leaves the vCPU or the core returns. */
static void KVM_CompletePending(void) {
	KVM_HandleDeferredAccess();
	while (kvm.pending) {
		kvm.pending = false;
		kvm.run->immediate_exit = 1;
		const int r = ioctl(kvm.vcpu,KVM_RUN,0);
		kvm.run->immediate_exit = 0;
		KVM_FlushWrites();
		if (r == 0 && kvm.run->exit_reason == KVM_EXIT_MMIO) {
			kvm.mmio++;
			KVM_HandleMMIO();
			kvm.pending = true;
		}
		else if (r == 0 && kvm.run->exit_reason == KVM_EXIT_IO) {
			kvm.io++;
			KVM_HandleIO();
			kvm.pending = true;
		}
	}
}

/* CPU_SyncState() (full) and CPU_SyncRegisters(): bring the state from the vCPU into DOSBox-X,
 * whose copy counts from then on */
static void KVM_SyncHook(bool full) {
	const bool regs = kvm.in_kvm,rest = full && kvm.rest_in_kvm;
	if (!regs && !rest) return;
	KVM_CompletePending();

	kvm.in_kvm = kvm.in_kvm && !regs;
	kvm.rest_in_kvm = kvm.rest_in_kvm && !rest;
	if (!kvm.in_kvm) CPU_StateIFHook = NULL;
	if (!kvm.in_kvm && !kvm.rest_in_kvm) CPU_StateSyncHook = NULL;
	kvm.gets++;
	if (rest) kvm.event_in_flight = true;
	if (!KVM_GetState(regs,rest)) {
		LOG_MSG("KVM: cannot read the vCPU state: %s",strerror(errno));
		kvm.failed = true;
	}
}

/* The guest's interrupt flag while the registers are in the vCPU (see CPU_InterruptFlag()) */
static bool KVM_IFHook(void) {
	if (KVM_InLongMode()) {
		/* the vCPU delivers it (KVM_LongInterrupt()), and KVM says when it takes one */
		KVM_CompletePending();
		kvm.guest_if = CPU_QueuedIRQ < 0 && kvm.run->if_flag != 0 && kvm.run->ready_for_interrupt_injection != 0;
		return kvm.guest_if;
	}
	/* The timer's signal may have stopped the guest right after an STI, MOV SS or POP SS, where
	 * the CPU takes no interrupt until the next instruction is done: one delivered there can use
	 * a new SS with the old ESP. As with IF clear, KVM_RUN returns when the guest can take it. */
	if (kvm.check_shadow && kvm.guest_if) {
		struct kvm_vcpu_events ev;
		kvm.check_shadow = false;
		if (ioctl(kvm.vcpu,KVM_GET_VCPU_EVENTS,&ev) >= 0 && ev.interrupt.shadow) kvm.guest_if = false;
	}
	if (kvm.guest_if && PIC_IRQCheck) {
		/* not yet, a few instructions first, but only once: see KVM_RunFirst() */
		if (!kvm.ran_first && CPU_CycleMax < kvm_few_cycles) {
			kvm.run_first = true;
			return false;
		}
		kvm.ran_first = false;
	}
	return kvm.guest_if;
}

/* The least the auto-adjusted cycles may go down to. A cycle is a nanosecond the guest runs, and
 * on a loaded host the adjustment went down to 20000 and less for a while: 20 us of guest time
 * per emulated millisecond, in which Windows 98 could not finish a timer interrupt before the
 * next one. They nested until the VMM's stack was full, a triple fault or worse. So at least
 * 200 us, and the emulation falls behind the host's time instead. A guest that exits all the time
 * (port I/O) does not get there even on an idle host, since the exits take the host's time: for
 * it, what an idle host can do. KVM host time: nanoseconds. */
static int32_t KVM_CyclesFloor(void) {
	bool CPU_IsHLTed(void);
	/* the KVM core, or a HLT that came from it */
	CPU_Decoder * const decoder = CPU_IsHLTed() ? cpu.hlt.old_decoder : cpudecoder;
	if (decoder != &CPU_Core_KVM_Run) return CPU_CyclesAutoFloor();
	if (kvm_vga.active || kvm.failed) return CPU_CYCLES_LOWER_LIMIT;
	uint64_t ns = kvm_min_guest_ns;
	const uint64_t all = kvm.ran_ns + kvm.overhead_ns;
	if (all != 0) ns = std::min(ns,(uint64_t)(900000.0 * (double)kvm.ran_ns / (double)all));
	ns = ns * (uint64_t)CPU_CyclePercUsed / 100u;
	return std::max((int32_t)ns,(int32_t)CPU_CYCLES_LOWER_LIMIT);
}

/* The page tables may change while the registers are in DOSBox-X: an emulated core runs the guest
 * (INVLPG, a CR3 reload), or DOSBox-X changes them itself (its EMM386 mapping EMS pages). Either
 * calls PAGING_ClearTLB(), but the vCPU's TLB still holds the old translations, and KVM does not
 * flush it when it gets the same CR3 again: KVM_EnterState() compares the count of the calls.
 * Setting the special registers with another CR3 makes KVM reset the vCPU's MMU context and flush
 * the guest's TLB; then they are set as they are. */
static bool KVM_FlushGuestTLB(void) {
	struct kvm_sregs sr;
	if (kvm.sync_regs) KVM_ClearIRQBitmap();
	if (kvm.sync_regs) sr = kvm.run->s.regs.sregs; /* the vCPU's, or what goes into it next */
	else if (ioctl(kvm.vcpu,KVM_GET_SREGS,&sr) < 0) return false;
	struct kvm_sregs other = sr;
	other.cr3 ^= 0x1000u;
	if (ioctl(kvm.vcpu,KVM_SET_SREGS,&other) < 0 || ioctl(kvm.vcpu,KVM_SET_SREGS,&sr) < 0) return false;
	if (kvm.sync_regs) kvm.run->kvm_dirty_regs &= ~(uint64_t)KVM_SYNC_X86_SREGS;
	return true;
}

/* Make the vCPU's copy of the state the one that counts */
static bool KVM_EnterState(void) {
	if (kvm.in_kvm && kvm.rest_in_kvm) return true;
	const bool regs = !kvm.in_kvm,rest = !kvm.rest_in_kvm;
	kvm.puts++;
	if (!KVM_PutState(regs,rest)) return false;
	if (regs) {
		kvm.guest_if = (reg_flags & FLAG_IF) != 0;
		kvm.check_shadow = false;
		if ((cpu.cr0 & CR0_PAGING) && kvm.tlb_count != PAGING_ClearTLBCount) kvm.flush_tlb = true;
	}
	kvm.in_kvm = true;
	kvm.rest_in_kvm = true;
	CPU_StateSyncHook = KVM_SyncHook;
	CPU_StateIFHook = KVM_IFHook;
	return true;
}

/* Give up: log why, and run the normal core from now on */
static Bits KVM_Fail(const std::string &why) {
	CPU_SyncState();
	if (cpu_long.active) {
		char tmp[160],code[3*16+1] = "";
		for (unsigned int i=0;i < 16;i++) {
			uint64_t pa;
			if (!PAGING_LongTranslate(cpu_long.seg[cs].l ? cpu_long.rip + i : (uint32_t)(cpu_long.seg[cs].base + cpu_long.rip + i),pa)) break;
			sprintf(code+i*3,"%02x ",(pa >> 32u) ? physdev_readb((PhysPt64)pa) : phys_readb((PhysPt)pa));
		}
		snprintf(tmp,sizeof(tmp)," At %04x:%016llx, code %s",(unsigned int)cpu_long.seg[cs].selector,(unsigned long long)cpu_long.rip,code);
		LOG_MSG("KVM: the guest is in 64-bit mode.%s",tmp);
	}
	LOG_MSG("KVM: %s. Switching to the normal core.",why.c_str());
	if (!kvm.failed && !cpu_long.active) {
		char code[3*16+1] = "";
		for (unsigned int i=0;i < 16;i++) {
			uint8_t b = 0;
			if (mem_readb_checked((LinearPt)(SegPhys(cs)+((reg_eip+i)&(cpu.code.big?0xFFFFFFFFu:0xFFFFu))),&b)) break;
			sprintf(code+i*3,"%02x ",b);
		}
		LOG_MSG("KVM: at %04x:%08x (linear %08x) CR0=%08x EFLAGS=%08x code %s",(unsigned int)SegValue(cs),
			(unsigned int)reg_eip,(unsigned int)(SegPhys(cs)+reg_eip),(unsigned int)cpu.cr0,(unsigned int)reg_flags,code);
	}
	KVM_ShadowStore(); /* the normal core uses VGA memory through the memory handlers */
	kvm_shadow.active = false;
	kvm.failed = true;
	kvm.in_kvm = false;
	kvm.rest_in_kvm = false;
	CPU_StateSyncHook = NULL;
	CPU_StateIFHook = NULL;
	cpudecoder = &CPU_Core_Normal_Run;
	if (cpu_long.active) CPU_LongCheckCore();
	void menu_update_core(void);
	menu_update_core(); /* the CPU core menu shows the normal core now */
	return CBRET_NONE;
}

/* How many writes are queued in the coalesced MMIO ring */
static uint32_t KVM_QueuedWrites(void) {
	const struct kvm_coalesced_mmio_ring *ring = kvm.ring;
	if (ring == NULL) return 0;
	return (ring->last + kvm.ring_max - ring->first) % kvm.ring_max;
}

/* Apply the writes KVM queued (coalesced MMIO) since the last time, in order. Called as soon as
 * KVM_RUN returns, before anything else: the guest's later accesses (reads exit) and anything
 * DOSBox-X does with the device then see them. */
/* Port I/O exits per port, reads [0] and writes [1], for the statistics logged at exit: the
 * ports a guest polls or writes most are where port I/O exits cost the most time */
static uint32_t kvm_port_exits[2][0x10000];

static void KVM_FlushWrites(void) {
	struct kvm_coalesced_mmio_ring *ring = kvm.ring;
	if (ring == NULL) return;

	uint64_t vga_writes = 0;
	while (ring->first != ring->last) {
		const struct kvm_coalesced_mmio &w = ring->coalesced_mmio[ring->first];
		const PhysPt64 a = (PhysPt64)w.phys_addr;
		if (!w.pio && KVM_VideoDevice(a)) vga_writes++;
		if (w.pio) { /* a port write (coalesced PIO) */
			const Bitu port = (Bitu)w.phys_addr;
			switch (w.len) {
				case 1: IO_WriteB_Checked(port,w.data[0]); break;
				case 2: IO_WriteW_Checked(port,host_readw((HostPt)w.data)); break;
				case 4: IO_WriteD_Checked(port,host_readd((HostPt)w.data)); break;
			}
		}
		else switch (w.len) {
			case 1: physdev_writeb(a,w.data[0]); break;
			case 2: physdev_writew(a,host_readw((HostPt)w.data)); break;
			case 4: physdev_writed(a,host_readd((HostPt)w.data)); break;
			case 8: physdev_writed(a,host_readd((HostPt)w.data)); physdev_writed(a+4u,host_readd((HostPt)w.data+4)); break;
			default: for (uint32_t i=0;i < w.len && i < 8;i++) physdev_writeb(a+i,w.data[i]); break;
		}
		__sync_synchronize();
		ring->first = (ring->first + 1u) % kvm.ring_max;
		kvm.coalesced++;
	}

	/* KVM host time: nanoseconds, a write of a string instruction or of one instruction each */
	if (vga_writes != 0)
		kvm_vga.vga_ns += vga_writes * kvm.queued_write;
}

static void KVM_HandleIO(void) {
	struct kvm_run *run = kvm.run;
	uint8_t *data = (uint8_t*)run + run->io.data_offset;

	kvm_port_exits[run->io.direction == KVM_EXIT_IO_OUT ? 1 : 0][run->io.port]++;

	for (uint32_t n=0;n < run->io.count;n++,data += run->io.size) {
		if (run->io.direction == KVM_EXIT_IO_OUT) {
			switch (run->io.size) {
				case 1: IO_WriteB_Checked(run->io.port,data[0]); break;
				case 2: IO_WriteW_Checked(run->io.port,(uint16_t)(data[0] | (data[1] << 8u))); break;
				case 4: IO_WriteD_Checked(run->io.port,(uint32_t)data[0] | ((uint32_t)data[1] << 8u) |
						((uint32_t)data[2] << 16u) | ((uint32_t)data[3] << 24u)); break;
			}
		}
		else {
			switch (run->io.size) {
				case 1: data[0] = IO_ReadB_Checked(run->io.port); break;
				case 2: { const uint16_t v = IO_ReadW_Checked(run->io.port); data[0] = (uint8_t)v; data[1] = (uint8_t)(v >> 8u); break; }
				case 4: { const uint32_t v = IO_ReadD_Checked(run->io.port);
					data[0] = (uint8_t)v; data[1] = (uint8_t)(v >> 8u); data[2] = (uint8_t)(v >> 16u); data[3] = (uint8_t)(v >> 24u); break; }
			}
		}
	}
}

static void KVM_HandleMMIO(void) {
	struct kvm_run *run = kvm.run;
	PhysPt64 a = (PhysPt64)run->mmio.phys_addr;
	uint8_t *data = run->mmio.data;

	/* The guest turned paging off since the slots were built, and this is its first access to an EMS page:
	 * KVM_ApplyMapChanges() maps it before the guest goes on */
	if (a < ((PhysPt64)LINK_START << 12u) && !KVM_GuestPaging())
		a = ((PhysPt64)paging.firstmb[a >> 12u] << 12u) | (a & 0xFFFu);

	/* a page whose handler was not known when the slots were built: the access below finds
	 * it, and then it may turn out to be memory that can be mapped (a PCI LFB, for example) */
	const Bitu page = (Bitu)(a >> 12u);
	const bool deferred = page < 0x100000u && (kvm_mem.deferred[page >> 6u] & ((uint64_t)1u << (page & 63u)));

	if (KVM_VideoDevice(a))
		kvm_vga.vga_ns += std::max(kvm.exit_cost[1].avg,(uint64_t)1000u); /* KVM host time: nanoseconds */

	if (run->mmio.is_write) {
		switch (run->mmio.len) {
			case 1: physdev_writeb(a,data[0]); break;
			case 2: physdev_writew(a,host_readw(data)); break;
			case 4: physdev_writed(a,host_readd(data)); break;
			case 8: physdev_writed(a,host_readd(data)); physdev_writed(a+4u,host_readd(data+4)); break;
			default: for (uint32_t i=0;i < run->mmio.len;i++) physdev_writeb(a+i,data[i]); break;
		}
	}
	else {
		switch (run->mmio.len) {
			case 1: data[0] = physdev_readb(a); break;
			case 2: host_writew(data,physdev_readw(a)); break;
			case 4: host_writed(data,physdev_readd(a)); break;
			case 8: host_writed(data,physdev_readd(a)); host_writed(data+4,physdev_readd(a+4u)); break;
			default: for (uint32_t i=0;i < run->mmio.len;i++) data[i] = physdev_readb(a+i); break;
		}
	}

	if (deferred && MEM_PageHandlerKnown(page)) {
		kvm_mem.deferred[page >> 6u] &= ~((uint64_t)1u << (page & 63u));
		KVM_MarkDirty(page,page);
	}
}

/* #BP: the INT3 prefix of a callback instruction, a debugger breakpoint, or the guest's own INT3 */
static Bits KVM_HandleBreakpoint(void) {
	CPU_SyncRegisters();
	if (kvm.failed) return KVM_Fail("cannot read the vCPU state");

	/* debug.arch.pc is the linear address of the INT3 */
	const LinearPt pc = (LinearPt)kvm.run->debug.arch.pc;
	const uint32_t ip_mask = cpu.code.big ? 0xFFFFFFFFu : 0xFFFFu;
	reg_eip = (uint32_t)(pc - SegPhys(cs)) & ip_mask;

#if C_DEBUG && !C_HEAVY_DEBUG
	/* a debugger breakpoint, also one on the INT3 prefix of a callback instruction (the
	 * emulated cores check it there too) */
	FillFlags();
	if (DEBUG_Breakpoint())
		return (Bits)debugCallback;
#endif

	if (CALLBACK_Int3PrefixFollows(pc + 1u)) {
		const Bitu cb = mem_readw(pc + 3u);
		reg_eip = (reg_eip + 5u) & ip_mask; /* past INT3 + FE 38 imm16 */
		kvm.callbacks++;
		return (Bits)cb;
	}

#if C_DEBUG
	FillFlags();
	if (DEBUG_IntBreakpoint(3))
		return (Bits)debugCallback;
#endif

	/* the guest's own INT3: interrupt 3, returning to the next instruction */
	kvm.int3++;
	CPU_SW_Interrupt_NoIOPLCheck(3,(reg_eip + 1u) & ip_mask);
	return CBRET_NONE;
}

static Bits KVM_Run(void);

/* Update a cost estimate with a sample, return the estimate (KVM host time: nanoseconds): the
 * average over about the last 64 samples, of those that took at most four times the shortest
 * seen if 'filter' is set (so that samples with more guest execution in them hardly count),
 * at most 20 us */
static uint64_t KVM_Estimate(decltype(kvm.exit_cost[0]) &c,uint64_t sample,bool filter) {
	if (c.min == 0 || sample < c.min) c.min = sample;
	if (!filter || sample <= c.min * 4u) c.avg = (c.avg == 0) ? sample : (c.avg - c.avg / 64u + sample / 64u);
	return std::min(c.avg,(uint64_t)20000u);
}

/* The cost of going into the guest and out again is host time the guest did not run. Charged
 * as guest time, it would make every exit cost thousands of cycles where an emulated core
 * counts one instruction, so an exit-heavy guest (VGA memory, port I/O) would crawl at low
 * cycle counts. The same goes for the writes queued in the coalesced MMIO ring, which KVM
 * handles itself within KVM_RUN: a write instruction is an exit of its own, while a string
 * instruction's writes are queued by KVM's instruction emulator in one go, several times
 * cheaper each. Estimated for each kind of exit that comes back at once (port I/O, MMIO, which
 * KVM decodes and emulates and so costs more, a callback, HLT, an interrupt window) from the
 * KVM_RUNs that ended with it and queued no writes. A queued write counts as what a write instruction's exit costs
 * (measured once, see KVM_MeasureQueuedWrite()), so a string instruction's writes take all of
 * the KVM_RUN's time and the guest's other work is what is left. (Estimated from the KVM_RUNs
 * themselves, the cost of a queued write came out differently from run to run: the shortest
 * sample, which decided which samples counted, fell to nearly nothing, and the estimate stayed
 * where it was then, 250 to 900 ns; Quake's timedemo varied between 240 and 440 fps with
 * that.) Returns how many of the 'elapsed' nanoseconds (KVM host time) of the
 * KVM_RUN were not guest execution, counting at most 'max_ran' as guest execution. */
static uint64_t KVM_Overhead(int r,uint64_t elapsed,uint64_t max_ran) {
	uint64_t overhead = 0; /* KVM host time: nanoseconds */
	int i = -1;

	if (r >= 0) {
		switch (kvm.run->exit_reason) {
			case KVM_EXIT_IO:	i = 0; break;
			case KVM_EXIT_MMIO:	i = 1; break;
			case KVM_EXIT_DEBUG:	i = 2; break;
			case KVM_EXIT_HLT:	i = 3; break;
			case KVM_EXIT_IRQ_WINDOW_OPEN:	i = 4; break;
			/* an MMIO access that KVM failed to emulate costs about what an MMIO exit does */
			case KVM_EXIT_INTERNAL_ERROR:
				i = (kvm.run->internal.suberror == KVM_INTERNAL_ERROR_EMULATION) ? 1 : -1;
				break;
			default:		i = -1; break;
		}
		if (i >= 0) {
			if (KVM_QueuedWrites() == 0) overhead = KVM_Estimate(kvm.exit_cost[i],elapsed,true);
			else overhead = std::min(kvm.exit_cost[i].avg,(uint64_t)20000u);
		}
	}
	kvm.last_exit_cost = overhead;

	/* KVM host time: nanoseconds */
	overhead += (uint64_t)KVM_QueuedWrites() * kvm.queued_write;

	/* Host jitter: now and then going into the guest and out again takes a few microseconds
	 * longer (a host interrupt, cache misses), which counted as guest time, while a quicker
	 * one took nothing off. A guest that exits all the time (polling 3DAh for the retrace, port
	 * I/O) gets few guest nanoseconds per emulated millisecond at cycles=max, so 2 us were 50 us
	 * of emulated time at once, most of a vertical retrace, and the guest missed it. So a short
	 * KVM_RUN (a port I/O, MMIO, callback or interrupt window exit within a few exit costs) is
	 * charged at most twice what such KVM_RUNs ran lately, plus 200 ns. The average follows the capped values,
	 * so that a guest that does more between its exits gets there within a few dozen exits.
	 * KVM host time: nanoseconds. */
	uint64_t ran = std::min(elapsed - std::min(elapsed,overhead),max_ran);
	if (CPU_CycleAutoAdjust) kvm.exit_credit = 0;
	if (i >= 0 && i != 3 && kvm.last_exit_cost != 0 && elapsed < 4u * kvm.last_exit_cost) {
		/* With fixed cycles an emulated millisecond may have only a few microseconds for the guest,
		 * and charging the exits that took longer than the estimate, while a quicker one took
		 * nothing off, cost the guest most of them: it got a fraction of its cycles. So quicker
		 * exits pay for slower ones, up to 20 us. Not at cycles=max, where the cycles follow what the
		 * host can do. The limit 'max_ran' comes after the cost of the exit is taken off: the other way
		 * round a guest with little left of its time slice was charged nothing for what it ran, and the
		 * delay loops of Windows 95 took too little emulated time ("Windows protection error").
		 * KVM host time: nanoseconds. */
		if (!CPU_CycleAutoAdjust) {
			const int64_t left = std::min((int64_t)elapsed - (int64_t)overhead,(int64_t)max_ran) + kvm.exit_credit;
			kvm.exit_credit = std::max(std::min(left,(int64_t)0),(int64_t)-20000);
			ran = (uint64_t)std::max(left,(int64_t)0);
		}
		const uint64_t cap = 2u * kvm.exit_guest + 200u;
		ran = std::min(ran,cap);
		if (ran >= kvm.exit_guest) kvm.exit_guest += (ran - kvm.exit_guest) / 16u;
		else kvm.exit_guest -= (kvm.exit_guest - ran) / 16u;
	}
	/* The slice timer ended a KVM_RUN that queued writes: the way into the guest and out again (about
	 * half of what a port I/O exit costs) was charged to the guest. With fixed cycles again, see
	 * above. KVM host time: nanoseconds. */
	if (!CPU_CycleAutoAdjust && r < 0 && KVM_QueuedWrites() != 0) {
		const uint64_t cost = overhead + kvm.exit_cost[0].avg / 2u;
		const uint64_t most = std::min(elapsed,max_ran);
		ran = std::min(ran,most - std::min(most,cost));
	}
	overhead = elapsed - ran;

	return overhead;
}

/* The guest's TSC is the host's and goes on during the exits, which are not the guest's time. With auto-adjusted cycles
 * from a time when the guest ran without exits, a guest that then polls a port gets a fraction of the emulated time that
 * passes for the host, until the adjustment follows after up to 250 ms. Linux measures its TSC with the PIT in 5 ms: it
 * saw 18 GHz on a CPU with 4 GHz. So the emulated time goes on at least as fast as the host's while the guest runs:
 * CPU_CycleMax cycles are an emulated millisecond (or less of the host's time with cycles=max 50%, for example).
 * With fixed cycles too: a guest that only polls a port or the keyboard has little time of its own per exit, and with
 * many cycles per millisecond an emulated second took several of the host's (12 with INT 16h and 200000 cycles).
 * KVM host time: nanoseconds, ran is KVM_RUN with the exit. */
static void KVM_KeepUp(uint64_t mark,uint64_t ran,cpu_cycles_count_t charged) {
	static uint64_t last = 0; /* KVM host time: nanoseconds, the end of the last KVM_RUN */
	/* the handling of the last exit too, but not the work of a device or the renderer. KVM host time: nanoseconds */
	const uint64_t between = (mark > last && mark - last < 10000u) ? (mark - last) : 0;
	last = PIC_HostTimeNow();
	/* the cycles that the last access took as the delay of the I/O port count too */
	static Bits last_delay = 0;
	const Bits delay = (Bits)CPU_IODelayRemoved - last_delay;
	last_delay = (Bits)CPU_IODelayRemoved;
	if (delay > 0) charged += (cpu_cycles_count_t)delay;
	const uint64_t perc = CPU_CycleAutoAdjust ? (uint64_t)std::max((Bits)CPU_CyclePercUsed,(Bits)0) : 100u;
	if (perc == 0) return;
	/* KVM host time, nanoseconds to cycles */
	const cpu_cycles_count_t least = (cpu_cycles_count_t)(((ran + between) * (uint64_t)CPU_CycleMax) / (10000u * perc));
	/* With fixed cycles the guest may use the host less than all the time. What it ran ahead of the host's time, up to
	 * an emulated millisecond, pays for the exits first: only a guest that falls behind is charged for them. */
	static cpu_cycles_count_t ahead = 0;
	if (CPU_CycleAutoAdjust) ahead = 0;
	ahead = std::min(ahead + charged - least,CPU_CycleMax);
	if (ahead < 0) {
		CPU_Cycles += ahead;
		ahead = 0;
	}
}

/* Does the guest poll a port, by the KVM_RUN that ended with 'r': the fifth read of the same port in a row or later? */
static bool KVM_Polls(int r) {
	static unsigned int port = 0,times = 0;
	if (r < 0) return false; /* the slice timer, says nothing */
	if (kvm.run->exit_reason != KVM_EXIT_IO || kvm.run->io.direction != KVM_EXIT_IO_IN) {
		times = 0;
		return false;
	}
	if (kvm.run->io.port != port) {
		port = kvm.run->io.port;
		times = 0;
	}
	return ++times >= 5u;
}

/* KVM exits for each element of a REP OUTS (it batches REP INS) and enters the guest again for the next one: about 10 us
 * for each word, 0.2 MB/s to a network card. After a few of them the rest is done here, up to the end of the page that the
 * instruction reads from, while there is emulated time left, which the I/O delay takes. The guest has just used that page
 * and the port, so neither can fault. The last element is left to KVM, which ends the instruction. */
static void KVM_RepOut(void) {
	struct kvm_run *run = kvm.run;
	static uint64_t last_rip = 0,last_rcx = 0;
	static unsigned int last_port = 0,times = 0;
	if (!kvm.sync_regs || run->io.direction != KVM_EXIT_IO_OUT || run->io.count != 1) {
		times = 0;
		return;
	}
	const uint64_t rip = run->s.regs.regs.rip,rcx = run->s.regs.regs.rcx;
	const unsigned int port = run->io.port,size = run->io.size;
	if (rip == last_rip && port == last_port && rcx + 1u == last_rcx) times++;
	else times = 0;
	last_rip = rip;
	last_rcx = rcx;
	last_port = port;
	if (times < 3 || (rcx & 0xffffu) < 8u || CPU_Cycles <= 0 || KVM_InLongMode()) return;
	times = 0;

	CPU_SyncRegisters(); /* finishes this element */
	if (kvm.failed || (reg_flags & FLAG_TF) || reg_dx != port) return;

	/* is it REP OUTS, or a loop with OUT? */
	bool rep = false,a32 = cpu.code.big,o32 = cpu.code.big;
	SegNames seg = ds;
	uint8_t op = 0;
	for (uint32_t i=0;i < 15;i++) {
		if (mem_readb_checked((PhysPt)(SegPhys(cs) + reg_eip + i),&op)) return;
		if (op == 0xF2 || op == 0xF3) rep = true;
		else if (op == 0x66) o32 = !cpu.code.big;
		else if (op == 0x67) a32 = !cpu.code.big;
		else if (op == 0x26) seg = es;
		else if (op == 0x2E) seg = cs;
		else if (op == 0x36) seg = ss;
		else if (op == 0x3E) seg = ds;
		else if (op == 0x64) seg = fs;
		else if (op == 0x65) seg = gs;
		else break;
	}
	if (!rep || (op != 0x6E && op != 0x6F) || size != (op == 0x6E ? 1u : o32 ? 4u : 2u)) return;

	const uint32_t mask = a32 ? 0xffffffffu : 0xffffu;
	const uint32_t step = (uint32_t)(cpu.direction * (int)size);
	uint32_t index = reg_esi & mask,count = reg_ecx & mask;
	/* the element before this one, which the guest has read */
	const uint32_t page = (uint32_t)(SegPhys(seg) + ((index - step) & mask)) >> 12u;
	while (count > 1 && CPU_Cycles > 0) {
		const uint32_t lin = (uint32_t)SegPhys(seg) + index;
		if ((lin >> 12u) != page || ((lin + size - 1u) >> 12u) != page) break;
		if (Segs.expanddown[seg] || index > mask - (size - 1u) || index + size - 1u > SegLimit(seg)) break;
		if (size == 1) {
			uint8_t v;
			if (mem_readb_checked(lin,&v)) break;
			IO_WriteB_Checked(port,v);
		}
		else if (size == 2) {
			uint16_t v;
			if (mem_readw_checked(lin,&v)) break;
			IO_WriteW_Checked(port,v);
		}
		else {
			uint32_t v;
			if (mem_readd_checked(lin,&v)) break;
			IO_WriteD_Checked(port,v);
		}
		index = (index + step) & mask;
		count--;
		CPU_Cycles--;
	}
	reg_esi = (reg_esi & ~mask) | index;
	reg_ecx = (reg_ecx & ~mask) | count;
}

/* Run the instruction that KVM could not emulate on the normal core, which accesses MMIO
 * through the page handlers, then go on in KVM. Without KVM_CAP_EXIT_ON_EMULATION_FAILURE, KVM
 * has queued a #UD for the guest, which is taken back first. (Without the capability KVM exits
 * to DOSBox-X only at CPL 0; at CPL 3 the guest gets the #UD.) */
static Bits KVM_EmulateOne(void) {
	if (!kvm.exit_on_emulation_failure) {
		struct kvm_vcpu_events ev;
		if (ioctl(kvm.vcpu,KVM_GET_VCPU_EVENTS,&ev) < 0)
			return KVM_Fail(std::string("KVM_GET_VCPU_EVENTS: ") + strerror(errno));
		if (ev.exception.nr == EXCEPTION_UD && (ev.exception.injected || ev.exception.pending)) {
			ev.exception.injected = 0;
			ev.exception.pending = 0;
			if (ioctl(kvm.vcpu,KVM_SET_VCPU_EVENTS,&ev) < 0)
				return KVM_Fail(std::string("KVM_SET_VCPU_EVENTS: ") + strerror(errno));
		}
	}
	CPU_SyncState();
	if (kvm.failed) return KVM_Fail("cannot read the vCPU state");
	if (cpu_long.active) {
		kvm.emulated++;
		CPU_LongStep();
		return CBRET_NONE;
	}
	kvm.emulated++;
	/* it is a device access (video memory or the Voodoo). KVM host time: nanoseconds */
	if (!kvm.emulate_dr) kvm_vga.vga_ns += std::max(kvm.exit_cost[1].avg,(uint64_t)1000u);

	/* one instruction, and the single step trap after it if TF is set. The normal core may
	 * change cpudecoder (the trap decoder after a POPF that sets TF), which KVM does itself. */
	CPU_Decoder * const old_decoder = cpudecoder;
	Bits ret;
	try {
		if (reg_flags & FLAG_TF) {
			ret = CPU_Core_Normal_Trap_Run();
		}
		else {
			/* The rest of the time slice goes to CPU_CycleLeft meanwhile, so that the emulated time
			 * stays right (PIC_TickIndexND()): the instruction may read a timer (HPET) */
			const cpu_cycles_count_t rest = CPU_Cycles - 1;
			CPU_CycleLeft += rest;
			CPU_Cycles = 1;
			ret = CPU_Core_Normal_Run();
			CPU_CycleLeft -= rest;
			CPU_Cycles = rest;
		}
	}
	catch (...) {
		/* a guest page fault, handled by the main loop, which also takes the rest of the time slice
		 * from CPU_CycleLeft */
		if (cpudecoder == &CPU_Core_Normal_Run || cpudecoder == &CPU_Core_Normal_Trap_Run)
			cpudecoder = old_decoder;
		throw;
	}
	if (cpudecoder == &CPU_Core_Normal_Run || cpudecoder == &CPU_Core_Normal_Trap_Run)
		cpudecoder = old_decoder;
	return ret;
}

/* Planar and unchained VGA on an emulated core (see kvm_vga) */
void CPU_Core_Dyn_X86_Cache_Init(bool enable_cache);
void CPU_Core_Dyn_X86_Cache_Reset(void);
void CPU_Core_Dynrec_Cache_Init(bool enable_cache);
void CPU_Core_Dynrec_Cache_Reset(void);
int GetDynamicType();
extern int32_t ticksDone;
extern uint32_t ticksScheduled;

/* [cpu] kvm vga core */
static void KVM_VGASetup(void) {
	const Section_prop *section = static_cast<Section_prop*>(control->GetSection("cpu"));
	const std::string which = section != NULL ? section->Get_string("kvm vga core") : "auto";

	kvm_vga.core = NULL;
	kvm_vga.trap = NULL;
	kvm_vga.dyn = 0;
	if (which == "off") return;
	if (which == "auto" || which == "dynamic") {
#if C_DYNAMIC_X86
		if (GetDynamicType() == 1) {
			kvm_vga.core = &CPU_Core_Dyn_X86_Run;
			kvm_vga.trap = &CPU_Core_Dyn_X86_Trap_Run;
			kvm_vga.dyn = 1;
		}
#endif
#if C_DYNREC
		if (kvm_vga.core == NULL && GetDynamicType() == 2) {
			kvm_vga.core = &CPU_Core_Dynrec_Run;
			kvm_vga.trap = &CPU_Core_Dynrec_Trap_Run;
			kvm_vga.dyn = 2;
		}
#endif
	}
	if (kvm_vga.core == NULL) {
		kvm_vga.core = &CPU_Core_Normal_Run;
		kvm_vga.trap = &CPU_Core_Normal_Trap_Run;
	}
}

/* The guest runs in generated code at the moment (see CPU_DecoderIsDynamic()) */
bool CPU_Core_KVM_OnDynamicCore(void) {
	return kvm_vga.active && kvm_vga.dyn != 0;
}

/* The guest's TSC goes on at KVM's rate (the host's) on the emulated core too, but with the emulated time. That comes in
 * bursts there: some emulated milliseconds in a fraction of one of the host's, then a sleep. With the host's TSC, Linux
 * measured 0.4 to 2 GHz against the PIT on a host with 4 GHz. */
static int64_t KVM_HeldTSC(void);
static bool KVM_VGA_RDTSC(int64_t &tsc) {
	if (!kvm.tsc_held || (!kvm_vga.active && !kvm.x87) || cpudecoder != &CPU_Core_KVM_Run) return false;
	tsc = KVM_HeldTSC();
	return true;
}

/* The vCPU's TSC */
static bool KVM_ReadTSC(int64_t &tsc) {
	alignas(8) uint8_t buf[sizeof(struct kvm_msrs) + sizeof(struct kvm_msr_entry)];
	memset(buf,0,sizeof(buf));
	struct kvm_msrs *msrs = (struct kvm_msrs*)buf;
	struct kvm_msr_entry *e = (struct kvm_msr_entry*)(buf + sizeof(struct kvm_msrs));
	msrs->nmsrs = 1;
	e->index = 0x10; /* IA32_TIME_STAMP_COUNTER */
	if (ioctl(kvm.vcpu,KVM_GET_MSRS,msrs) != 1) return false;
	tsc = (int64_t)e->data;
	return true;
}

/* Make the vCPU's TSC the host's plus kvm.tsc_offset. By KVM's offset where the kernel has it (5.16): KVM takes a
 * write to the MSR within a second of what it expects for an attempt to synchronize vCPUs and may ignore it. */
static bool KVM_WriteTSC(void) {
#ifdef KVM_VCPU_TSC_CTRL
	uint64_t offset = 0;
	struct kvm_device_attr attr;
	memset(&attr,0,sizeof(attr));
	attr.group = KVM_VCPU_TSC_CTRL;
	attr.attr = KVM_VCPU_TSC_OFFSET;
	attr.addr = (uint64_t)(uintptr_t)&offset;
	int64_t now;
	if (ioctl(kvm.vcpu,KVM_GET_DEVICE_ATTR,&attr) == 0 && KVM_ReadTSC(now)) {
		offset += (uint64_t)((int64_t)__rdtsc() + kvm.tsc_offset - now);
		if (ioctl(kvm.vcpu,KVM_SET_DEVICE_ATTR,&attr) == 0) return true;
	}
#endif
	alignas(8) uint8_t buf[sizeof(struct kvm_msrs) + sizeof(struct kvm_msr_entry)];
	memset(buf,0,sizeof(buf));
	struct kvm_msrs *msrs = (struct kvm_msrs*)buf;
	struct kvm_msr_entry *e = (struct kvm_msr_entry*)(buf + sizeof(struct kvm_msrs));
	msrs->nmsrs = 1;
	e->index = 0x10;
	e->data = (uint64_t)((int64_t)__rdtsc() + kvm.tsc_offset);
	return ioctl(kvm.vcpu,KVM_SET_MSRS,msrs) == 1;
}

/* what it is by the emulated time, which goes on in a HLT */
static int64_t KVM_HeldTSC(void) {
	static const int khz = ioctl(kvm.vcpu,KVM_GET_TSC_KHZ,0);
	const pic_tickindex_t ms = PIC_FullIndex() - kvm.tsc_time;
	kvm.tsc_last = std::max(kvm.tsc_last,kvm.tsc_value + ((khz > 0 && ms > 0) ? (int64_t)(ms * (pic_tickindex_t)khz) : 0));
	return kvm.tsc_last;
}

static void KVM_StartTSC(void) {
	kvm.tsc_offset = KVM_HeldTSC() - (int64_t)__rdtsc();
	kvm.tsc_held = false;
	kvm.set_tsc = true;
}

/* The guest's TSC is the host's and goes on while the emulated time falls behind the host's, because the host is busy or
 * the guest needs longer than an emulated millisecond has. Linux measured up to 11 GHz against the PIT and the ACPI timer on
 * a CPU with 4 GHz, and its clock and waits were three times too slow. So before each KVM_RUN the guest's TSC is put where
 * the emulated time is, if it is more than 0.2 ms off: forward as far as it takes, back only to what it was when the guest
 * was last left, since the guest may have read it until then. Less than 20 us back is not worth the two ioctls (with
 * each microsecond of it Windows 95 and 98 took 2 to 3% longer to start). */
static void KVM_FollowTSC(void) {
#ifdef KVM_VCPU_TSC_CTRL
	static const int khz = ioctl(kvm.vcpu,KVM_GET_TSC_KHZ,0);
	static bool usable = khz > 0;
	if (!usable) return;

	const uint64_t host = __rdtsc();
	if (host < kvm.tsc_left) kvm.tsc_follow = false; /* the host slept and its TSC began again */
	const double ahead = (double)((int64_t)host - kvm.tsc_back) - (double)PIC_FullIndex() * khz;
	if (!kvm.tsc_follow) {
		kvm.tsc_base = ahead;
		kvm.tsc_follow = true;
		return;
	}
	const double off = ahead - kvm.tsc_base;
	if (fabs(off) <= khz * 0.2 || kvm.tsc_left == 0 || host <= kvm.tsc_left) return;
	const int64_t back = (int64_t)std::min(off,(double)(host - kvm.tsc_left));
	if (back >= 0 && back < khz / 50) return;

	uint64_t offset = 0;
	struct kvm_device_attr attr;
	memset(&attr,0,sizeof(attr));
	attr.group = KVM_VCPU_TSC_CTRL;
	attr.attr = KVM_VCPU_TSC_OFFSET;
	attr.addr = (uint64_t)(uintptr_t)&offset;
	if (ioctl(kvm.vcpu,KVM_GET_DEVICE_ATTR,&attr) == 0) {
		offset -= (uint64_t)back;
		if (ioctl(kvm.vcpu,KVM_SET_DEVICE_ATTR,&attr) == 0) {
			kvm.tsc_back += back;
			return;
		}
	}
	usable = false; /* a kernel before 5.16 */
#endif
}

bool KVM_GetTSC(int64_t &tsc) {
	bool CPU_IsHLTed(void);
	/* also while the guest is halted, which is another decoder */
	if ((CPU_IsHLTed() ? cpu.hlt.old_decoder : cpudecoder) != &CPU_Core_KVM_Run || kvm.failed) return false;
	if (kvm.tsc_held) {
		tsc = KVM_HeldTSC();
		return true;
	}
	if (kvm.set_tsc) {
		tsc = (int64_t)__rdtsc() + kvm.tsc_offset;
		return true;
	}
	return KVM_ReadTSC(tsc);
}

void KVM_SetTSC(int64_t tsc,double when) {
	kvm.tsc_held = true;
	kvm.tsc_value = kvm.tsc_last = tsc;
	kvm.tsc_time = (pic_tickindex_t)when;
}

void KVM_HoldTSC(void) {
	int64_t tsc;
	if (KVM_GetTSC(tsc)) KVM_SetTSC(tsc,(double)PIC_FullIndex());
}

/* With auto-adjusted cycles, the cycles per millisecond are KVM host time (nanoseconds) under
 * KVM and instructions on the emulated core: each keeps its own, and the cycles left in the
 * current millisecond are scaled. The auto-adjustment starts over. */
static void KVM_VGASwapCycles(cpu_cycles_count_t &save,cpu_cycles_count_t to) {
	if (!CPU_CycleAutoAdjust) return;
	save = CPU_CycleMax;
	if (to <= 0) to = CPU_CycleMax;
	if (CPU_CycleMax > 0) {
		CPU_Cycles = (cpu_cycles_count_t)(((int64_t)CPU_Cycles * (int64_t)to) / (int64_t)CPU_CycleMax);
		CPU_CycleLeft = (cpu_cycles_count_t)(((int64_t)CPU_CycleLeft * (int64_t)to) / (int64_t)CPU_CycleMax);
	}
	CPU_CycleMax = to;
	ticksDone = 0;
	ticksScheduled = 0;
	CPU_IODelayRemoved = 0;
}

static void KVM_VGAStart(void) {
	CPU_SyncState();
	if (kvm.failed || cpu_long.active) return; /* in long mode there is no core for a while of video memory */
	/* an x87 exception that the guest has not come to wait for yet, see KVM_X87Stopped() */
	if (!(cpu.cr0 & (CR0_NUMERICERROR|CR0_TASKSWITCH|CR0_FPUEMULATION)) && FPU_UnmaskedExceptionPending()) FPU_RaiseIRQ();
	/* the trap flag single steps natively under KVM */
	if (reg_flags & FLAG_TF) return;

	/* the guest's TSC goes on from what it is in KVM, see KVM_VGA_RDTSC() */
	KVM_HoldTSC();
	if (!kvm.tsc_held) return;

#if C_DYNAMIC_X86
	if (kvm_vga.dyn == 1) CPU_Core_Dyn_X86_Cache_Init(true);
#endif
#if C_DYNREC
	if (kvm_vga.dyn == 2) CPU_Core_Dynrec_Cache_Init(true);
#endif
	/* the emulated core starts at a guess the first time, and the auto-adjustment takes it from
	 * there; not lower the next times, which it may have been adjusted to in a short stretch
	 * that mostly filled the code cache */
	KVM_VGASwapCycles(kvm_vga.kvm_cyclemax,std::max(kvm_vga.emu_cyclemax,(cpu_cycles_count_t)200000));
	CPU_RDTSCHook = KVM_VGA_RDTSC;

	kvm_vga.active = true;
	kvm_vga.check = kvm_vga.since = PIC_FullIndex();
	kvm_vga.writes = VGA_MemWriteCount;
	kvm_vga.reads = VGA_MemReadCount;
	kvm_vga.voodoo = Voodoo_MemWriteCount + Voodoo_MemReadCount;
	kvm_vga.quiet = 0;
	kvm_vga.stretches++;
}

static void KVM_VGAEnd(void) {
	if (!kvm_vga.active) return;
	kvm_vga.active = false;
	kvm_vga.emulated_ms += PIC_FullIndex() - kvm_vga.since;
	CPU_RDTSCHook = NULL;

	/* The guest changes code under KVM without DOSBox-X seeing it, and the dynamic core's code
	 * pages have page handlers of their own, which would be MMIO under KVM: the code cache is
	 * reset, which puts the page handlers back (the memory slots follow at the next KVM_RUN). */
#if C_DYNAMIC_X86
	if (kvm_vga.dyn == 1) CPU_Core_Dyn_X86_Cache_Reset();
#endif
#if C_DYNREC
	if (kvm_vga.dyn == 2) CPU_Core_Dynrec_Cache_Reset();
#endif
	KVM_VGASwapCycles(kvm_vga.emu_cyclemax,kvm_vga.kvm_cyclemax);
	kvm_vga.win_ns = 0;
	kvm_vga.vga_ns = 0;
}

/* The emulated core may set cpudecoder to itself or to its trap decoder (a POPF or IRET that
 * sets TF): the KVM core stays the decoder, and goes back to KVM for the trap flag. Anything
 * else (HLT) it leaves, which comes back to the KVM core afterwards. */
static void KVM_VGAFixDecoder(void) {
	if (cpudecoder == kvm_vga.trap) {
		cpudecoder = &CPU_Core_KVM_Run;
		KVM_VGAEnd();
	}
	else if (cpudecoder == kvm_vga.core) {
		cpudecoder = &CPU_Core_KVM_Run;
	}
}

static Bits KVM_VGARun(void) {
	Bits ret;
	try {
		ret = (*kvm_vga.core)();
	}
	catch (...) {
		/* a guest page fault, handled by the main loop */
		KVM_VGAFixDecoder();
		throw;
	}
	KVM_VGAFixDecoder();
	if (cpu_long.active) KVM_VGAEnd(); /* the guest just entered long mode */
	if (!kvm_vga.active) return ret;

	/* mode 13h runs better under KVM, with the shadow */
	VGA_ChainedShadowMap m;
	if (VGA_ChainedShadowable(m)) {
		KVM_VGAEnd();
		return ret;
	}

	const pic_tickindex_t now = PIC_FullIndex();
	if (now - kvm_vga.check >= kvm_vga_period_ms) {
		/* KVM host time, nanoseconds: what this period's video memory accesses would have
		 * cost in exits, against the emulated time it took */
		const uint64_t writes = (uint32_t)(VGA_MemWriteCount - kvm_vga.writes);
		const uint64_t reads = (uint32_t)(VGA_MemReadCount - kvm_vga.reads);
		/* a Voodoo write counts as an exit: which of them are x87 stores, an exit and more
		 * under KVM (KVM_EmulateOne()), is not known here, and taking them for queued ones
		 * made a Glide program go back and forth ten times a second */
		const uint64_t voodoo = (uint32_t)(Voodoo_MemWriteCount + Voodoo_MemReadCount - kvm_vga.voodoo);
		const uint64_t cost = writes * kvm.queued_write +
			(reads + voodoo) * std::max(kvm.exit_cost[1].avg,(uint64_t)1000u);
		const uint64_t period = (uint64_t)((now - kvm_vga.check) * 1000000.0);
		/* With auto-adjusted cycles the emulated core may be slow at first (a low cycle count,
		 * its code cache still empty), and then the guest accesses little in an emulated
		 * millisecond however much of its work that is. Compared with the time alone, it went
		 * back to KVM after each period, before the cycles could rise, and stayed at a few
		 * hundred cycles. So compare with what the guest's work would take under KVM, if that is
		 * less than the time: KVM host time, nanoseconds, about two instructions each. Less than
		 * 1% of the time is nothing to stay for. */
		uint64_t work = period;
		if (CPU_CycleAutoAdjust && cost * 100u >= period)
			work = std::min(period,cost + (uint64_t)((now - kvm_vga.check) * (double)CPU_CycleMax * 0.5));
		/* a program draws a frame at once (a Glide program its triangles) and may then compute the
		 * next one or wait for longer than a period: not back to KVM between two frames */
		if (cost * 100u < work * kvm_vga_stay_percent) kvm_vga.quiet++;
		else kvm_vga.quiet = 0;
		if (kvm_vga.quiet >= kvm_vga_quiet) {
			KVM_VGAEnd();
		}
		else {
			kvm_vga.check = now;
			kvm_vga.writes = VGA_MemWriteCount;
			kvm_vga.reads = VGA_MemReadCount;
			kvm_vga.voodoo = Voodoo_MemWriteCount + Voodoo_MemReadCount;
		}
	}
	return ret;
}

/* After a run under KVM: switch to the emulated core when video memory exits took a large share
 * of the guest's time */
static void KVM_VGACheck(void) {
	if (kvm_vga.core == NULL || kvm.failed || kvm.x87 || kvm_vga.win_ns < kvm_vga_window_ns) return;
	if (!KVM_InLongMode() && kvm_vga.vga_ns * 100u >= kvm_vga.win_ns * kvm_vga_switch_percent) KVM_VGAStart();
	kvm_vga.win_ns = 0;
	kvm_vga.vga_ns = 0;
}

/* An x87 exception that the guest has not masked, without CR0.NE (DOS, Windows 9x). The CPU then does
 * not raise #MF at the next x87 instruction that waits but stops there until an interrupt comes: on a
 * PC, IRQ 13. KVM does not tell about it. The timer's signal ends KVM_RUN and the guest stops at the
 * same instruction again, for ever. That is an AMD host; on an Intel host see kvm_dnow. */
static bool KVM_X87Stopped(void) {
	if (KVM_InLongMode()) return false;
	/* it is still where the time slice before this one ended: reading the FPU state each time takes
	 * about a microsecond */
	if (kvm.sync_regs) {
		const uint64_t rip = kvm.run->s.regs.regs.rip,last = kvm.x87_rip;
		kvm.x87_rip = rip;
		if (rip != last) return false;
	}
	struct kvm_sregs sr;
	if (kvm.sync_regs) sr.cr0 = kvm.run->s.regs.sregs.cr0;
	else if (ioctl(kvm.vcpu,KVM_GET_SREGS,&sr) < 0) return false;
	/* with CR0.TS it may be another program's */
	if (sr.cr0 & (CR0_NUMERICERROR|CR0_TASKSWITCH|CR0_FPUEMULATION)) return false;
	struct kvm_xsave x;
	if (ioctl(kvm.vcpu,KVM_GET_XSAVE,&x) < 0) return false;
	const uint32_t cw = x.region[0] & 0xffffu,sw = x.region[0] >> 16u;
	return (sw & 0x80u) != 0 && (sw & ~cw & 0x3fu) != 0;
}

/* IRQ 13 for it, and the normal core runs the guest until the exception is dealt with: the handler
 * writes to port F0h, from where on the CPU ignores the exception until FNCLEX, FNINIT or FNSAVE.
 * KVM has nothing for that. */
static bool kvm_dnow_watch_gp = false; /* an exception came: the next one may do it in ring 0, see kvm_dnow */
static void KVM_X87Start(void) {
	CPU_SyncState();
	if (kvm.failed || cpu_long.active) return;
	KVM_HoldTSC();
	if (!kvm.tsc_held) return;
	CPU_RDTSCHook = KVM_VGA_RDTSC;
	kvm.x87 = true;
	kvm.x87_ts = -1;
	kvm.x87s++;
	kvm_dnow_watch_gp = true;
	FPU_RaiseIRQ();
}

static void KVM_X87End(void) {
	kvm.x87 = false;
	CPU_RDTSCHook = NULL;
}

static Bits KVM_X87Run(void) {
	const auto fix_decoder = []() {
		/* a POPF or IRET that sets TF, see KVM_EmulateOne() */
		if (cpudecoder == &CPU_Core_Normal_Run || cpudecoder == &CPU_Core_Normal_Trap_Run)
			cpudecoder = &CPU_Core_KVM_Run;
	};
	Bits ret;
	try {
		ret = (reg_flags & FLAG_TF) ? CPU_Core_Normal_Trap_Run() : CPU_Core_Normal_Run();
	}
	catch (...) {
		/* a guest page fault, handled by the main loop */
		fix_decoder();
		throw;
	}
	fix_decoder();

	/* Windows 98 sets CR0.TS in its IRQ 13 handler, and raises the exception at the #NM of the
	 * program's next x87 instruction. If none comes for a while another program runs. */
	const pic_tickindex_t now = PIC_FullIndex();
	if (!(cpu.cr0 & CR0_TASKSWITCH)) kvm.x87_ts = -1;
	else if (kvm.x87_ts < 0) kvm.x87_ts = now;
	if (cpu_long.active || (cpu.cr0 & CR0_NUMERICERROR) || !FPU_UnmaskedExceptionPending() ||
		(kvm.x87_ts >= 0 && now - kvm.x87_ts >= 1.0)) KVM_X87End();
	return ret;
}

bool KVM_CoreInUse(void) {
	return cpudecoder == &CPU_Core_KVM_Run && !kvm.failed;
}

/* With few cycles an emulated millisecond is only a few microseconds of the guest's time (KVM host
 * time: 20000 nanoseconds at 20000 cycles), and going into the guest or a short delay on the host can
 * take all of it. Then the next timer interrupt waits already when the guest leaves the handler of the
 * last one, and the program gets nothing done in between. Cosmo's Cosmic Adventure waits for one value
 * of its tick counter, missed it and hung. So before an IRQ is delivered the guest runs a few
 * instructions on the normal core, whatever the host does.
 * Only once for each IRQ: Windows 98 waits for the timer in a loop that enables interrupts for an
 * instant (STI, NOP, CLI), and those instructions always ended with interrupts disabled. */
static Bits KVM_RunFirst(void) {
	kvm.run_first = false;
	CPU_SyncState();
	if (kvm.failed) return KVM_Fail("cannot read the vCPU state");
	if (!(reg_flags & FLAG_IF) || (reg_flags & FLAG_TF) || cpu_long.active) return CBRET_NONE;

	/* the normal core may change cpudecoder, see KVM_EmulateOne() */
	CPU_Decoder * const old_decoder = cpudecoder;
	/* The rest of the time slice (negative if it is shorter) goes to CPU_CycleLeft meanwhile, so that
	 * the emulated time stays right (PIC_TickIndexND()): the guest may read a timer */
	const cpu_cycles_count_t rest = CPU_Cycles - kvm_first_cycles;
	const auto done = [&](void) {
		CPU_CycleLeft -= rest;
		CPU_Cycles += rest;
		if (cpudecoder == &CPU_Core_Normal_Run || cpudecoder == &CPU_Core_Normal_Trap_Run) cpudecoder = old_decoder;
	};
	Bits ret;
	CPU_CycleLeft += rest;
	CPU_Cycles = kvm_first_cycles;
	try {
		ret = CPU_Core_Normal_Run();
	}
	catch (...) {
		/* a guest page fault, handled by the main loop */
		done();
		throw;
	}
	done();
	kvm.ran_first = !(reg_flags & FLAG_IF); /* otherwise the IRQ is delivered now */
	return ret;
}

Bits CPU_Core_KVM_Run(void) {
	if (kvm_vga.active) return KVM_VGARun();
	if (kvm.x87) return KVM_X87Run();
	if (kvm.run_first) return KVM_RunFirst();
	Bits r = KVM_Run();
	KVM_ShadowStore(); /* what the guest wrote to mode 13h memory, for DOSBox-X */
	if (kvm.emulate_one || kvm.emulate_dr) {
		if (r == CBRET_NONE) r = KVM_EmulateOne();
		kvm.emulate_one = kvm.emulate_dr = false;
	}
	if (r == CBRET_NONE) KVM_VGACheck();
	/* The slice timer stays armed: the core is mostly called again within microseconds (a
	 * callback, an interrupt), usually with about the same deadline, and arming and disarming
	 * it are two system calls per call. If it fires in between, the next KVM_RUN returns at
	 * once (see KVM_Run()). */
	/* An instruction of an I/O or MMIO exit may still be unfinished: the next KVM_RUN finishes
	 * it, and whatever needs the state before that syncs it, which finishes it first. */
	return r;
}

/* Writes to the PIC mask registers are queued, so DOSBox-X does not see at once that the guest lets
 * an IRQ through that was requested while it was masked. While there is such an IRQ, the guest runs
 * for a short time only before DOSBox-X looks at the queue: half as long as the IRQ has been waiting
 * already, up to 100 us of emulated time, but not less than 20 us. Many programs never unmask an IRQ
 * that some device requests, so after 60 ms (more than a period of the timer at its slowest) there is
 * no limit but the time slice. KVM host time: nanoseconds, CPU_CycleMax per emulated millisecond. */
static uint64_t KVM_MaskedIRQBudget(uint64_t budget) {
	const unsigned int irqs = PIC_MaskedRequests();
	if (irqs != 0) {
		const double now = PIC_FullIndex(); /* milliseconds */
		if ((irqs & ~kvm.masked_irqs) != 0) kvm.masked_since = now;
		const double wait = now - kvm.masked_since;
		if (wait < 60.0) {
			const double limit = std::min(wait / 2.0,0.1) * std::min((double)CPU_CycleMax,1000000.0);
			budget = std::min(budget,(uint64_t)std::max(limit,20000.0));
		}
	}
	kvm.masked_irqs = irqs;
	return budget;
}

/* 3DNow! (cputype=k6_2) on a host CPU without it, which is every one since 2011: the instructions raise #UD in the guest,
 * and KVM gives that to the guest without telling DOSBox-X. So there is a hardware breakpoint on the guest's #UD handler
 * (KVM_GUESTDBG_USE_HW_BP). When it is reached because of a 3DNow! instruction, DOSBox-X returns from the exception and
 * runs the instruction on the normal core, and what follows it for as long as there are more of them.
 *
 * The guest does not see the breakpoints, its own debug registers are kept apart by KVM. Its own breakpoints take
 * precedence. KVM does not use them while DOSBox-X has some, so they are set together with these: DR7.GD makes KVM exit when
 * the guest uses a debug register, and the instruction is run by DOSBox-X.
 *
 * The handler's address comes from the interrupt table. That is looked up before each KVM_RUN, so a guest that loads
 * another one and runs a 3DNow! instruction with no exit in between (at most a millisecond) gets the #UD. The last
 * addresses are remembered, for DOS extenders that switch between real and protected mode.
 *
 * In long mode it is the same with the 64-bit interrupt table and the 64-bit core (core_long.cpp).
 *
 * x87 exceptions without CR0.NE on an Intel host are found in the same way: VMX keeps CR0.NE set for the CPU whatever the
 * guest has there, so the guest gets #MF (INT 10h, the video BIOS in DOS) instead of stopping at the instruction until
 * IRQ 13 comes. DOSBox-X returns from it and goes on as KVM_X87Stopped() would. Windows 9x has a gate to ring 3 there, for
 * INT 10h. From ring 0 and V86 mode the CPU cannot use that one for an exception, which becomes #GP. The breakpoint on the
 * #GP handler is there only while the guest has unmasked x87 exceptions (looked up at the end of a time slice), because
 * V86 mode causes many #GP. */
static struct {
	bool		dnow = false;		/* 3DNow! has to be emulated */
	bool		x87 = false;		/* an Intel host */
	bool		active = false;		/* there are breakpoints now */
	bool		check_all = true;	/* look everything up again: at the end of a time slice */
	struct Handler {
		uint8_t		vector = 0;
		uint64_t	addr = 0;	/* linear, 0: free */
		bool		use32 = false;	/* the gate pushes 32 bits */
		uint16_t	sel = 0;	/* protected mode: the segment of the handler, */
		bool		ring3 = false;	/* and it is not ring 0 */
		uint32_t	used = 0;	/* when it was looked up last */
		int		reg = -1;	/* debug register */
	} handler[4];
	uint32_t	clock = 0;
	uint32_t	guest_dr7 = 0;		/* the guest's breakpoints */
	/* what the last lookup was made from */
	uint64_t	idt_base = 0,cr0 = 0,cr3 = 0;
	struct Gate {
		uint8_t		vector;
		bool		wanted;
		PhysPt64	at,at_high;	/* the address of the table entry, 0: none; long mode: of its second half */
		uint64_t	entry,entry_high;
	} gate[3] = {{EXCEPTION_UD,false,0,0,0,0},{EXCEPTION_MF,false,0,0,0,0},{EXCEPTION_GP,false,0,0,0,0}};
	unsigned int	unmasked = 0;		/* time slices for which to watch #GP */
	bool		long_mode = false;	/* all this is for long mode */
	uint64_t	int10_return = 0;	/* see KVM_X87Undo() */
	bool		set_again = false;	/* the breakpoints: the CPU clears DR7.GD with the exception */

	void reset(void) {
		for (auto &h : handler) h = Handler();
		guest_dr7 = 0;
		for (auto &g : gate) g.at = 0;
		int10_return = 0;
		check_all = true;
	}
} kvm_dnow;

static uint64_t KVM_ReadRAM8(const PhysPt64 addr) {
	if ((addr >> 32u) != 0) return (uint64_t)physdev_readd(addr) | ((uint64_t)physdev_readd(addr + 4u) << 32u);
	return (uint64_t)phys_readd((PhysPt)addr) | ((uint64_t)phys_readd((PhysPt)addr + 4u) << 32u);
}

/* 8 bytes of guest RAM by linear address, with the vCPU's page tables. false: not present, or no RAM */
static bool KVM_ReadLinear8(const uint64_t lin,const bool paging,PhysPt64 &phys,uint64_t &value) {
	uint64_t pa = lin;
	if ((lin & 0xFFFu) > 0xFF8u) return false; /* tables are aligned, this does not happen */
	if (paging) {
		struct kvm_translation t;
		memset(&t,0,sizeof(t));
		t.linear_address = lin;
		if (ioctl(kvm.vcpu,KVM_TRANSLATE,&t) < 0 || !t.valid) return false;
		pa = t.physical_address;
	}
	if (!MEM_A20_Enabled()) pa &= ~(uint64_t)0x100000u;
	if (pa == 0 && paging) return false;
	const uint64_t from = (pa >> 32u) != 0 ? (uint64_t)1u << 32u : 0; /* RAM is also above 4 GB */
	if (pa - from + 8u > ((uint64_t)(from ? MEM_TotalPagesAt4GB() : MEM_TotalPages()) << 12u)) return false;
	phys = pa;
	value = KVM_ReadRAM8(pa);
	return true;
}

/* INT3 exits to DOSBox-X (callback instructions, see callback.h), without breakpoints. step: also after an instruction */
static bool KVM_SetDebug(const bool step) {
	struct kvm_guest_debug dbg;
	memset(&dbg,0,sizeof(dbg));
	dbg.control = KVM_GUESTDBG_ENABLE | KVM_GUESTDBG_USE_SW_BP | (step ? KVM_GUESTDBG_SINGLESTEP : 0);
	return ioctl(kvm.vcpu,KVM_SET_GUEST_DEBUG,&dbg) >= 0;
}

/* the breakpoints of the guest and those on the handlers, in the registers the guest does not use */
static bool KVM_DnowSetBreakpoints(void) {
	struct kvm_guest_debug dbg;
	memset(&dbg,0,sizeof(dbg));
	dbg.control = KVM_GUESTDBG_ENABLE | KVM_GUESTDBG_USE_SW_BP | KVM_GUESTDBG_USE_HW_BP;

	uint64_t dr7 = 0x2400; /* GD */
	bool busy[4];
	struct kvm_debugregs d;
	if (ioctl(kvm.vcpu,KVM_GET_DEBUGREGS,&d) < 0) return false;
	kvm_dnow.guest_dr7 = (uint32_t)d.dr7;
	for (unsigned int i=0;i < 4;i++) {
		busy[i] = (kvm_dnow.guest_dr7 & (3u << (i * 2u))) != 0;
		if (busy[i]) {
			dbg.arch.debugreg[i] = d.db[i];
			dr7 |= kvm_dnow.guest_dr7 & ((3u << (i * 2u)) | (0xFu << (16u + i * 4u)));
		}
	}
	/* the ones used last first */
	typedef decltype(kvm_dnow.handler[0]) HandlerRef;
	std::remove_reference<HandlerRef>::type *order[4];
	for (unsigned int i=0;i < 4;i++) { order[i] = &kvm_dnow.handler[i]; order[i]->reg = -1; }
	std::sort(order,order + 4,[](const auto *a,const auto *b) { return (int32_t)(a->used - b->used) > 0; });
	unsigned int r = 0;
	for (auto *h : order) {
		if (h->addr == 0) continue;
		while (r < 4 && busy[r]) r++;
		if (r == 4) break;
		h->reg = (int)r;
		dbg.arch.debugreg[r] = h->addr;
		dr7 |= 1u << (r * 2u);
		r++;
	}
	dbg.arch.debugreg[7] = dr7;
	return ioctl(kvm.vcpu,KVM_SET_GUEST_DEBUG,&dbg) >= 0;
}

/* Look up the handler of one exception. again: the table may be another one. true: the breakpoints have to change */
static bool KVM_DnowFindHandler(decltype(kvm_dnow.gate[0]) &g,const struct kvm_sregs *sr,const bool again) {
	const bool long_mode = kvm_dnow.long_mode;
	const bool pmode = (sr->cr0 & 1u) != 0,paging = (sr->cr0 & CR0_PAGING) != 0;
	uint64_t entry = 0,high = 0;
	const uint64_t at = sr->idt.base + g.vector * (long_mode ? 16u : pmode ? 8u : 4u);
	if (again) {
		if (!KVM_ReadLinear8(at,paging,g.at,entry) ||
			(long_mode && !KVM_ReadLinear8(at + 8u,paging,g.at_high,high))) g.at = 0;
	}
	else if (g.at != 0) {
		entry = KVM_ReadRAM8(g.at);
		if (long_mode) high = KVM_ReadRAM8(g.at_high);
		if (entry == g.entry && high == g.entry_high) return false;
	}
	if (g.at == 0) return false;
	g.entry = entry;
	g.entry_high = high;

	uint64_t addr = 0;
	bool use32 = false,ring3 = false;
	uint16_t cs_sel = 0;
	if (!pmode) addr = (LinearPt)((((entry >> 16u) & 0xFFFFu) << 4u) + (entry & 0xFFFFu));
	else {
		/* a present interrupt or trap gate */
		const uint32_t type = (uint32_t)(entry >> 40u) & 0x97u,sel = (uint32_t)(entry >> 16u) & 0xFFFFu;
		if (type != 0x86u && type != 0x87u) return false;
		use32 = ((entry >> 43u) & 1u) != 0;
		PhysPt64 p;
		uint64_t desc;
		if (long_mode) addr = (entry & 0xFFFFu) | ((entry >> 32u) & 0xFFFF0000u) | (high << 32u); /* the segment has no base */
		else if (!KVM_ReadLinear8(((sel & 4u) ? sr->ldt.base : sr->gdt.base) + (sel & 0xFFF8u),paging,p,desc))
			return false;
		else {
			cs_sel = (uint16_t)sel;
			ring3 = ((desc >> 45u) & 3u) != 0;
			addr = ((desc >> 16u) & 0xFFFFFFu) | ((desc >> 32u) & 0xFF000000u);
			addr = (LinearPt)(addr + ((entry & 0xFFFFu) | (use32 ? ((entry >> 32u) & 0xFFFF0000u) : 0u)));
		}
	}
	if (addr == 0) return false;

	auto *slot = &kvm_dnow.handler[0];
	for (auto &h : kvm_dnow.handler) {
		if (h.addr == addr && h.vector == g.vector) { slot = &h; break; }
		if ((int32_t)(h.used - slot->used) < 0) slot = &h;
	}
	slot->used = ++kvm_dnow.clock;
	const bool changed = slot->addr != addr || slot->vector != g.vector || slot->reg < 0;
	slot->addr = addr;
	slot->vector = g.vector;
	slot->use32 = use32;
	slot->sel = cs_sel;
	slot->ring3 = ring3;
	return changed;
}

/* before each KVM_RUN: find the guest's handlers */
static bool KVM_DnowUpdate(void) {
	const bool long_mode = KVM_InLongMode();
	bool changed = kvm_dnow.set_again;
	kvm_dnow.set_again = false;
	if (long_mode != kvm_dnow.long_mode) {
		kvm_dnow.reset();
		kvm_dnow.long_mode = long_mode;
		changed = true;
	}

	struct kvm_sregs own;
	const struct kvm_sregs *sr = &own;
	if (kvm.sync_regs) sr = &kvm.run->s.regs.sregs;
	else if (ioctl(kvm.vcpu,KVM_GET_SREGS,&own) < 0) return false;

	const bool want_x87 = kvm_dnow.x87 && !long_mode && !(sr->cr0 & CR0_NUMERICERROR);
	bool want_gp = false;
	if (kvm_dnow_watch_gp) kvm_dnow.unmasked = 1000;
	kvm_dnow_watch_gp = false;
	/* Windows switches between two interrupt tables, and in one of them it is a ring 0 gate: any that was found counts */
	bool ring3 = false;
	for (const auto &h : kvm_dnow.handler) if (h.addr != 0 && h.vector == EXCEPTION_MF && h.ring3) ring3 = true;
	if (want_x87 && (sr->cr0 & 1u) && ring3) {
		if (kvm_dnow.check_all) {
			struct kvm_xsave x;
			if (ioctl(kvm.vcpu,KVM_GET_XSAVE,&x) < 0) return false;
			if ((x.region[0] & 0x3Fu) != 0x3Fu) kvm_dnow.unmasked = 1000; /* Windows switches between programs */
			else if (kvm_dnow.unmasked != 0) kvm_dnow.unmasked--;
		}
		want_gp = kvm_dnow.unmasked != 0;
	}
	bool again = false;
	const bool want[3] = {kvm_dnow.dnow,want_x87,want_gp};
	for (unsigned int i=0;i < 3;i++) {
		auto &g = kvm_dnow.gate[i];
		if (g.wanted == want[i]) continue;
		g.wanted = want[i];
		for (auto &h : kvm_dnow.handler)
			if (h.vector == g.vector && !g.wanted) h.addr = 0;
		changed = again = true;
	}
	if (!kvm_dnow.dnow && !want_x87) {
		if (!kvm_dnow.active) return true;
		kvm_dnow.active = false;
		return KVM_SetDebug(false);
	}
	if (!kvm_dnow.active) kvm_dnow.active = changed = again = true;

	if (kvm_dnow.check_all || again) {
		kvm_dnow.check_all = false;
		again = true;
		struct kvm_debugregs d;
		if (ioctl(kvm.vcpu,KVM_GET_DEBUGREGS,&d) < 0) return false;
		/* with a breakpoint set also always, its address may be another one */
		if ((uint32_t)d.dr7 != kvm_dnow.guest_dr7 || (d.dr7 & 0xFFu) != 0) {
			kvm_dnow.guest_dr7 = (uint32_t)d.dr7;
			changed = true;
		}
	}
	if (sr->idt.base != kvm_dnow.idt_base || sr->cr0 != kvm_dnow.cr0 || sr->cr3 != kvm_dnow.cr3) {
		kvm_dnow.idt_base = sr->idt.base; kvm_dnow.cr0 = sr->cr0; kvm_dnow.cr3 = sr->cr3;
		again = true;
	}
	for (auto &g : kvm_dnow.gate)
		if (g.wanted && KVM_DnowFindHandler(g,sr,again)) changed = true;
	return !changed || KVM_DnowSetBreakpoints();
}

/* At the first instruction of an exception handler: what the CPU pushed (EIP, CS, EFLAGS), from ESP + skip, and the linear
 * address of the instruction that the handler returns to. big: a 16-bit gate has cut off the high half of a 32-bit EIP */
static bool KVM_ReadFrame(const bool use32,const uint32_t skip,uint32_t f[3],LinearPt &pc,bool &big) {
	for (unsigned int i=0;i < 3;i++) {
		const LinearPt at = (LinearPt)(SegPhys(ss) + ((reg_esp + skip + i * (use32 ? 4u : 2u)) & cpu.stack.mask));
		uint16_t w = 0;
		if (use32 ? mem_readd_checked(at,&f[i]) : mem_readw_checked(at,&w)) return false;
		if (!use32) f[i] = w;
	}
	f[1] &= 0xFFFFu;

	big = false;
	pc = (LinearPt)f[1] << 4u;
	if (cpu.pmode && !(use32 && (f[2] & FLAG_VM))) {
		Descriptor desc;
		if (!cpu.gdt.GetDescriptor(f[1],desc)) return false;
		pc = (LinearPt)desc.GetBase();
		big = !use32 && desc.Big() != 0;
	}
	pc += f[0];
	return true;
}

/* the opcode after the prefixes, and the byte after it */
static bool KVM_ReadOpcode(LinearPt pc,uint8_t &op,uint8_t &next) {
	for (unsigned int i=0;i < 14;i++) {
		if (mem_readb_checked(pc + i,&op)) return false;
		switch (op) {
			case 0x26: case 0x2E: case 0x36: case 0x3E: case 0x64: case 0x65: case 0x66: case 0x67: case 0xF2: case 0xF3:
				continue;
			case 0x0F: case 0xD8: case 0xD9: case 0xDA: case 0xDB: case 0xDC: case 0xDD: case 0xDE: case 0xDF:
				return !mem_readb_checked(pc + i + 1u,&next);
			default:
				next = 0;
				return true;
		}
	}
	return false;
}

/* At the first instruction of the guest's #UD handler: was it a 3DNow! instruction or FEMMS? */
static bool KVM_DnowFrame(const bool use32) {
	uint32_t f[3];
	LinearPt pc;
	bool big;
	uint8_t op = 0,next = 0;
	return KVM_ReadFrame(use32,0,f,pc,big) && KVM_ReadOpcode(pc,op,next) && op == 0x0F && (next == 0x0E || next == 0x0F);
}

/* an x87 or MMX instruction that waits for exceptions, or FWAIT */
static bool KVM_X87Waits(const LinearPt pc) {
	uint8_t op = 0,next = 0;
	if (!KVM_ReadOpcode(pc,op,next)) return false;
	const unsigned int reg = (next >> 3u) & 7u;
	switch (op) {
		case 0x9B: case 0x0F: case 0xD8: case 0xDA: case 0xDC: case 0xDE: return true;
		case 0xD9: return next >= 0xC0 || reg < 6u;		/* not FNSTENV and FNSTCW */
		case 0xDB: return next < 0xE0 || next > 0xE4;	/* not FNENI, FNDISI, FNCLEX, FNINIT and FNSETPM */
		case 0xDD: return next >= 0xC0 || reg < 6u;		/* not FNSAVE and FNSTSW */
		case 0xDF: return next != 0xE0;			/* not FNSTSW AX */
		default: return false;
	}
}

/* At the first instruction of the guest's #MF handler, without CR0.NE: if it was an x87 exception and not INT 10h, go back
 * to the instruction that has stopped. The same for the #GP handler, if the CPU could not use the gate for #MF. */
static bool KVM_X87Undo(const uint8_t vector,const bool use32) {
	if ((cpu.cr0 & (CR0_NUMERICERROR|CR0_TASKSWITCH|CR0_FPUEMULATION)) || !FPU_UnmaskedExceptionPending()) return false;
	const uint32_t skip = vector == EXCEPTION_GP ? (use32 ? 4u : 2u) : 0u;
	uint32_t f[3];
	LinearPt pc;
	bool big;
	if (!KVM_ReadFrame(use32,skip,f,pc,big)) return false;
	uint32_t high = 0;
	if (skip != 0) {
		uint16_t code = 0;
		if (big || mem_readw_checked((LinearPt)(SegPhys(ss) + (reg_esp & cpu.stack.mask)),&code)) return false;
		bool found = false;
		for (const auto &h : kvm_dnow.handler)
			if (h.addr != 0 && h.vector == EXCEPTION_MF && h.ring3 && code == ((h.sel & 0xFFFCu) | 1u)) found = true;
		if (!found || !KVM_X87Waits(pc)) return false;
	}
	else {
		if (big) {
			/* the high half of EIP: near the instruction that had the exception */
			struct kvm_xsave x;
			if (ioctl(kvm.vcpu,KVM_GET_XSAVE,&x) < 0) return false;
			const uint32_t fip = x.region[2];
			high = fip & 0xFFFF0000u;
			if (f[0] < (fip & 0xFFFFu) && (fip & 0xFFFFu) - f[0] > 0x8000u) high += 0x10000u;
			else if (f[0] > (fip & 0xFFFFu) && f[0] - (fip & 0xFFFFu) > 0x8000u) high -= 0x10000u;
			pc += high;
		}
		if (!KVM_X87Waits(pc)) return false;
		/* INT 10h with an x87 instruction after it: the first time it is the INT, then the exception */
		uint8_t b[2] = {0,0};
		if (!mem_readb_checked(pc - 2u,&b[0]) && !mem_readb_checked(pc - 1u,&b[1]) && b[0] == 0xCD && b[1] == 0x10 &&
			kvm_dnow.int10_return != pc) {
			kvm_dnow.int10_return = pc;
			return false;
		}
		kvm_dnow.int10_return = 0;
	}
	reg_esp = (reg_esp & cpu.stack.notmask) | ((reg_esp + skip) & cpu.stack.mask);
	CPU_IRET(use32,reg_eip);
	reg_eip |= high;
	reg_flags |= f[2] & FLAG_IF; /* IRET leaves it alone if the handler has no right to it */
	return true;
}

/* Run the guest on the normal core (in long mode the 64-bit core) until there was no 3DNow! instruction for a while: an exit for each of them takes as
 * long as some hundred instructions there */
static Bits KVM_DnowRun(void) {
	/* only the one instruction if the guest has breakpoints: those are the vCPU's */
	const bool one = (cpu.drx[7] & 0xFFu) != 0;
	const bool long_mode = KVM_InLongMode();
	const cpu_cycles_count_t chunk = one ? 1 : 400;
	CPU_Decoder * const old_decoder = cpudecoder;
	const uint64_t start = PIC_HostTimeNow(); /* KVM host time: nanoseconds */
	const Bits before = (Bits)CPU_CycleLeft + (Bits)CPU_Cycles;	/* the emulated time stays right for the devices */
	Bits left = before,ret = CBRET_NONE;

	const auto finish = [&](void) {
		if (cpudecoder == &CPU_Core_Normal_Run || cpudecoder == &CPU_Core_Normal_Trap_Run) cpudecoder = old_decoder;
		/* The normal core counted a cycle for each instruction. The time it took counts, as in KVM_Run().
		 * KVM host time: nanoseconds, CPU_CycleMax per emulated millisecond. */
		left = (Bits)CPU_CycleLeft + (Bits)CPU_Cycles;
		const Bits took = (Bits)((double)(PIC_HostTimeNow() - start) * (double)CPU_CycleMax / 1000000.0);
		if (left > before - took) left = std::max(before - took,(Bits)0);
		CPU_CycleLeft = (cpu_cycles_count_t)left;
		CPU_Cycles = 0;
		kvm.guest_if = (reg_flags & FLAG_IF) != 0;
	};
	try {
		for (;;) {
			const uint32_t count = AMD3DNow_Count;
			CPU_CycleLeft = (cpu_cycles_count_t)(left - chunk);
			CPU_Cycles = chunk;
			if ((reg_flags & FLAG_TF) && !long_mode) {
				ret = CPU_Core_Normal_Trap_Run();
				break;
			}
			ret = long_mode ? CPU_LongRun() : CPU_Core_Normal_Run();
			const Bits now = (Bits)CPU_CycleLeft + (Bits)CPU_Cycles;
			const bool all = now <= left - chunk; /* not stopped early, for an event or an interrupt */
			left = now;
			if (one || ret != CBRET_NONE || !all || left <= 0 || cpudecoder != old_decoder || AMD3DNow_Count == count ||
				KVM_InLongMode() != long_mode) break;
		}
	}
	catch (...) {
		finish(); /* a guest page fault, handled by the main loop */
		throw;
	}
	finish();
	return ret;
}

/* An interrupt from the PIC (or an NMI) in long mode: the vCPU delivers it at the next KVM_RUN, so that the CPU does what
 * the 64-bit interrupt table, the stack table and the privilege levels ask for */
void KVM_LongInterrupt(uint8_t num) {
	if (num == 2 && CPU_NMI_active) {
		CPU_NMI_active = false; /* the vCPU keeps track of it: it holds another one back until the IRET */
		if (ioctl(kvm.vcpu,KVM_NMI,0) < 0) LOG_MSG("KVM: cannot give the guest an NMI: %s",strerror(errno));
	}
	else CPU_QueuedIRQ = num;
	/* the guest was in HLT: go on after it */
	if (CPU_IsHLTed()) cpudecoder = cpu.hlt.old_decoder;
}

/* This core runs the guest, or waits in HLT for it */
bool KVM_IsCore(void) {
	CPU_Decoder * const decoder = CPU_IsHLTed() ? cpu.hlt.old_decoder : cpudecoder;
	return decoder == &CPU_Core_KVM_Run && kvm.vcpu >= 0 && !kvm.failed;
}

/* An NMI for the guest while its registers are in the vCPU */
bool KVM_GiveNMI(void) {
	return kvm.in_kvm && KVM_IsCore() && ioctl(kvm.vcpu,KVM_NMI,0) >= 0;
}

/* #DB or #BP in long mode: the guest's own, which it gets */
static bool KVM_LongException(const uint8_t nr) {
	struct kvm_vcpu_events ev;
	if (nr == EXCEPTION_DB) {
		struct kvm_debugregs d;
		if (ioctl(kvm.vcpu,KVM_GET_DEBUGREGS,&d) < 0) return false;
		d.dr6 = kvm.run->debug.arch.dr6;
		if (ioctl(kvm.vcpu,KVM_SET_DEBUGREGS,&d) < 0) return false;
	}
	if (ioctl(kvm.vcpu,KVM_GET_VCPU_EVENTS,&ev) < 0) return false;
	ev.exception.injected = 1;
	ev.exception.pending = 0;
	ev.exception.nr = nr;
	ev.exception.has_error_code = 0;
	if (ioctl(kvm.vcpu,KVM_SET_VCPU_EVENTS,&ev) < 0) return false;
	/* No interrupt before the guest has the exception: KVM delivers one event at a time, and forgets an interrupt that
	 * it gets on top of one. What it said about interrupts at the exit was before the exception. */
	kvm.run->ready_for_interrupt_injection = 0;
	kvm.guest_if = false;
	return true;
}

/* #DB: a breakpoint on a handler of the guest (kvm_dnow), or something of the guest's own */
static Bits KVM_HandleDebug(void) {
	const uint32_t dr6 = (uint32_t)kvm.run->debug.arch.dr6;
	CPU_SyncState();
	if (kvm.failed) return KVM_Fail("cannot read the vCPU state");

	const LinearPt pc = (LinearPt)(SegPhys(cs) + reg_eip);
	uint32_t own = 0;
	for (const auto &h : kvm_dnow.handler) {
		if (h.reg < 0 || h.addr != pc || !(dr6 & (1u << (unsigned int)h.reg))) continue;
		own |= 1u << (unsigned int)h.reg;
		if (h.vector != EXCEPTION_UD) {
			if (KVM_X87Undo(h.vector,h.use32)) {
				KVM_X87Start();
				return CBRET_NONE;
			}
		}
		else if (KVM_DnowFrame(h.use32)) {
			kvm.emulated++;
			CPU_IRET(h.use32,reg_eip);
			const Bits ret = KVM_DnowRun();
			/* it was a #UD after all (CR0.EM is set): not again */
			for (const auto &n : kvm_dnow.handler)
				if (n.reg >= 0 && n.addr == (LinearPt)(SegPhys(cs) + reg_eip)) reg_flags |= FLAG_RF;
			return ret;
		}
	}

	/* the guest's: its breakpoints, single step, task switch, ICEBP (no bit) */
	uint32_t guest = dr6 & 0xE000u;
	for (unsigned int i=0;i < 4;i++)
		if ((kvm_dnow.guest_dr7 & (3u << (i * 2u))) != 0) guest |= dr6 & (1u << i);
	if (guest != 0 || own == 0) CPU_DebugException(guest,reg_eip);
	else reg_flags |= FLAG_RF; /* go on in the handler */
	return CBRET_NONE;
}

/* The same in long mode, for a breakpoint of DOSBox-X */
static Bits KVM_HandleLongDebug(void) {
	CPU_SyncState();
	if (kvm.failed) return KVM_Fail("cannot read the vCPU state");
	if (!KVM_InLongMode()) return CBRET_NONE;

	const auto at_handler = [](void) {
		if (!kvm_dnow.long_mode) return false; /* the breakpoints are from before the guest entered long mode */
		for (const auto &h : kvm_dnow.handler)
			if (h.reg >= 0 && h.addr == cpu_long.rip) return true;
		return false;
	};
	Bits ret = CBRET_NONE;
	if (at_handler() && CPU_LongUndo3DNow()) {
		kvm.emulated++;
		ret = KVM_DnowRun();
		if (!KVM_InLongMode() || !at_handler()) return ret;
		/* it was a #UD after all (CR0.EM is set): not again */
	}
	cpu_long.rflags |= FLAG_RF; /* go on in the handler */
	return ret;
}

/* The enable bit of the APIC base MSR: KVM shows a local APIC in CPUID if it is set. The APIC itself is DOSBox-X's (apic.cpp) */
static bool KVM_PutAPICBase(void) {
	const uint64_t base = APIC_GetBase();
	kvm.apic_base = base;
	struct kvm_sregs sr;
	KVM_CompletePending();
	if (kvm.sync_regs) KVM_ClearIRQBitmap();
	if (kvm.sync_regs) sr = kvm.run->s.regs.sregs; /* the vCPU's, or what goes into it next */
	else if (ioctl(kvm.vcpu,KVM_GET_SREGS,&sr) < 0) return false;
	sr.apic_base = base;
	if (ioctl(kvm.vcpu,KVM_SET_SREGS,&sr) < 0) return false;
	if (kvm.sync_regs) kvm.run->s.regs.sregs.apic_base = base;
	return true;
}

static Bits KVM_Run(void) {
	if (kvm.tsc_held && !kvm.failed) KVM_StartTSC();
#if C_DEBUG
	/* Stopped in the debugger, or the debugger needs to see every instruction (heavy debugging
	 * breakpoints, interrupt breakpoints, CPU logging): use the emulated core. This can change
	 * at any time, since the state comes back into DOSBox-X first. */
	/* Also when the debugger steps over one instruction (RUN, F5, F10 step past a
	 * breakpoint with inhibit_int_breakpoint set): KVM cannot run just one. */
	bool IsDebuggerActive(void), IsDebuggerRunwatch(void);
	extern bool inhibit_int_breakpoint;
	if ((IsDebuggerActive() && !IsDebuggerRunwatch()) || inhibit_int_breakpoint || DEBUG_NeedsEmulatedCore()) {
		if (KVM_InLongMode()) {
			CPU_SyncState();
			if (kvm.failed) return KVM_Fail("cannot read the vCPU state");
			return CPU_LongRun();
		}
		CPU_SyncState();
		return CPU_Core_Normal_Run();
	}
#endif
	if (kvm.failed) {
		CPU_SyncState();
		cpudecoder = &CPU_Core_Normal_Run;
		return CPU_Core_Normal_Run();
	}
	/* the access of the last exit, now that the events due before it have run */
	KVM_HandleDeferredAccess();
	if (kvm.failed) return KVM_Fail("cannot read the vCPU state");
	if (CPU_Cycles <= 0) return CBRET_NONE;

	if (!kvm_timer.created && !KVM_TimerCreate())
		return KVM_Fail(std::string("cannot create the time slice timer: ") + strerror(errno));

	struct kvm_run *run = kvm.run;

	for (;;) {
		/* the state stays in the vCPU from slice to slice; whatever needs it in DOSBox-X
		 * (interrupt delivery, callbacks, the debugger, save states) calls CPU_SyncState(),
		 * also from the exit handlers below, and then it is put back here */
		if (!KVM_EnterState())
			return KVM_Fail(std::string("cannot set the vCPU state: ") + strerror(errno));
		if (kvm.flush_tlb) {
			kvm.flush_tlb = false;
			if (!KVM_FlushGuestTLB())
				return KVM_Fail(std::string("cannot flush the guest's TLB: ") + strerror(errno));
		}
		if ((kvm_dnow.dnow || kvm_dnow.x87) && !KVM_DnowUpdate())
			return KVM_Fail(std::string("cannot set the breakpoints for the 3DNow! emulation and x87 exceptions: ") + strerror(errno));
		if (CPU_QueuedIRQ >= 0 && run->if_flag && run->ready_for_interrupt_injection) {
			/* long mode, see KVM_LongInterrupt(). If KVM cannot take it now, after the interrupt window opens */
			struct kvm_interrupt irq;
			memset(&irq,0,sizeof(irq));
			irq.irq = (uint32_t)CPU_QueuedIRQ;
			if (ioctl(kvm.vcpu,KVM_INTERRUPT,&irq) < 0)
				return KVM_Fail(std::string("KVM_INTERRUPT: ") + strerror(errno));
			CPU_QueuedIRQ = -1;
			run->ready_for_interrupt_injection = 0; /* KVM would replace this one with another */
			kvm.guest_if = false; /* no other one until the guest has it: the interrupt window tells */
		}
		if (kvm.apic_base != APIC_GetBase() && !KVM_PutAPICBase())
			return KVM_Fail(std::string("cannot set the APIC base: ") + strerror(errno));
		run->cr8 = cpu_long.cr8; /* without KVM's APIC the vCPU takes it from here */
		if (kvm.set_tsc) {
			kvm.set_tsc = false;
			if (!KVM_WriteTSC()) LOG_MSG("KVM: cannot set the guest's time stamp counter: %s",strerror(errno));
			kvm.tsc_follow = false; /* from here */
		}
		if (!KVM_ApplyMapChanges())
			return KVM_Fail("cannot set up the guest memory");
		/* DOSBox-X wrote to video memory through the memory handlers: load the shadow again */
		if (kvm_shadow.active && kvm_shadow.writes != VGA_MemWriteCount) {
			KVM_ShadowStore();
			KVM_ShadowLoad();
		}

		/* an IRQ the guest cannot take yet: come back as soon as it can (DOSBox-X delivers it) */
		run->request_interrupt_window = ((PIC_IRQCheck && !kvm.guest_if) || CPU_QueuedIRQ >= 0) ? 1 : 0;

		/* KVM host time: nanoseconds, at least 2 us so that the guest gets somewhere even when
		 * the slice is shorter than going into and out of the guest takes */
		uint64_t budget = PIC_HostTimeBudget();
		if (budget == 0) break;
		if (kvm.pic_masks_queued) budget = KVM_MaskedIRQBudget(budget);
		if (budget < 2000) budget = 2000;

		/* the timer fired outside KVM_RUN (between core calls, or while KVM_CompletePending()
		 * used immediate_exit itself): it is no longer armed */
		if (kvm_timer.fired) {
			kvm_timer.fired = 0;
			kvm_timer.deadline = 0;
			run->immediate_exit = 0;
		}
		KVM_FollowTSC();
		KVM_TimerArm(budget);
		const uint64_t mark = PIC_HostTimeMark(); /* KVM host time: nanoseconds */
		const int r = ioctl(kvm.vcpu,KVM_RUN,0);
		const int err = errno;
		kvm.tsc_left = __rdtsc();
		const bool new_cr8 = run->cr8 != cpu_long.cr8;
		cpu_long.cr8 = run->cr8;
		kvm.runs++;
		kvm.pending = false;
		kvm.event_in_flight = r < 0 || run->exit_reason == KVM_EXIT_INTR;
		kvm.in_shadow = run->if_flag != 0 && run->ready_for_interrupt_injection == 0;
		/* KVM host time: nanoseconds since PIC_HostTimeMark(), less the cost of the exit */
		const uint64_t elapsed = PIC_HostTimeNow() - mark; /* KVM host time: nanoseconds */
		kvm_vga.win_ns += elapsed;
		/* The slice timer ended a short KVM_RUN (within a few exit costs): the guest ran until
		 * the timer's deadline at the most, the rest was delivering the signal and leaving the
		 * guest, several microseconds, many times the guest time per exit of a guest that exits
		 * all the time (see KVM_Overhead()). KVM host time: nanoseconds. */
		uint64_t max_ran = elapsed;
		if (r < 0 && kvm_timer.deadline != 0 && elapsed < 4u * kvm.exit_cost[0].avg)
			max_ran = std::min(elapsed,(kvm_timer.deadline > mark) ? (kvm_timer.deadline - mark) : (uint64_t)0);
		/* The timer ends the guest's run at the budget, and the signal takes a few microseconds.
		 * Much longer than that, and the host ran something else meanwhile (a loaded host takes
		 * the CPU away for milliseconds), which is not the guest's time. Nor are the few
		 * microseconds: at low cycle counts (20000: 20 us of guest time per emulated
		 * millisecond) they were a millisecond or more, and the next timer interrupt came before
		 * the guest had left the handler of the last one. A program that waits for one value of
		 * its tick counter (Cosmo's Cosmic Adventure, measuring the CPU) missed it and hung. So
		 * the budget at the most.
		 * When the host ran something else, nobody knows how much of the budget the guest got: a
		 * quarter then, so that it has most of its time left before the next timer interrupt. This
		 * comes several times in a row, but no more often than KVM_RUNs end on time, or a host
		 * whose timers are always that late would run the guest at a fraction of its speed.
		 * KVM host time: nanoseconds. */
		if (elapsed <= budget + kvm_preempt_margin) {
			if (kvm.on_time < 32u) kvm.on_time++;
		}
		else if (kvm.on_time > 0) {
			kvm.on_time--;
			max_ran = std::min(max_ran,budget / 4u);
		}
		max_ran = std::min(max_ran,budget);
		const uint64_t overhead = KVM_Overhead(r,elapsed,max_ran); /* KVM host time: nanoseconds */
		const cpu_cycles_count_t charged = PIC_HostTimeAccount(overhead);
		/* A guest that keeps reading one port waits for time to pass, so the time that the host ran something else counts
		 * then (up to 20 ms, what DOSBox-X catches up with): the guest's TSC went on, and it cannot be put back to before
		 * the guest was left. KVM host time: nanoseconds. */
		KVM_KeepUp(mark,std::min(elapsed,KVM_Polls(r) ? (uint64_t)20000000u : (budget + kvm_preempt_margin)),charged);
		/* for KVM_CyclesFloor(), without the time the host ran something else. KVM host time: nanoseconds */
		kvm.ran_ns += elapsed - std::min(elapsed,overhead);
		kvm.overhead_ns += std::min(overhead,budget + kvm_preempt_margin);
		if (kvm.ran_ns + kvm.overhead_ns > 100000000u) {
			kvm.ran_ns /= 2u;
			kvm.overhead_ns /= 2u;
		}
		KVM_FlushWrites();
		kvm.guest_if = run->if_flag != 0;
		kvm.check_shadow = r < 0;
		if (KVM_InLongMode()) {
			kvm.guest_if = kvm.guest_if && run->ready_for_interrupt_injection != 0;
			kvm.check_shadow = false;
		}
		if (r < 0 || (kvm.runs & 63u) == 0) kvm_dnow.check_all = true;
		if (new_cr8) APIC_CR8Changed(); /* this may end the time slice, for an interrupt that waited for it */

		if (r < 0) {
			if (err == EINTR || err == EAGAIN) {
				/* the timer (or another signal): the timer has fired, arm it again if the
				 * slice is not over */
				if (run->immediate_exit || kvm_timer.fired) {
					run->immediate_exit = 0;
					kvm_timer.deadline = 0;
					kvm_timer.fired = 0;
				}
				if (!kvm_dnow.x87 && KVM_X87Stopped()) {
					/* or is it a loop that does something else? */
					CPU_SyncState();
					if (kvm.failed) return KVM_Fail("cannot read the vCPU state");
					if (KVM_X87Waits((LinearPt)(SegPhys(cs) + reg_eip))) KVM_X87Start();
					return CBRET_NONE;
				}
				if (CPU_Cycles <= 0) break;
				continue;
			}
			KVM_TimerDisarm();
			return KVM_Fail(std::string("KVM_RUN: ") + strerror(err));
		}

		/* The emulated time ran out before the guest's I/O or MMIO access: an event was due
		 * before it (the time slice ends at the next one). Run the events first and do the
		 * access after them, as an emulated core does between instructions. Otherwise a VGA
		 * display start latch that came due while the guest wrote the start address register
		 * by register (CRTC 0Ch, 0Dh, the S3 extension bits) took it half written: a page
		 * flip shown with a wrong start address for a frame. */
		if ((run->exit_reason == KVM_EXIT_IO || run->exit_reason == KVM_EXIT_MMIO) && CPU_Cycles <= 0) {
			if (run->exit_reason == KVM_EXIT_IO) kvm.io++;
			else kvm.mmio++;
			kvm.pending = true;
			kvm.deferred_access = run->exit_reason;
			break;
		}

		switch (run->exit_reason) {
			case KVM_EXIT_IO:
				kvm.io++;
				kvm.pending = true;
				KVM_HandleIO();
				KVM_RepOut();
				break;
			case KVM_EXIT_MMIO:
				kvm.mmio++;
				kvm.pending = true;
				KVM_HandleMMIO();
				break;
#ifdef KVM_CAP_X86_USER_SPACE_MSR
			case KVM_EXIT_X86_RDMSR:
			case KVM_EXIT_X86_WRMSR:
				kvm.pending = true;
				KVM_HandleMSR();
				break;
#endif
			case KVM_EXIT_INTR:
				break;
			case KVM_EXIT_SET_TPR:
				break; /* a lower CR8 in long mode, see APIC_CR8Changed() above */
			case KVM_EXIT_IRQ_WINDOW_OPEN:
				/* the guest can take the IRQ now: return so that DOSBox-X delivers it */
				kvm.windows++;
				if (CPU_QueuedIRQ >= 0) break; /* it has one to deliver already */
				return CBRET_NONE;
			case KVM_EXIT_HLT:
				/* the emulated HLT waits for the interrupt (see HLT_Decode) and comes back here */
				CPU_SyncRegisters();
				if (kvm.failed) return KVM_Fail("cannot read the vCPU state");
				kvm.hlt++;
				CPU_HLT(reg_eip);
				return CBRET_NONE;
			case KVM_EXIT_DEBUG:
				if (run->debug.arch.exception == EXCEPTION_DB) kvm_dnow.set_again = true;
				if (kvm_dnow.active && run->debug.arch.exception == EXCEPTION_DB && (run->debug.arch.dr6 & 0x2000u) != 0 &&
					(kvm_dnow.guest_dr7 & 0x2000u) == 0) { /* MOV with a debug register */
					kvm.emulate_dr = true;
					kvm_dnow.check_all = true;
					return CBRET_NONE;
				}
				if (KVM_InLongMode()) {
					if (run->debug.arch.exception == EXCEPTION_DB && kvm_dnow.active) {
						/* breakpoints that the guest has not set are those on its #UD handler */
						uint64_t own = 0;
						for (unsigned int i=0;i < 4;i++)
							if (!(kvm_dnow.guest_dr7 & (3u << (i * 2u)))) own |= run->debug.arch.dr6 & ((uint64_t)1u << i);
						const uint64_t dr6 = run->debug.arch.dr6 & ~own;
						if (own != 0 && (dr6 & 0xE00Fu) == 0) return KVM_HandleLongDebug();
						/* by KVM it would clear DR7.GD, see KVM_DnowSetBreakpoints() */
						CPU_SyncState();
						if (kvm.failed) return KVM_Fail("cannot read the vCPU state");
						if (cpu_long.active) CPU_LongDebugException((uint32_t)dr6 & 0xE00Fu);
						return CBRET_NONE;
					}
#if C_DEBUG && !C_HEAVY_DEBUG
					if (run->debug.arch.exception == 3) { /* the debugger's breakpoint? */
						CPU_SyncState();
						if (kvm.failed) return KVM_Fail("cannot read the vCPU state");
						if (DEBUG_Breakpoint()) return (Bits)debugCallback;
						CPU_LongStep(); /* no, the guest's INT3 */
						return CBRET_NONE;
					}
#endif
					if (!KVM_LongException((uint8_t)run->debug.arch.exception))
						return KVM_Fail(std::string("cannot give the guest its exception: ") + strerror(errno));
					break;
				}
				if (kvm_dnow.active && run->debug.arch.exception == 1)
					return KVM_HandleDebug();
				if (run->debug.arch.exception == 3)
					return KVM_HandleBreakpoint();
				return KVM_Fail("unexpected debug exit, exception " + std::to_string(run->debug.arch.exception));
			case KVM_EXIT_SHUTDOWN:
				/* triple fault */
				CPU_SyncState();
				if (cpu_long.active) LOG_MSG("KVM: triple fault in 64-bit mode at %04x:%016llx",(unsigned int)SegValue(cs),(unsigned long long)cpu_long.rip);
				else LOG_MSG("KVM: triple fault at %04x:%08x",(unsigned int)SegValue(cs),(unsigned int)reg_eip);
				if (cpu_triple_fault_reset) {
					On_Software_CPU_Reset();
					E_Exit("Triple fault reset call unexpectedly returned");
				}
				E_Exit("KVM: triple fault");
				break;
			case KVM_EXIT_FAIL_ENTRY:
				return KVM_Fail("the vCPU state was refused (KVM_EXIT_FAIL_ENTRY, reason 0x" +
					std::to_string((unsigned long long)run->fail_entry.hardware_entry_failure_reason) + ")");
			case KVM_EXIT_INTERNAL_ERROR: {
				/* An instruction that KVM's instruction emulator cannot do on MMIO, an x87 store
				 * for example (Glide writes floats to the Voodoo registers with FSTP): the normal
				 * core runs it (see CPU_Core_KVM_Run()) */
				if (run->internal.suberror == KVM_INTERNAL_ERROR_EMULATION) {
					kvm.emulate_one = true;
					return CBRET_NONE;
				}
				std::string why = "KVM internal error, suberror " + std::to_string(run->internal.suberror);
				for (uint32_t i=0;i < run->internal.ndata && i < 16;i++) {
					char tmp[32];
					sprintf(tmp," %llx",(unsigned long long)run->internal.data[i]);
					why += tmp;
				}
				/* the event being delivered, if KVM reports it */
				struct kvm_vcpu_events ev;
				if (ioctl(kvm.vcpu,KVM_GET_VCPU_EVENTS,&ev) >= 0) {
					char tmp[160];
					sprintf(tmp,"; events: exception %u/%u nr %u, interrupt %u nr %u soft %u, nmi %u/%u",
						ev.exception.injected,ev.exception.pending,ev.exception.nr,
						ev.interrupt.injected,ev.interrupt.nr,ev.interrupt.soft,ev.nmi.injected,ev.nmi.pending);
					why += tmp;
				}
				if (kvm.sync_regs) {
					char tmp[96];
					sprintf(tmp,"; IDT base %llx limit %x",(unsigned long long)run->s.regs.sregs.idt.base,(unsigned int)run->s.regs.sregs.idt.limit);
					why += tmp;
				}
				return KVM_Fail(why);
			}
			default:
				return KVM_Fail("unhandled exit reason " + std::to_string(run->exit_reason));
		}

		if (kvm.failed) return KVM_Fail("cannot read the vCPU state");
		if (CPU_Cycles <= 0) break;

		/* Less of the slice left than this exit cost: another KVM_RUN would most likely be cut
		 * short by the slice timer, which costs an exit of its own, so end the slice here (the
		 * cycles left over stay for the next one). KVM host time: nanoseconds. */
		if (PIC_HostTimeBudget() < kvm.last_exit_cost) break;
	}

	kvm.slices++;
	return CBRET_NONE;
}

static std::string KVM_Error(const char *what) {
	return std::string(what) + ": " + strerror(errno);
}

static void KVM_CoreShutdownSection(Section *sec) {
	(void)sec;
	KVM_CoreShutdown();
}

void KVM_CoreShutdown(void) {
	if (kvm_vga.active) kvm_vga.emulated_ms += PIC_FullIndex() - kvm_vga.since;
	kvm_vga.active = kvm.x87 = false;
	CPU_RDTSCHook = NULL;
	CPU_CyclesFloorHook = NULL;
	if (kvm.runs != 0)
		LOG_MSG("KVM: %llu KVM_RUN calls: %llu port I/O, %llu MMIO (and %llu queued writes), %llu callbacks, %llu guest INT3, %llu HLT, %llu interrupt windows, %llu slices ended, %llu instructions emulated, %llu times on the emulated core for video memory (%.0f ms), %llu x87 exceptions without CR0.NE; state put %llu times, fetched %llu times; exit cost %llu/%llu/%llu/%llu/%llu/%llu ns (I/O, MMIO, callback, HLT, interrupt window, queued write)",
			(unsigned long long)kvm.runs,(unsigned long long)kvm.io,(unsigned long long)kvm.mmio,(unsigned long long)kvm.coalesced,(unsigned long long)kvm.callbacks,
			(unsigned long long)kvm.int3,(unsigned long long)kvm.hlt,(unsigned long long)kvm.windows,(unsigned long long)kvm.slices,
			(unsigned long long)kvm.emulated,(unsigned long long)kvm_vga.stretches,(double)kvm_vga.emulated_ms,(unsigned long long)kvm.x87s,(unsigned long long)kvm.puts,(unsigned long long)kvm.gets,
			(unsigned long long)kvm.exit_cost[0].avg,(unsigned long long)kvm.exit_cost[1].avg,(unsigned long long)kvm.exit_cost[2].avg,
			(unsigned long long)kvm.exit_cost[3].avg,(unsigned long long)kvm.exit_cost[4].avg,(unsigned long long)kvm.queued_write);
	if (kvm.io != 0) {
		/* the busiest ports */
		std::string busy;
		for (unsigned int n=0;n < 8;n++) {
			unsigned int best_dir = 0,best_port = 0;
			uint32_t best = 0;
			for (unsigned int dir=0;dir < 2;dir++) {
				for (unsigned int port=0;port < 0x10000u;port++) {
					if (kvm_port_exits[dir][port] > best) {
						best = kvm_port_exits[dir][port];
						best_dir = dir;
						best_port = port;
					}
				}
			}
			if (best == 0) break;
			char tmp[48];
			sprintf(tmp,"%s%s %03xh %lu",busy.empty() ? "" : ", ",best_dir ? "out" : "in",best_port,(unsigned long)best);
			busy += tmp;
			kvm_port_exits[best_dir][best_port] = 0;
		}
		LOG_MSG("KVM: port I/O exits: %s",busy.c_str());
	}
	if (kvm.run != NULL) {
		munmap(kvm.run,kvm.run_size);
		kvm.run = NULL;
	}
	if (kvm.vcpu >= 0) { close(kvm.vcpu); kvm.vcpu = -1; }
	if (kvm.vm >= 0) { close(kvm.vm); kvm.vm = -1; }
	if (kvm.dev >= 0) { close(kvm.dev); kvm.dev = -1; }
}

/* Whether the host can run this core: /dev/kvm, the API version, the capabilities the core
 * needs, and real mode support */
static bool KVM_CheckHost(std::string &reason) {
	kvm.dev = open("/dev/kvm",O_RDWR|O_CLOEXEC);
	if (kvm.dev < 0) {
		if (errno == ENOENT)
			reason = "this host has no /dev/kvm (KVM is not enabled, or the CPU has no hardware virtualization)";
		else if (errno == EACCES)
			reason = "no permission to use /dev/kvm (the user is usually given access through the kvm group)";
		else
			reason = KVM_Error("cannot open /dev/kvm");
		return false;
	}

	const int api = ioctl(kvm.dev,KVM_GET_API_VERSION,0);
	if (api != KVM_API_VERSION) {
		reason = "the host KVM API version is " + std::to_string(api) + ", not " + std::to_string(KVM_API_VERSION);
		return false;
	}

	static const struct {
		int		cap;
		const char*	name;
	} needed[] = {
		{ KVM_CAP_USER_MEMORY,		"memory slots in user memory (KVM_CAP_USER_MEMORY)" },
		{ KVM_CAP_READONLY_MEM,		"read-only memory slots (KVM_CAP_READONLY_MEM)" },
		{ KVM_CAP_SET_GUEST_DEBUG,	"guest debugging (KVM_CAP_SET_GUEST_DEBUG), for callback instructions" },
		{ KVM_CAP_EXT_CPUID,		"setting the CPUID (KVM_CAP_EXT_CPUID)" },
		{ KVM_CAP_XSAVE,		"the FPU registers through KVM_GET_XSAVE (KVM_CAP_XSAVE)" },
		{ KVM_CAP_SET_TSS_ADDR,		"KVM_CAP_SET_TSS_ADDR" },
	};
	for (const auto &n : needed) {
		if (ioctl(kvm.dev,KVM_CHECK_EXTENSION,n.cap) <= 0) {
			reason = std::string("the host KVM does not support ") + n.name;
			return false;
		}
	}

	/* Intel CPUs run real mode and big real mode guests only with "unrestricted guest" (AMD
	 * CPUs always can). Without it, KVM can only emulate such code, slowly and incompletely. */
	FILE *fp = fopen("/sys/module/kvm_intel/parameters/unrestricted_guest","r");
	if (fp != NULL) {
		const int c = fgetc(fp);
		fclose(fp);
		if (c == 'N' || c == 'n' || c == '0') {
			reason = "the host KVM runs without unrestricted guest support (kvm_intel unrestricted_guest=N), which real mode code needs";
			return false;
		}
	}

	kvm.memslots = ioctl(kvm.dev,KVM_CHECK_EXTENSION,KVM_CAP_NR_MEMSLOTS);
	if (kvm.memslots < 32) {
		reason = "the host KVM allows only " + std::to_string(kvm.memslots) + " memory slots";
		return false;
	}

	return true;
}

static uint32_t KVM_FindSupported(const struct kvm_cpuid2 *sup,uint32_t function,int reg) {
	for (uint32_t i=0;i < sup->nent;i++) {
		const struct kvm_cpuid_entry2 &e = sup->entries[i];
		if (e.function == function && e.index == 0)
			return reg == 1 ? e.ebx : reg == 2 ? e.ecx : e.edx;
	}
	return 0;
}

/* Give the vCPU the CPUID of the emulated CPU type (DOSBox-X's own CPUID instruction), without
 * the features the host cannot provide */
static bool KVM_SetCPUID(std::string &reason) {
	bool CPU_HasExtendedCPUID(void);
	extern bool CPU_CPUIDForKVM;
	kvm_dnow.dnow = false;
	kvm_rdtscp = false;
	{
		uint32_t a,b,c = 0,d;
		kvm_dnow.x87 = __get_cpuid(1,&a,&b,&c,&d) && (c & 0x20u) != 0; /* VMX */
	}
	std::vector<uint8_t> supbuf;
	struct kvm_cpuid2 *sup = NULL;
	for (uint32_t nent=64;;nent*=2) {
		supbuf.assign(sizeof(struct kvm_cpuid2) + nent*sizeof(struct kvm_cpuid_entry2),0);
		sup = (struct kvm_cpuid2*)supbuf.data();
		sup->nent = nent;
		if (ioctl(kvm.dev,KVM_GET_SUPPORTED_CPUID,sup) == 0) break;
		if (errno != E2BIG || nent >= 4096) {
			reason = KVM_Error("KVM_GET_SUPPORTED_CPUID");
			return false;
		}
	}

	/* long mode: needs the host's, and the registers through kvm_run to know when the guest is in it */
	CPU_HasLongMode = false;
	if (CPU_CanHaveLongMode()) {
		if (!(KVM_FindSupported(sup,0x80000001u,3) & 0x20000000u) || ioctl(kvm.dev,KVM_CHECK_EXTENSION,KVM_CAP_SYNC_REGS) <= 0)
			LOG_MSG("KVM: the host has no 64-bit mode for guests, the guest will not see it");
		else CPU_HasLongMode = true;
	}

	kvm_dnow.dnow = CPU_Has3DNow() && !(KVM_FindSupported(sup,0x80000001u,3) & 0x80000000u);

	std::vector<struct kvm_cpuid_entry2> entries;
	const uint32_t save_eax = reg_eax,save_ebx = reg_ebx,save_ecx = reg_ecx,save_edx = reg_edx;

	CPU_CPUIDForKVM = true;
	reg_eax = 0; reg_ecx = 0;
	if (CPU_CPUID()) {
		const uint32_t max_leaf = reg_eax;
		uint32_t max_ext = 0;
		if (CPU_HasExtendedCPUID()) {
			reg_eax = 0x80000000u;
			CPU_CPUID();
			max_ext = reg_eax;
		}
		for (uint32_t leaf=0;(leaf <= max_leaf && leaf < 32) || (leaf >= 0x80000000u && leaf <= max_ext);
			leaf = (leaf == max_leaf && max_ext != 0) ? 0x80000000u : leaf + 1u) {
			reg_eax = leaf; reg_ebx = 0; reg_ecx = 0; reg_edx = 0;
			CPU_CPUID();

			struct kvm_cpuid_entry2 e;
			memset(&e,0,sizeof(e));
			e.function = leaf;
			e.eax = reg_eax; e.ebx = reg_ebx; e.ecx = reg_ecx; e.edx = reg_edx;
			if (leaf == 1) {
				const uint32_t sup_edx = KVM_FindSupported(sup,1,3),sup_ecx = KVM_FindSupported(sup,1,2);
				if ((e.edx & ~sup_edx) != 0 || (e.ecx & ~sup_ecx) != 0)
					LOG_MSG("KVM: the host cannot provide CPUID features EDX=%08x ECX=%08x of the emulated CPU, the guest will not see them",
						(unsigned int)(e.edx & ~sup_edx),(unsigned int)(e.ecx & ~sup_ecx));
				e.edx &= sup_edx;
				e.ecx &= sup_ecx;
			}
			if (leaf == 0x80000001u && CPU_IsCoreI7()) {
				if (!(KVM_FindSupported(sup,leaf,3) & 0x08000000u)) e.edx &= ~0x08000000u;
				kvm_rdtscp = (e.edx & 0x08000000u) != 0;
				e.ecx &= KVM_FindSupported(sup,leaf,2);
			}
			if (CPU_IsCoreI7() && (leaf == 4 || leaf == 0xB)) { /* with ECX: the last entry is an empty one */
				for (uint32_t n=0;;n++) {
					reg_eax = leaf; reg_ecx = n;
					CPU_CPUID();
					e.index = n; e.flags = KVM_CPUID_FLAG_SIGNIFCANT_INDEX;
					e.eax = reg_eax; e.ebx = reg_ebx; e.ecx = reg_ecx; e.edx = reg_edx;
					entries.push_back(e);
					if ((leaf == 4 ? e.eax : e.ebx) == 0) break;
				}
				continue;
			}
			if (leaf == 0x80000001u && CPU_HasSYSCALL()) {
				/* "Auth", "Hygo": others have no SYSCALL outside 64-bit mode */
				const uint32_t vendor = KVM_FindSupported(sup,0,1);
				if (vendor != 0x68747541u && vendor != 0x6F677948u) {
					LOG_MSG("KVM: the host CPU has no SYSCALL and SYSRET in 32-bit mode%s",CPU_HasLongMode ?
						", only in 64-bit mode" : ", the guest will not see them");
					if (!CPU_HasLongMode) e.edx &= ~0xC00u;
				}
			}
			if (leaf == 0x80000001u && (e.edx & 0x100000u) && !(KVM_FindSupported(sup,0x80000001u,3) & 0x100000u)) {
				LOG_MSG("KVM: the host CPU has no NX bit, or it is disabled, the guest will not see it");
				e.edx &= ~0x100000u;
			}
			entries.push_back(e);
		}
	}
	else {
		/* An emulated CPU without CPUID: the instruction still works under KVM (and the
		 * EFLAGS ID bit can be toggled), but it reports nothing */
		LOG_MSG("KVM: the emulated CPU type has no CPUID instruction, but under KVM CPUID still runs and returns zeros");
	}

	CPU_CPUIDForKVM = false;
	reg_eax = save_eax; reg_ebx = save_ebx; reg_ecx = save_ecx; reg_edx = save_edx;

	std::vector<uint8_t> setbuf(sizeof(struct kvm_cpuid2) + entries.size()*sizeof(struct kvm_cpuid_entry2),0);
	struct kvm_cpuid2 *set = (struct kvm_cpuid2*)setbuf.data();
	set->nent = (uint32_t)entries.size();
	for (size_t i=0;i < entries.size();i++) set->entries[i] = entries[i];
	if (ioctl(kvm.vcpu,KVM_SET_CPUID2,set) < 0) {
		reason = KVM_Error("KVM_SET_CPUID2");
		return false;
	}

	return true;
}

#ifdef KVM_CAP_X86_USER_SPACE_MSR
/* RDMSR or WRMSR of an MSR that DOSBox-X has and KVM does not (see KVM_SetMSRFilter()) */
static void KVM_HandleMSR(void) {
	struct kvm_run *run = kvm.run;
	const uint32_t save_eax = reg_eax,save_ecx = reg_ecx,save_edx = reg_edx;
	const bool write = run->exit_reason == KVM_EXIT_X86_WRMSR;

	reg_ecx = run->msr.index;
	reg_eax = (uint32_t)run->msr.data; reg_edx = (uint32_t)(run->msr.data >> 32u);
	run->msr.error = (write ? CPU_WRMSR() : CPU_RDMSR()) ? 0 : 1; /* 1: #GP */
	if (!write) run->msr.data = ((uint64_t)reg_edx << 32u) | reg_eax;
	else if (CPU_IsK6() && !KVM_PutSyscallMSRs()) LOG_MSG("KVM: cannot set the MSRs of SYSCALL: %s",strerror(errno));
	reg_eax = save_eax; reg_ecx = save_ecx; reg_edx = save_edx;
}
#endif

/* The MSRs KVM does not know, and those of the Pentium 4, the AMD K6, the Opteron and the Core i7 that DOSBox-X keeps itself, exit to DOSBox-X, so that they are
 * the same on all cores and in save states. Without this (Linux before 5.10) KVM raises #GP for what it does not know. */
static void KVM_SetMSRFilter(void) {
	bool CPU_CanHaveAPIC(void);
#ifdef KVM_CAP_X86_USER_SPACE_MSR
	if (ioctl(kvm.dev,KVM_CHECK_EXTENSION,KVM_CAP_X86_USER_SPACE_MSR) <= 0 ||
		ioctl(kvm.dev,KVM_CHECK_EXTENSION,KVM_CAP_X86_MSR_FILTER) <= 0) return;

	struct kvm_enable_cap cap;
	memset(&cap,0,sizeof(cap));
	cap.cap = KVM_CAP_X86_USER_SPACE_MSR;
	cap.args[0] = KVM_MSR_EXIT_REASON_UNKNOWN | KVM_MSR_EXIT_REASON_FILTER;
	if (ioctl(kvm.vm,KVM_ENABLE_CAP,&cap) < 0) return;

	/* a clear bit: exit */
	static uint8_t bitmap[0x700 / 8];
	bool any = false;
	memset(bitmap,0xFF,sizeof(bitmap));
	for (uint32_t i=0;i < 0x700;i++) {
		/* Opteron and Core i7: all but those that the vCPU uses, so that those of the host's CPU are not there */
		const bool k8 = CPU_Is64BitType() && i != 0x10 && (i < 0x174 || i > 0x176) && i != 0x277;
		if (CPU_P4_OwnsMSR(i) || CPU_K6_OwnsMSR(i) || k8 || (i == 0x1B && CPU_CanHaveAPIC())) {
			bitmap[i >> 3u] &= (uint8_t)~(1u << (i & 7u));
			any = true;
		}
	}
	if (!any) return;

	struct kvm_msr_filter filter;
	memset(&filter,0,sizeof(filter));
	filter.flags = KVM_MSR_FILTER_DEFAULT_ALLOW;
	filter.ranges[0].flags = KVM_MSR_FILTER_READ | KVM_MSR_FILTER_WRITE;
	filter.ranges[0].nmsrs = 0x700;
	filter.ranges[0].base = 0;
	filter.ranges[0].bitmap = bitmap;
	static uint8_t amd_bitmap[8]; /* C0000080h-C00000BFh */
	if (CPU_IsK6()) {
		memset(amd_bitmap,0xFF,sizeof(amd_bitmap));
		for (uint32_t i=0;i < 64;i++)
			if (CPU_K6_OwnsMSR(0xC0000080u + i)) amd_bitmap[i >> 3u] &= (uint8_t)~(1u << (i & 7u));
		filter.ranges[1].flags = KVM_MSR_FILTER_READ | KVM_MSR_FILTER_WRITE;
		filter.ranges[1].nmsrs = 64;
		filter.ranges[1].base = 0xC0000080u;
		filter.ranges[1].bitmap = amd_bitmap;
	}
	static uint8_t k8_bitmap[2][0x200 / 8]; /* C0010000h-C00101FFh, C0011000h-C00111FFh */
	if (CPU_Is64BitType()) { /* AMD's, the Core i7 has none of them */
		memset(k8_bitmap,0,sizeof(k8_bitmap));
		for (unsigned int n=0;n < 2;n++) {
			filter.ranges[1 + n].flags = KVM_MSR_FILTER_READ | KVM_MSR_FILTER_WRITE;
			filter.ranges[1 + n].nmsrs = 0x200;
			filter.ranges[1 + n].base = 0xC0010000u + n * 0x1000u;
			filter.ranges[1 + n].bitmap = k8_bitmap[n];
		}
	}
	if (ioctl(kvm.vm,KVM_X86_SET_MSR_FILTER,&filter) < 0)
		LOG_MSG("%s",KVM_Error("KVM_X86_SET_MSR_FILTER").c_str());
#endif
}

/* What a write queued in the coalesced MMIO ring costs: an exit that KVM handles itself, which
 * the time accounting must not charge to the guest (KVM_Overhead()). Measured once in a VM of
 * its own: real mode code writing 80 bytes one instruction at a time, then OUT, into RAM and
 * into a coalesced MMIO zone; the difference of the shortest KVM_RUNs, per write. About 1.4 us
 * on an AMD Ryzen 9 7940HS (a string instruction's writes cost about 300 ns each). Returns 0
 * when it cannot be measured. KVM host time: nanoseconds. */
static uint64_t KVM_MeasureQueuedWrite(int ring_page) {
	const unsigned int writes = 80; /* the ring holds 169, but Linux 6.1 sometimes takes it as full with 85 */
	uint64_t result = 0;
	const int vm = ioctl(kvm.dev,KVM_CREATE_VM,0);
	if (vm < 0) return 0;

	/* RAM 0-1FFFFh, the coalesced zone at 20000h; the code at 1000h:
	 * start: XOR DI,DI; MOV CX,80; STOSB; LOOP -3; OUT 80h,AL; JMP start */
	const size_t ram_size = 0x20000;
	void *ram = mmap(NULL,ram_size,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
	int vcpu = -1;
	struct kvm_run *run = NULL;
	const long page_size = sysconf(_SC_PAGESIZE);
	const int run_size = ioctl(kvm.dev,KVM_GET_VCPU_MMAP_SIZE,0);
	if (ram != MAP_FAILED && run_size > 0) {
		static const uint8_t code[] = {0x31,0xFF,0xB9,(uint8_t)writes,0x00,0xAA,0xE2,0xFD,0xE6,0x80,0xEB,0xF4};
		memcpy((uint8_t*)ram + 0x1000,code,sizeof(code));

		struct kvm_userspace_memory_region region;
		memset(&region,0,sizeof(region));
		region.memory_size = ram_size;
		region.userspace_addr = (uint64_t)(uintptr_t)ram;
		struct kvm_coalesced_mmio_zone zone;
		memset(&zone,0,sizeof(zone));
		zone.addr = 0x20000;
		zone.size = 0x1000;
		if (ioctl(vm,KVM_SET_TSS_ADDR,kvm_tss_addr) >= 0 && ioctl(vm,KVM_SET_USER_MEMORY_REGION,&region) >= 0 &&
			ioctl(vm,KVM_REGISTER_COALESCED_MMIO,&zone) >= 0 && (vcpu = ioctl(vm,KVM_CREATE_VCPU,0)) >= 0) {
			void *p = mmap(NULL,(size_t)run_size,PROT_READ|PROT_WRITE,MAP_SHARED,vcpu,0);
			if (p != MAP_FAILED) run = (struct kvm_run*)p;
		}
	}
	if (run != NULL) {
		struct kvm_coalesced_mmio_ring *ring = (struct kvm_coalesced_mmio_ring*)((uint8_t*)run + (size_t)ring_page * (size_t)page_size);
		uint64_t shortest[2] = {~(uint64_t)0,~(uint64_t)0}; /* KVM host time: nanoseconds, RAM and MMIO */
		bool ok = true;
		for (unsigned int round=0;round < 8 && ok;round++) {
			for (unsigned int mmio=0;mmio < 2 && ok;mmio++) {
				struct kvm_sregs sregs;
				struct kvm_regs regs;
				memset(&regs,0,sizeof(regs));
				regs.rip = 0x1000;
				regs.rflags = 2;
				ok = ioctl(vcpu,KVM_GET_SREGS,&sregs) >= 0;
				sregs.cs.base = 0;
				sregs.cs.selector = 0;
				sregs.es.selector = mmio ? 0x2000 : 0x1000;
				sregs.es.base = (uint64_t)sregs.es.selector << 4u;
				ok = ok && ioctl(vcpu,KVM_SET_SREGS,&sregs) >= 0 && ioctl(vcpu,KVM_SET_REGS,&regs) >= 0;
				for (unsigned int i=0;i < 16 && ok;i++) {
					const uint64_t t0 = PIC_HostTimeNow(); /* KVM host time: nanoseconds */
					ok = ioctl(vcpu,KVM_RUN,0) >= 0 && run->exit_reason == KVM_EXIT_IO;
					const uint64_t t = PIC_HostTimeNow() - t0; /* KVM host time: nanoseconds */
					ring->first = ring->last;
					if (i != 0) shortest[mmio] = std::min(shortest[mmio],t); /* the first one starts the loop */
				}
			}
		}
		if (ok && shortest[1] > shortest[0]) result = (shortest[1] - shortest[0]) / writes;
	}

	if (run != NULL) munmap(run,(size_t)run_size);
	if (vcpu >= 0) close(vcpu);
	if (ram != MAP_FAILED) munmap(ram,ram_size);
	close(vm);
	return result;
}

bool KVM_CoreInit(std::string &reason) {
	KVM_VGAEnd();
	if (kvm.x87) KVM_X87End();
	KVM_VGASetup();
	CPU_CyclesFloorHook = KVM_CyclesFloor;

	/* already created: only the CPU settings may have changed */
	if (kvm.vcpu >= 0)
		return KVM_SetCPUID(reason);

	if (!KVM_CheckHost(reason)) {
		KVM_CoreShutdown();
		return false;
	}

	kvm.vm = ioctl(kvm.dev,KVM_CREATE_VM,0);
	if (kvm.vm < 0) {
		reason = KVM_Error("KVM_CREATE_VM");
		KVM_CoreShutdown();
		return false;
	}
	if (ioctl(kvm.vm,KVM_SET_TSS_ADDR,kvm_tss_addr) < 0) {
		reason = KVM_Error("KVM_SET_TSS_ADDR");
		KVM_CoreShutdown();
		return false;
	}

	/* what FXSAVE in the guest says about MXCSR, for when an emulated core runs the guest */
	{
		alignas(16) uint8_t fx[512] = {};
		__asm__ __volatile__ ("fxsave %0" : "=m" (fx));
		memcpy(&CPU_MXCSRMaskHost,fx+0x1C,4);
		if (CPU_MXCSRMaskHost == 0) CPU_MXCSRMaskHost = 0xFFBFu;
	}

	/* No KVM_CREATE_IRQCHIP: DOSBox-X emulates the PIC and PIT itself */

	kvm.vcpu = ioctl(kvm.vm,KVM_CREATE_VCPU,0);
	if (kvm.vcpu < 0) {
		reason = KVM_Error("KVM_CREATE_VCPU");
		KVM_CoreShutdown();
		return false;
	}

	const int run_size = ioctl(kvm.dev,KVM_GET_VCPU_MMAP_SIZE,0);
	if (run_size < (int)sizeof(struct kvm_run)) {
		reason = KVM_Error("KVM_GET_VCPU_MMAP_SIZE");
		KVM_CoreShutdown();
		return false;
	}
	kvm.run_size = (size_t)run_size;
	void *run = mmap(NULL,kvm.run_size,PROT_READ|PROT_WRITE,MAP_SHARED,kvm.vcpu,0);
	if (run == MAP_FAILED) {
		reason = KVM_Error("mmap of the vCPU run area");
		KVM_CoreShutdown();
		return false;
	}
	kvm.run = (struct kvm_run*)run;

	if (!KVM_SetCPUID(reason)) {
		KVM_CoreShutdown();
		return false;
	}
	KVM_SetMSRFilter();

	/* KVM starts with the enable bit of the APIC base register set. KVM_PutAPICBase() sets it if there is an APIC. */
	kvm.apic_base = 0;
	struct kvm_sregs apic;
	if (ioctl(kvm.vcpu,KVM_GET_SREGS,&apic) >= 0 && (apic.apic_base & 0x800u)) {
		apic.apic_base &= ~(uint64_t)0x800u;
		if (ioctl(kvm.vcpu,KVM_SET_SREGS,&apic) < 0) LOG_MSG("%s",KVM_Error("KVM_SET_SREGS (APIC base)").c_str());
	}

	/* the registers through kvm_run if the host can (KVM_CAP_SYNC_REGS), starting from the
	 * vCPU's current ones */
	const int sync = ioctl(kvm.dev,KVM_CHECK_EXTENSION,KVM_CAP_SYNC_REGS);
	if (sync > 0 && (sync & (KVM_SYNC_X86_REGS|KVM_SYNC_X86_SREGS)) == (KVM_SYNC_X86_REGS|KVM_SYNC_X86_SREGS) &&
		ioctl(kvm.vcpu,KVM_GET_REGS,&kvm.run->s.regs.regs) >= 0 && ioctl(kvm.vcpu,KVM_GET_SREGS,&kvm.run->s.regs.sregs) >= 0) {
		kvm.run->kvm_valid_regs = KVM_SYNC_X86_REGS | KVM_SYNC_X86_SREGS;
		kvm.sync_regs = true;
		/* not the vCPU events (KVM_SYNC_X86_EVENTS): KVM would fetch them at every exit, and
		 * they are needed only after a KVM_RUN that a signal ended (KVM_DropEvent()) */
	}

	/* Writes to the VGA memory window (A0000-BFFFF) are queued instead of exiting one by one.
	 * Reads still exit, after the queued writes are applied, so the order is kept. On PC-98 the
	 * same goes for the fourth graphics plane (E0000-E7FFF). */
	const int ring_page = ioctl(kvm.dev,KVM_CHECK_EXTENSION,KVM_CAP_COALESCED_MMIO);
	kvm.pio_queue = false;
	kvm.pic_masks_queued = false;
	kvm.masked_irqs = 0;
	kvm.vga_data_queued = false;
	kvm.voodoo_window = 0;
	if (ring_page > 0) {
		struct kvm_coalesced_mmio_zone zone;
		memset(&zone,0,sizeof(zone));
		zone.addr = 0xA0000;
		zone.size = 0x20000;
		if (ioctl(kvm.vm,KVM_REGISTER_COALESCED_MMIO,&zone) >= 0) {
			/* KVM host time: nanoseconds. Not measurable: about what it is on a current host. */
			if (kvm.queued_write == 0) {
				kvm.queued_write = KVM_MeasureQueuedWrite(ring_page);
				if (kvm.queued_write == 0 || kvm.queued_write > 20000u) {
					LOG_MSG("KVM: cannot measure what a queued write costs, taking 1500 ns");
					kvm.queued_write = 1500;
				}
				else LOG_MSG("KVM: a queued write costs %llu ns",(unsigned long long)kvm.queued_write);
			}
			const long page_size = sysconf(_SC_PAGESIZE);
			kvm.ring = (struct kvm_coalesced_mmio_ring*)((uint8_t*)kvm.run + (size_t)ring_page * (size_t)page_size);
			kvm.ring_max = (uint32_t)(((size_t)page_size - sizeof(struct kvm_coalesced_mmio_ring)) / sizeof(struct kvm_coalesced_mmio));
			if (IS_PC98_ARCH) {
				zone.addr = 0xE0000;
				zone.size = 0x8000;
				ioctl(kvm.vm,KVM_REGISTER_COALESCED_MMIO,&zone);
			}

			/* Writes to ports with no effect that the guest could see before its next exit are
			 * queued too (coalesced PIO), in the same ring and so in order with the video memory
			 * writes; reads still exit, after the queued writes are applied. The I/O delay ports
			 * 80h and EDh; the VGA DAC (3C6h-3C9h, palette loads); the PIT command port 43h
			 * (a counter latch takes effect at the read that follows); the DMA flip-flop resets
			 * (0Ch, D8h) that come before reading a DMA address or count; and the VGA index
			 * registers (3B4h, 3C4h, 3CEh, 3D4h), which only select the register that the data
			 * port that follows reads or writes. Not the VGA data registers: they can change the
			 * memory map (an SVGA bank, the memory window), which has to take effect before the
			 * guest's next access to directly mapped video memory (the sequencer and graphics
			 * controller ones are queued while there is none). The IDE data port and the
			 * taskfile registers after it (1F0h-1F3h, 170h-173h): writing a sector is one exit
			 * per word otherwise, since KVM emulates REP OUTSW one element at a time (REP INSW
			 * it does in batches); a write takes effect at the command register (1F7h, 177h),
			 * or the guest reads the status, and both exit. Only the IRQ at the end of a sector
			 * comes at the next exit instead, at most a time slice later. The PIC mask registers
			 * (21h, A1h): Windows NT, 2000, XP and Vista write both each time the kernel changes
			 * its interrupt level, tens of thousands of times per second; KVM_MaskedIRQBudget()
			 * takes care of an IRQ that such a write lets through. Ports polled most, by kind
			 * of program: PIT channel 0 reads for timing (games, Linux), the MPU-401 status
			 * port, DMA address/count reads (sound), the PIC, the RTC (see the log at exit). */
			if (!IS_PC98_ARCH && ioctl(kvm.dev,KVM_CHECK_EXTENSION,KVM_CAP_COALESCED_PIO) > 0) {
				static const struct { uint16_t port,count; } ports[] = {
					{0x80,1},{0xED,1},{0x3C6,4},{0x43,1},{0x0C,1},{0xD8,1},
					{0x3B4,1},{0x3C4,1},{0x3CE,1},{0x3D4,1},{0x1F0,4},{0x170,4},{0x21,1},{0xA1,1}};
				for (const auto &pr : ports) {
					memset(&zone,0,sizeof(zone));
					zone.addr = pr.port;
					zone.size = pr.count;
					zone.pio = 1;
					if (ioctl(kvm.vm,KVM_REGISTER_COALESCED_MMIO,&zone) >= 0 && (pr.port == 0x21 || pr.port == 0xA1))
						kvm.pic_masks_queued = true;
				}
				/* and the sequencer and graphics controller data ports while no video memory
				 * is mapped directly (see KVM_QueueVGAData()) */
				kvm.pio_queue = true;
				kvm.vga_data_queued = false;
			}
		}
	}

	/* KVM replaces VMCALL in the guest's memory by the VMMCALL of an AMD host (or the reverse), and does nothing for
	 * MONITOR and MWAIT even if the guest's CPUID does not have them. The emulated CPUs raise #UD for all of them. */
#if defined(KVM_CAP_DISABLE_QUIRKS2) && defined(KVM_X86_QUIRK_FIX_HYPERCALL_INSN) && defined(KVM_X86_QUIRK_MWAIT_NEVER_UD_FAULTS)
	const int quirks = ioctl(kvm.dev,KVM_CHECK_EXTENSION,KVM_CAP_DISABLE_QUIRKS2); /* those that can be disabled */
	if (quirks > 0) {
		struct kvm_enable_cap cap;
		memset(&cap,0,sizeof(cap));
		cap.cap = KVM_CAP_DISABLE_QUIRKS2;
		cap.args[0] = (unsigned int)quirks & (KVM_X86_QUIRK_FIX_HYPERCALL_INSN | KVM_X86_QUIRK_MWAIT_NEVER_UD_FAULTS);
		if (cap.args[0] != 0 && ioctl(kvm.vm,KVM_ENABLE_CAP,&cap) < 0)
			LOG_MSG("KVM: cannot turn off the replacement of VMCALL: %s",strerror(errno));
	}
#endif

	/* An instruction that KVM cannot emulate (on MMIO) exits to DOSBox-X at any CPL, without a
	 * #UD for the guest (see KVM_EmulateOne()) */
	kvm.exit_on_emulation_failure = false;
#ifdef KVM_CAP_EXIT_ON_EMULATION_FAILURE
	if (ioctl(kvm.dev,KVM_CHECK_EXTENSION,KVM_CAP_EXIT_ON_EMULATION_FAILURE) > 0) {
		struct kvm_enable_cap cap;
		memset(&cap,0,sizeof(cap));
		cap.cap = KVM_CAP_EXIT_ON_EMULATION_FAILURE;
		cap.args[0] = 1;
		kvm.exit_on_emulation_failure = ioctl(kvm.vm,KVM_ENABLE_CAP,&cap) >= 0;
	}
#endif
	if (!kvm.exit_on_emulation_failure)
		LOG_MSG("KVM: the host KVM cannot report instructions it fails to emulate at CPL 3 (KVM_CAP_EXIT_ON_EMULATION_FAILURE): a guest program that uses x87 instructions on device memory gets an invalid opcode exception");

	/* INT3 exits to DOSBox-X (callback instructions, see callback.h) */
	kvm_dnow.reset();
	kvm_dnow.long_mode = false;
	kvm_dnow.active = false;
	for (auto &g : kvm_dnow.gate) g.wanted = false;
	if (!KVM_SetDebug(false)) {
		reason = KVM_Error("KVM_SET_GUEST_DEBUG");
		KVM_CoreShutdown();
		return false;
	}

	/* guest physical memory, built at the first KVM_RUN (the memory system is set up after
	 * the CPU) */
	kvm_mem.dirty = true;
	kvm_mem.dirty_lo = 0;
	kvm_mem.dirty_hi = ~(Bitu)0;
	MEM_AddMapChangeHandler(KVM_MapChange);

	if (!kvm.exit_registered) {
		kvm.exit_registered = true;
		AddExitFunction(AddExitFunctionFuncPair(KVM_CoreShutdownSection));
	}

	LOG_MSG("KVM: virtual machine and vCPU created (API %d, %d memory slots, immediate exit %s, registers through %s, %s video memory writes)",
		KVM_API_VERSION,kvm.memslots,ioctl(kvm.dev,KVM_CHECK_EXTENSION,KVM_CAP_IMMEDIATE_EXIT) > 0 ? "supported" : "not supported",
		kvm.sync_regs ? "kvm_run" : "ioctls",kvm.ring != NULL ? "queued" : "exiting");
	return true;
}

#endif /* C_KVM */
