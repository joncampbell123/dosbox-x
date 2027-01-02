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

#include <assert.h>

class CacheBlock {
public:
	void Clear(void);
	void LinkTo(Bitu index,CacheBlock * toblock) {
		assert(toblock);
		link[index].to=toblock;
		link[index].next=toblock->link[index].from;
		toblock->link[index].from=this;
	}
	// take back LinkTo(): the exit goes to the run loop again
	void Unlink(Bitu index);
	struct {
		uint16_t start,end;				//Where the page is the original code
		CodePageHandler * handler;		//Page containing this code
	} page;
	struct {
		uint8_t * start;					//Where in the cache are we
		uint8_t * xstart;					//Where to enter it, an executable address
		Bitu size;
		CacheBlock * next;
		uint8_t * wmapmask;
		uint16_t maskstart;
		uint16_t masklen;
	} cache;
	struct {
		Bitu index;
		CacheBlock * next;
	} hash;
	struct {
		CacheBlock * to;
		CacheBlock * next;
		CacheBlock * from;
	} link[2];
	CacheBlock * crossblock;
};

static struct {
	struct {
		CacheBlock * first;
		CacheBlock * active;
		CacheBlock * free;
		CacheBlock * running;
		Bitu used;					// blocks taken from cache_blocks[] since the last reset
	} block;
	uint8_t * pos;
	CodePageHandler * free_pages;
	CodePageHandler * used_pages;
	CodePageHandler * last_page;
	Bitu pages_made;		// page handlers made so far, up to CACHE_PAGES*cache_factor
} cache;

// set when a block is thrown away, 0 when the translated code is entered: a store that finds it set
// may have changed the block it is in, and leaves the block
static uint32_t cache_cleared=0;

static CacheBlock link_blocks[2];

void CacheBlock::Unlink(Bitu index) {
	if (link[index].to==&link_blocks[index]) return;
	CacheBlock * * where=&link[index].to->link[index].from;
	while (*where && *where!=this) where=&(*where)->link[index].next;
	if (*where) *where=link[index].next;
	link[index].next=nullptr;
	link[index].to=&link_blocks[index];
}

class CodePageHandler : public PageHandler {
public:
	CodePageHandler() {
		invalidation_map=NULL;
	}
	void SetupAt(Bitu _phys_page,PageHandler * _old_pagehandler) {
		phys_page=_phys_page;
		old_pagehandler=_old_pagehandler;
		flags=old_pagehandler->flags|(cpu.code.big ? PFLAG_HASCODE32:PFLAG_HASCODE16);
		flags&=~PFLAG_WRITEABLE;
		active_blocks=0;
		active_count=16;
		rom=(old_pagehandler->flags&PFLAG_HASROM)!=0;
		hostmem_valid=false;	// hostmem may be the one of the previous page until mapped
		UpdateFastWrite();
		memset(&hash_map,0,sizeof(hash_map));
		memset(&write_map,0,sizeof(write_map));
		if (invalidation_map!=NULL) {
			free(invalidation_map);
			invalidation_map=NULL;
		}
	}
	bool InvalidateRange(Bitu start,Bitu end) {
		Bits index=1+(end>>DYN_HASH_SHIFT);
		bool is_current_block=false;
		uint32_t ip_point=SegPhys(cs)+reg_eip;
		ip_point=(uint32_t)((PAGING_GetPhysicalPage(ip_point)-(phys_page<<12))+(ip_point&0xfff));
		while (index>=0) {
			Bitu map=0;
			for (Bitu count=start;count<=end;count++) map+=write_map[count];
			if (!map) return is_current_block;
			CacheBlock * block=hash_map[index];
			while (block) {
				CacheBlock * nextblock=block->hash.next;
				if (start<=block->page.end && end>=block->page.start) {
					if (ip_point<=block->page.end && ip_point>=block->page.start) is_current_block=true;
					// the running block started in the page before and continues here (no hash index)
					if (!block->hash.index && block->crossblock && block->crossblock==cache.block.running) is_current_block=true;
					block->Clear();
				}
				block=nextblock;
			}
			index--;
		}
		return is_current_block;
	}

