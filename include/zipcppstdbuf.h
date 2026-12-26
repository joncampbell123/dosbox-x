
#ifndef ZIPSTREAMBUF
#define ZIPSTREAMBUF

#include "zip.h"
#include "unzip.h"
#include "ioapi.h"

#include <assert.h>
#include <string.h>
#include <algorithm>
#include <streambuf>
#include <vector>

#include "SDL.h"
#include "SDL_thread.h"
#include "cross.h"

/* std::streambuf for writing to ZIP archive directly.
 * ZIP archive writer can only write one file at a time, do not
 * use multiple instances of this C++ class at a time! No seeking,
 * only sequential output!
 *
 * With deflate=true the file must have been opened with method Z_DEFLATED and raw=1. Then this class compresses, which
 * minizip can only do on one thread: guest memory is cut into blocks, which several threads compress. Each block ends
 * at a byte boundary (Z_SYNC_FLUSH) and does not refer to the blocks before it, so one after the other they are a normal
 * deflate stream, that any ZIP program can read. */
class zip_ostreambuf : public std::streambuf {
public:
	using Base = std::streambuf;
	/* minizip takes the length as unsigned int, and returns the length of a read as int */
	static constexpr std::streamsize max_piece = 0x40000000;
	/* Windows guests: level 9 takes twice as long as level 6 and more, and saves less than 1% */
	static constexpr int level = 6;
	static constexpr size_t block_size = 1024u*1024u;
	static constexpr int max_threads = 8;
public:
	zip_ostreambuf(zipFile &n_zf,const bool n_deflate=false) : basic_streambuf(), zf(n_zf), deflating(n_deflate) { }
	virtual ~zip_ostreambuf() { close(); }
	zip_ostreambuf(const zip_ostreambuf &) = delete;
	zip_ostreambuf &operator=(const zip_ostreambuf &) = delete;
public:
	virtual std::streamsize xsputn(const Base::char_type *s, std::streamsize count) override {
		assert(zf != NULL);

		/* Nothing to write. This must not reach zipWriteInFileInZip(): an empty write can come
		 * with a NULL pointer (WRITE_POD_SIZE of an unallocated buffer), and zlib's crc32()
		 * returns the initial value for a NULL buffer, which reset the CRC of the file being
		 * written and left a save state whose file failed its CRC check on load. */
		if (count <= 0) return 0;
		if (zf_err != ZIP_OK) return 0;

		if (deflating) {
			const unsigned char *p = (const unsigned char*)s;
			size_t len = (size_t)count;

			/* small writes are collected to a block, large ones compressed from where they are */
			if (!pending.empty() || len < block_size) {
				const size_t n = (std::min)(len,block_size-pending.size());
				pending.insert(pending.end(),p,p+n);
				p += n; len -= n;
				if (pending.size() == block_size) {
					deflate_blocks(pending.data(),1);
					pending.clear();
				}
			}
			if (len >= block_size) {
				const size_t blocks = len / block_size;
				deflate_blocks(p,blocks);
				p += blocks*block_size; len -= blocks*block_size;
			}
			if (len > 0) pending.insert(pending.end(),p,p+len);

			return zf_err == ZIP_OK ? count : 0;
		}

		std::streamsize done = 0;
		while (done < count) {
			const std::streamsize n = (std::min)(count-done,std::streamsize(max_piece));
			if (!write_zip(s+done,(size_t)n)) return 0;
			done += n;
		}

		return count;
	}
public:
	int close(void) {
		int err;

		if (closed) return zf_err;
		closed = true;

		if (deflating) {
			if (zf_err == ZIP_OK) {
				block_t b;
				z_stream z;
				if (deflate_begin(z)) {
					deflate_block(z,b,pending.data(),pending.size(),Z_FINISH);
					deflateEnd(&z);
				}
				write_block(b,pending.size());
			}
			err = zipCloseFileInZipRaw64(zf,total,crc);
		}
		else {
			err = zipCloseFileInZip(zf);
		}

		if (err != ZIP_OK) return err;
		if (zf_err != ZIP_OK) return zf_err;
		return ZIP_OK;
	}
private:
	struct block_t {
		std::vector<unsigned char> out;
		size_t len = 0;
		uLong crc = 0;
		bool ok = false, done = false;
	};

	/* what the threads share: they take the blocks in order, the slots are a ring that the caller empties in order */
	struct job_t {
		const unsigned char *src = NULL;
		size_t blocks = 0, next = 0, written = 0;
		std::vector<block_t> slots;
		SDL_mutex *lock = NULL;
		SDL_cond *work = NULL, *ready = NULL;
	};

	static bool deflate_begin(z_stream &z) {
		memset(&z,0,sizeof(z));
		return deflateInit2(&z,level,Z_DEFLATED,-MAX_WBITS,8/*memory level*/,Z_DEFAULT_STRATEGY) == Z_OK;
	}

	static void deflate_block(z_stream &z,block_t &b,const unsigned char *src,size_t len,int flush) {
		static const unsigned char nothing = 0;

		b.ok = false;
		if (deflateReset(&z) != Z_OK) return;
		const size_t bound = (size_t)deflateBound(&z,(uLong)len) + 16u; /* and the end of Z_SYNC_FLUSH */
		if (b.out.size() < bound) b.out.resize(bound);

		z.next_in = (Bytef*)(uintptr_t)(len != 0 ? src : &nothing);
		z.avail_in = (uInt)len;
		z.next_out = b.out.data();
		z.avail_out = (uInt)b.out.size();
		const int err = deflate(&z,flush);
		if (z.avail_in != 0 || z.avail_out == 0 || err != (flush == Z_FINISH ? Z_STREAM_END : Z_OK)) return;

		b.len = b.out.size() - z.avail_out;
		b.crc = crc32(0,Z_NULL,0);
		if (len != 0) b.crc = crc32(b.crc,src,(uInt)len);
		b.ok = true;
	}