	// memory written directly, not through this handler (MEM_CodeWritten())
	void CodeWritten(Bitu start,Bitu end) override {
		if (!active_blocks) return;
		Bitu ofs=start;
		while (ofs<=end && write_map[ofs]==0) ofs++;
		if (ofs>end) return;	// no code there
		// not InvalidateRange(), which adds up write_map for the whole range at each step
		for (Bits index=1+(Bits)(end>>DYN_HASH_SHIFT);index>=0 && active_blocks;index--) {
			CacheBlock * block=hash_map[index];
			while (block) {
				CacheBlock * nextblock=block->hash.next;
				if (start<=block->page.end && end>=block->page.start) block->Clear();
				block=nextblock;
			}
		}
	}
	void writeb(PhysPt addr,uint8_t val) override {
		if (GCC_UNLIKELY(old_pagehandler->flags&PFLAG_HASROM)) return;
		if (GCC_UNLIKELY((old_pagehandler->flags&PFLAG_READABLE)!=PFLAG_READABLE)) {
			E_Exit("wb:non-readable code page found that is no ROM page");
		}
		addr&=4095;
		if (host_readb(hostmem+addr)==(uint8_t)val) return;
		host_writeb(hostmem+addr,val);
		if ((*(uint8_t*)&write_map[addr]) == 0) {
			if (active_blocks) return;
			active_count--;
			if (!active_count) Release();
			return;
		} else if (!invalidation_map) {
			invalidation_map=(uint8_t*)malloc(4096);
			memset(invalidation_map,0,4096);
		}
		invalidation_map[addr]++;
		InvalidateRange(addr,addr);
	}
	void writew(PhysPt addr,uint16_t val) override {
		if (GCC_UNLIKELY(old_pagehandler->flags&PFLAG_HASROM)) return;
		if (GCC_UNLIKELY((old_pagehandler->flags&PFLAG_READABLE)!=PFLAG_READABLE)) {
			E_Exit("ww:non-readable code page found that is no ROM page");
		}
		addr&=4095;
		if (host_readw(hostmem+addr)==(uint16_t)val) return;
		host_writew(hostmem+addr,val);
		if ((*(uint16_t*)&write_map[addr]) == 0) {
			if (active_blocks) return;
			active_count--;
			if (!active_count) Release();
			return;
		} else if (!invalidation_map) {
			invalidation_map=(uint8_t*)malloc(4096);
			memset(invalidation_map,0,4096);
		}
		(*(uint16_t*)&invalidation_map[addr])+=0x101;
		InvalidateRange(addr,addr+1);
	}
	void writed(PhysPt addr,uint32_t val) override {
		if (GCC_UNLIKELY(old_pagehandler->flags&PFLAG_HASROM)) return;
		if (GCC_UNLIKELY((old_pagehandler->flags&PFLAG_READABLE)!=PFLAG_READABLE)) {
			E_Exit("wd:non-readable code page found that is no ROM page");
		}
		addr&=4095;
		if (host_readd(hostmem+addr)==(uint32_t)val) return;
		host_writed(hostmem+addr,val);
		if ((*(uint32_t*)&write_map[addr]) == 0) {
			if (active_blocks) return;
			active_count--;
			if (!active_count) Release();
			return;
		} else if (!invalidation_map) {
			invalidation_map=(uint8_t*)malloc(4096);
			memset(invalidation_map,0,4096);
		}
		(*(uint32_t*)&invalidation_map[addr])+=0x1010101;
		InvalidateRange(addr,addr+3);
	}
	bool writeb_checked(PhysPt addr,uint8_t val) override {
		if (GCC_UNLIKELY(old_pagehandler->flags&PFLAG_HASROM)) return false;
		if (GCC_UNLIKELY((old_pagehandler->flags&PFLAG_READABLE)!=PFLAG_READABLE)) {
			E_Exit("cb:non-readable code page found that is no ROM page");
		}
		addr&=4095;
		if (host_readb(hostmem+addr)==(uint8_t)val) return false;
		if ((*(uint8_t*)&write_map[addr]) == 0) {
			if (!active_blocks) {
				active_count--;
				if (!active_count) Release();
			}
		} else {
			if (!invalidation_map) {
				invalidation_map=(uint8_t*)malloc(4096);
				memset(invalidation_map,0,4096);
			}
			invalidation_map[addr]++;
			if (InvalidateRange(addr,addr)) {
				cpu.exception.which=SMC_CURRENT_BLOCK;
				return true;
			}
		}
		host_writeb(hostmem+addr,val);
		return false;
	}
	bool writew_checked(PhysPt addr,uint16_t val) override {
		if (GCC_UNLIKELY(old_pagehandler->flags&PFLAG_HASROM)) return false;
		if (GCC_UNLIKELY((old_pagehandler->flags&PFLAG_READABLE)!=PFLAG_READABLE)) {
			E_Exit("cw:non-readable code page found that is no ROM page");
		}
		addr&=4095;
		if (host_readw(hostmem+addr)==(uint16_t)val) return false;
		if ((*(uint16_t*)&write_map[addr]) == 0) {
			if (!active_blocks) {
				active_count--;
				if (!active_count) Release();
			}
		} else {
			if (!invalidation_map) {
				invalidation_map=(uint8_t*)malloc(4096);
				memset(invalidation_map,0,4096);
			}
			(*(uint16_t*)&invalidation_map[addr])+=0x101;
			if (InvalidateRange(addr,addr+1)) {
				cpu.exception.which=SMC_CURRENT_BLOCK;
				return true;
			}
		}
		host_writew(hostmem+addr,val);
		return false;
	}
	bool writed_checked(PhysPt addr,uint32_t val) override {
		if (GCC_UNLIKELY(old_pagehandler->flags&PFLAG_HASROM)) return false;
		if (GCC_UNLIKELY((old_pagehandler->flags&PFLAG_READABLE)!=PFLAG_READABLE)) {
			E_Exit("cd:non-readable code page found that is no ROM page");
		}
		addr&=4095;
		if (host_readd(hostmem+addr)==(uint32_t)val) return false;
		if ((*(uint32_t*)&write_map[addr]) == 0) {
			if (!active_blocks) {
				active_count--;
				if (!active_count) Release();
			}
		} else {
			if (!invalidation_map) {
				invalidation_map=(uint8_t*)malloc(4096);
				memset(invalidation_map,0,4096);
			}
			(*(uint32_t*)&invalidation_map[addr])+=0x1010101;
			if (InvalidateRange(addr,addr+3)) {
				cpu.exception.which=SMC_CURRENT_BLOCK;
				return true;
			}
		}
		host_writed(hostmem+addr,val);
		return false;
	}
    void AddCacheBlock(CacheBlock * block) {
		Bitu index=1+(block->page.start>>DYN_HASH_SHIFT);
		block->hash.next=hash_map[index];
		block->hash.index=index;
		hash_map[index]=block;
		block->page.handler=this;
		active_blocks++;UpdateFastWrite();
	}
    void AddCrossBlock(CacheBlock * block) {
		block->hash.next=hash_map[0];
		block->hash.index=0;
		hash_map[0]=block;
		block->page.handler=this;
		active_blocks++;UpdateFastWrite();
	}
	void DelCacheBlock(CacheBlock * block) {
		active_blocks--;UpdateFastWrite();
		active_count=16;
		CacheBlock * * where=&hash_map[block->hash.index];
		while (*where!=block) {
			where=&((*where)->hash.next);
			//Will crash if a block isn't found, which should never happen.
		}
		*where=block->hash.next;
		if (GCC_UNLIKELY(block->cache.wmapmask!=NULL)) {
			for (Bitu i=block->page.start;i<block->cache.maskstart;i++) {
				if (write_map[i]) write_map[i]--;
			}
			Bitu maskct=0;
			for (Bitu i=block->cache.maskstart;i<=block->page.end;i++,maskct++) {
				if (write_map[i]) {
					if ((maskct>=block->cache.masklen) || (!block->cache.wmapmask[maskct])) write_map[i]--;
				}
			}
			free(block->cache.wmapmask);
			block->cache.wmapmask=NULL;
		} else {
			for (Bitu i=block->page.start;i<=block->page.end;i++) {
				if (write_map[i]) write_map[i]--;
			}
		}
	}
	void Release(void) {
		MEM_SetPageHandler(phys_page,1,old_pagehandler);
		PAGING_ClearTLB();
		if (prev) prev->next=next;
		else cache.used_pages=next;
		if (next) next->prev=prev;
		else cache.last_page=prev;
		next=cache.free_pages;
		cache.free_pages=this;
		prev=nullptr;
	}
	void ClearRelease(void) {
		for (Bitu index=0;index<(1+DYN_PAGE_HASH);index++) {
			CacheBlock * block=hash_map[index];
			while (block) {
				CacheBlock * nextblock=block->hash.next;
				block->page.handler=nullptr;			//No need, full clear
				block->Clear();
				block=nextblock;
			}
		}
		Release();
	}
	CacheBlock * FindCacheBlock(Bitu start) {
		CacheBlock * block=hash_map[1+(start>>DYN_HASH_SHIFT)];
		while (block) {
			if (block->page.start==start) return block;
			block=block->hash.next;
		}
		return nullptr;
	}
	HostPt GetHostReadPt(PageNum phys_page) override {
		hostmem=old_pagehandler->GetHostReadPt(phys_page);
		hostmem_valid=true;
		UpdateFastWrite();
		return hostmem;
	}
	HostPt GetHostWritePt(PageNum phys_page) override {
		return GetHostReadPt( phys_page );
	}
public:
	uint8_t write_map[4096];
	uint8_t * invalidation_map;
	// the page memory while a write where write_map is zero only has to store the value (the
	// page holds blocks and is not ROM, see writeb_checked), else NULL: the inline write path
	// of the x86-64 backend stores directly then (dyn_codepage_write_inline, decoder.h)
	HostPt fast_write = NULL;
	CodePageHandler * next, * prev;
private:
	PageHandler * old_pagehandler;
	CacheBlock * hash_map[1+DYN_PAGE_HASH];
	Bitu active_blocks;
	Bitu active_count;
	HostPt hostmem;	
	Bitu phys_page;
	bool rom = false;
	bool hostmem_valid = false;

	void UpdateFastWrite(void) {
		fast_write = (active_blocks && !rom && hostmem_valid) ? hostmem : NULL;
	}
};

#if C_TARGETCPU == X86_64
// where the inline code page write finds what it checks (dyn_codepage_write_inline)
static struct {
	uint64_t vptr;			// the CodePageHandler vtable pointer
	int32_t fast_write;		// offsets of the members
	int32_t write_map;
} dyn_codepage_layout;

static inline void dyn_codepage_layout_init(void) {
	if (dyn_codepage_layout.vptr) return;
	CodePageHandler* p=new CodePageHandler();
	memcpy(&dyn_codepage_layout.vptr,(const void*)p,sizeof(uint64_t));
	dyn_codepage_layout.fast_write=(int32_t)((uint8_t*)&p->fast_write-(uint8_t*)p);
	dyn_codepage_layout.write_map=(int32_t)((uint8_t*)&p->write_map[0]-(uint8_t*)p);
	delete p;
}
#endif


static CacheBlock * cache_blocks=NULL;
static Bitu cache_factor=1;		// CACHE_TOTAL, CACHE_PAGES and CACHE_BLOCKS times this, set once by cache_init()

static INLINE void cache_addunsedblock(CacheBlock * block) {
	block->cache.next=cache.block.free;
	cache.block.free=block;
}