	static int SDLCALL worker(void *ptr) {
		job_t &job = *(job_t*)ptr;
		z_stream z;
		const bool ok = deflate_begin(z);

		SDL_LockMutex(job.lock);
		while (job.next < job.blocks) {
			if (job.next >= job.written + job.slots.size()) {
				SDL_CondWait(job.work,job.lock);
				continue;
			}
			const size_t i = job.next++;
			block_t &b = job.slots[i % job.slots.size()];
			SDL_UnlockMutex(job.lock);

			b.ok = false;
			if (ok) deflate_block(z,b,job.src+(i*block_size),block_size,Z_SYNC_FLUSH);

			SDL_LockMutex(job.lock);
			b.done = true;
			SDL_CondSignal(job.ready);
		}
		SDL_UnlockMutex(job.lock);
		if (ok) deflateEnd(&z);
		return 0;
	}

	void deflate_blocks(const unsigned char *src,size_t blocks) {
		SDL_Thread *thread[max_threads];
		const int want = blocks < 2 ? 0 : (int)(std::min)(blocks,(size_t)(std::min)(Cross_CPU_Count(),int(max_threads)));
		int threads = 0;

		if (want > 1) {
			job_t job;
			job.src = src;
			job.blocks = blocks;
			job.slots.resize((size_t)want*4u);
			job.lock = SDL_CreateMutex();
			job.work = SDL_CreateCond();
			job.ready = SDL_CreateCond();
			if (job.lock != NULL && job.work != NULL && job.ready != NULL) {
				while (threads < want) {
#if defined(C_SDL2)
					thread[threads] = SDL_CreateThread(worker,"Save state",&job);
#else
					thread[threads] = SDL_CreateThread(worker,&job);
#endif
					if (thread[threads] == NULL) break;
					threads++;
				}
			}
			if (threads > 0) {
				SDL_LockMutex(job.lock);
				for (size_t i=0;i < blocks;i++) {
					block_t &b = job.slots[i % job.slots.size()];
					while (!b.done) SDL_CondWait(job.ready,job.lock);
					SDL_UnlockMutex(job.lock);

					write_block(b,block_size);

					SDL_LockMutex(job.lock);
					b.done = false;
					job.written = i + 1;
					if (zf_err != ZIP_OK) job.blocks = 0; /* no more, the threads end */
					SDL_CondBroadcast(job.work);
					if (zf_err != ZIP_OK) break;
				}
				SDL_UnlockMutex(job.lock);
				for (int i=0;i < threads;i++) SDL_WaitThread(thread[i],NULL);
			}
			if (job.ready != NULL) SDL_DestroyCond(job.ready);
			if (job.work != NULL) SDL_DestroyCond(job.work);
			if (job.lock != NULL) SDL_DestroyMutex(job.lock);
			if (threads > 0) return;
		}

		/* one block, one CPU, or the host has no threads */
		block_t b;
		z_stream z;
		const bool ok = deflate_begin(z);
		for (size_t i=0;i < blocks && zf_err == ZIP_OK;i++) {
			if (ok) deflate_block(z,b,src+(i*block_size),block_size,Z_SYNC_FLUSH);
			write_block(b,block_size);
		}
		if (ok) deflateEnd(&z);
	}

	void write_block(const block_t &b,size_t len) {
		if (!b.ok) {
			zf_err = ZIP_INTERNALERROR;
			return;
		}
		if (!write_zip(b.out.data(),b.len)) return;
		crc = crc32_combine(crc,b.crc,(z_off_t)len);
		total += len;
	}

	bool write_zip(const void *s,size_t len) {
		const int err = zipWriteInFileInZip(zf, s, (unsigned int)len);
		if (err != ZIP_OK) zf_err = err;
		return err == ZIP_OK;
	}
private:
	zipFile zf = NULL;
	int zf_err = ZIP_OK;
	const bool deflating;
	bool closed = false;
	std::vector<unsigned char> pending;
	ZPOS64_T total = 0;
	uLong crc = 0;
};

class zip_istreambuf : public std::streambuf {
public:
	using Base = std::streambuf;
	static constexpr std::streamsize max_piece = 0x40000000;
public:
	zip_istreambuf(unzFile &n_zf) : basic_streambuf(), zf(n_zf) { }
	virtual ~zip_istreambuf() { close(); }
public:
	virtual std::streamsize xsgetn(Base::char_type *s, std::streamsize count) override {
		assert(zf != NULL);

		std::streamsize done = 0;
		while (done < count) {
			const std::streamsize n = (std::min)(count-done,std::streamsize(max_piece));
			const int err = unzReadCurrentFile(zf, (void*)(s+done), (unsigned int)n);
			if (err < 0) {
				zf_err = err;
				return 0;
			}
			done += err;
			if (err < n) break; /* end of the file */
		}

		return done;
	}
public:
	int close(void) {
		int err;

		if ((err=unzCloseCurrentFile(zf)) != UNZ_OK) return err;
		if (zf_err != UNZ_OK) return zf_err;
		return UNZ_OK;
	}
private:
	unzFile zf = NULL;
	int zf_err = UNZ_OK;
};


#endif