static CacheBlock * cache_getblock(void) {
	// get a free cache block and advance the free pointer; with none on the free list, take the
	// next one that was not used since the last reset (which only has to clear the used ones)
	CacheBlock * ret=cache.block.free;
	if (ret) cache.block.free=ret->cache.next;
	else {
		if (cache.block.used>=CACHE_BLOCKS*cache_factor) E_Exit("Ran out of CacheBlocks");
		ret=&cache_blocks[cache.block.used++];
		ret->link[0].to=(CacheBlock *)1;
		ret->link[1].to=(CacheBlock *)1;
	}
	ret->cache.next=nullptr;
	return ret;
}

void CacheBlock::Clear(void) {
	Bitu ind;
	cache_cleared=1;
	/* Check if this is not a cross page block */
	if (hash.index) for (ind=0;ind<2;ind++) {
		CacheBlock * fromlink=link[ind].from;
		link[ind].from=nullptr;
		while (fromlink) {
			CacheBlock * nextlink=fromlink->link[ind].next;
			fromlink->link[ind].next=nullptr;
			fromlink->link[ind].to=&link_blocks[ind];
			fromlink=nextlink;
		}
		if (link[ind].to!=&link_blocks[ind]) {
			CacheBlock * * wherelink=&link[ind].to->link[ind].from;
			while (*wherelink != this && *wherelink) {
				wherelink = &(*wherelink)->link[ind].next;
			}
			if(*wherelink) 
				*wherelink = (*wherelink)->link[ind].next;
			else
				LOG(LOG_CPU,LOG_ERROR)("Cache anomaly. please investigate");
		}
	} else 
		cache_addunsedblock(this);
	if (crossblock) {
		crossblock->crossblock=nullptr;
		crossblock->Clear();
		crossblock=nullptr;
	}
	if (page.handler) {
		page.handler->DelCacheBlock(this);
		page.handler=nullptr;
	}
	if (cache.wmapmask){
		free(cache.wmapmask);
		cache.wmapmask=NULL;
	}
}

static INLINE void *cache_rwtox(void *x);

static CacheBlock * cache_openblock(void) {
	CacheBlock * block=cache.block.active;
	/* check for enough space in this block */
	Bitu size=block->cache.size;
	CacheBlock * nextblock=block->cache.next;
	if (block->page.handler) 
		block->Clear();
	while (size<CACHE_MAXSIZE) {
		if (!nextblock) 
			goto skipresize;
		size+=nextblock->cache.size;
		CacheBlock * tempblock=nextblock->cache.next;
		if (nextblock->page.handler) 
			nextblock->Clear();
		cache_addunsedblock(nextblock);
		nextblock=tempblock;
	}
skipresize:
	block->cache.size=size;
	block->cache.next=nextblock;
	cache.pos=block->cache.start;
	block->cache.xstart=(uint8_t*)cache_rwtox(block->cache.start);	// dyn_check_crosspage() changes it
	return block;
}

static void cache_closeblock(void) {
	CacheBlock * block=cache.block.active;
	block->link[0].to=&link_blocks[0];
	block->link[1].to=&link_blocks[1];
	block->link[0].from=nullptr;
	block->link[1].from=nullptr;
	block->link[0].next=nullptr;
	block->link[1].next=nullptr;
	/* Close the block with correct alignments */
	Bitu written=cache.pos-block->cache.start;
	if (written>block->cache.size) {
		if (!block->cache.next) {
			if (written > block->cache.size + CACHE_MAXSIZE) E_Exit("CacheBlock overrun 1 %d",(int)(written-block->cache.size));
        }
        else {
            E_Exit("CacheBlock overrun 2 written %d size %d", (int)written, (int)block->cache.size);
        }
	} else {
		Bitu new_size;
		Bitu left=block->cache.size-written;
		/* Smaller than cache align then don't bother to resize */
		if (left>CACHE_ALIGN) {
			new_size=((written-1)|(CACHE_ALIGN-1))+1;
			CacheBlock * newblock=cache_getblock();
			newblock->cache.start=block->cache.start+new_size;
			newblock->cache.size=block->cache.size-new_size;
			newblock->cache.next=block->cache.next;
			newblock->cache.xstart=(uint8_t*)cache_rwtox(newblock->cache.start);
			block->cache.next=newblock;
			block->cache.size=new_size;
		}
	}
	/* Advance the active block pointer */
	if (!block->cache.next) {
//		LOG_MSG("Cache full restarting");
		cache.block.active=cache.block.first;
	} else {
		cache.block.active=block->cache.next;
	}
}

static INLINE void cache_addb(uint8_t val,uint8_t *pos) {
	*pos=val;
}
static INLINE void cache_addb(uint8_t val) {
	uint8_t *pos=cache.pos+1;
	cache_addb(val,cache.pos);
	cache.pos=pos;
}

static INLINE void cache_addw(uint16_t val,uint8_t *pos) {
	*(uint16_t*)pos=val;
}
static INLINE void cache_addw(uint16_t val) {
	uint8_t *pos=cache.pos+2;
	cache_addw(val,cache.pos);
	cache.pos=pos;
}

static INLINE void cache_addd(uint32_t val,uint8_t *pos) {
	*(uint32_t*)pos=val;
}
static INLINE void cache_addd(uint32_t val) {
	uint8_t *pos=cache.pos+4;
	cache_addd(val,cache.pos);
	cache.pos=pos;
}

static INLINE void cache_addq(uint64_t val,uint8_t *pos) {
	*(uint64_t*)pos=val;
}
static INLINE void cache_addq(uint64_t val) {
	uint8_t *pos=cache.pos+8;
	cache_addq(val,cache.pos);
	cache.pos=pos;
}

static void gen_return(BlockReturnDynX86 retcode);
static void gen_dispatch_init(void);
static void gen_link_check_init(Bitu index);

static uint8_t * cache_code_start_ptr=NULL;
static uint8_t * cache_code=NULL;
static uint8_t * cache_code_link_blocks=NULL;

#if defined(__LP64__) || defined(_WIN64)
/* room for the shared routines of dyn_codepage_write_shared, a multiple of the page size. They stay
 * when the cache is reset */
# define CACHE_SHARED	(65536)
#else
# define CACHE_SHARED	(0)
#endif
static uint8_t * cache_code_shared=NULL;

static bool cache_initialized = false;

#include "cpu/dynamic_alloc_common.h"

static void cache_ensure_allocation(void) {
	if (cache_code_start_ptr==NULL) {
        cache_dynamic_common_alloc(CACHE_TOTAL*cache_factor+CACHE_MAXSIZE+CACHE_SHARED); /* sets cache_code_start_ptr/cache_code */
 
		cache_code_link_blocks=cache_code;
		cache_code+=PAGESIZE_TEMP;
		cache_code_shared=cache_code;
		cache_code+=CACHE_SHARED;
	}
}

static void cache_init(bool enable) {
	if (enable) {
		if (cache_initialized) return;
		cache_initialized = true;
		if (cache_blocks == NULL) {
			// the cache is allocated once, before the RAM: take the size from the settings (see Init_RAM())
			const Section_prop * section=static_cast<Section_prop *>(control->GetSection("dosbox"));
			const int64_t kb=(int64_t)section->Get_int("memsizekb")+(int64_t)section->Get_int("memsize")*1024;
			if (kb > (int64_t)CACHE_LARGE_MEMORY*1024) cache_factor=CACHE_LARGE_FACTOR;
			// zeroed, and not touched by the host until used
			cache_blocks=(CacheBlock*)calloc(CACHE_BLOCKS*cache_factor,sizeof(CacheBlock));
			if (!cache_blocks) E_Exit("Allocating cache_blocks has failed");
			cache.block.free=nullptr;
			cache.block.used=0;
		}
		if (cache_code_start_ptr==NULL) {
			cache_ensure_allocation();

			CacheBlock * block=cache_getblock();
			cache.block.first=block;
			cache.block.active=block;
			block->cache.start=&cache_code[0];
			block->cache.xstart=(uint8_t*)cache_rwtox(block->cache.start);
			block->cache.size=CACHE_TOTAL*cache_factor;
			block->cache.next=nullptr;								//Last block in the list
		}
		/* Setup the default blocks for block linkage returns */
		cache.pos=&cache_code_link_blocks[0];
		link_blocks[0].cache.start=cache.pos;
		link_blocks[0].cache.xstart=(uint8_t*)cache_rwtox(link_blocks[0].cache.start);
		gen_return(BR_Link1);
		cache.pos=&cache_code_link_blocks[32];
		link_blocks[1].cache.start=cache.pos;
		link_blocks[1].cache.xstart=(uint8_t*)cache_rwtox(link_blocks[1].cache.start);
		gen_return(BR_Link2);
		cache.pos=&cache_code_link_blocks[1024];
		gen_link_check_init(0);
		cache.pos=&cache_code_link_blocks[1152];
		gen_link_check_init(1);
		cache.pos=&cache_code_link_blocks[512];
		gen_dispatch_init();
		perf_jit_code_load(cache_rwtox(cache_code_link_blocks),cache_code_link_blocks,PAGESIZE_TEMP,"dynx86 runcode+link stubs");
	}
}

static void cache_close(void) {
/*	for (;;) {
		if (cache.used_pages) {
			CodePageHandler * cpage=cache.used_pages;
			CodePageHandler * npage=cache.used_pages->next;
			cpage->ClearRelease();
			delete cpage;
			cache.used_pages=npage;
		} else break;
	}
	if (cache_blocks != NULL) {
		free(cache_blocks);
		cache_blocks = NULL;
	}
	if (cache_code_start_ptr != NULL) {
		### care: under windows VirtualFree() has to be used if
		###       VirtualAlloc was used for memory allocation
		free(cache_code_start_ptr);
		cache_code_start_ptr = NULL;
	}
	cache_code = NULL;
	cache_code_link_blocks = NULL;
	cache_initialized = false; */
}

static void cache_reset(void) {
	if (cache_initialized) {
		while (cache.used_pages) cache.used_pages->ClearRelease();

		memset(cache_blocks,0,sizeof(CacheBlock)*cache.block.used);
		cache.block.free=nullptr;
		cache.block.used=0;

		cache_ensure_allocation();

		CacheBlock * block=cache_getblock();
		cache.block.first=block;
		cache.block.active=block;
		block->cache.start=&cache_code[0];
		block->cache.xstart=(uint8_t*)cache_rwtox(block->cache.start);
		block->cache.size=CACHE_TOTAL*cache_factor;
		block->cache.next=nullptr;								//Last block in the list

		/* Setup the default blocks for block linkage returns */
		cache.pos=&cache_code_link_blocks[0];
		link_blocks[0].cache.start=cache.pos;
		link_blocks[0].cache.xstart=(uint8_t*)cache_rwtox(link_blocks[0].cache.start);
		gen_return(BR_Link1);
		cache.pos=&cache_code_link_blocks[32];
		link_blocks[1].cache.start=cache.pos;
		link_blocks[1].cache.xstart=(uint8_t*)cache_rwtox(link_blocks[1].cache.start);
		gen_return(BR_Link2);
		cache.pos=&cache_code_link_blocks[1024];
		gen_link_check_init(0);
		cache.pos=&cache_code_link_blocks[1152];
		gen_link_check_init(1);
		cache.pos=&cache_code_link_blocks[512];
		gen_dispatch_init();
	}
}
