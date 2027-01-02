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

#include "cdrom.h"
#include <cassert>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <sstream>
#include <vector>
#include <map>
#include <algorithm>
#include <sys/stat.h>

#if !defined(WIN32)
#include <libgen.h>
#else
#include <cstring>
#endif

#if defined(WORDS_BIGENDIAN)
#define IS_BIGENDIAN true
#else
#define IS_BIGENDIAN false
#endif

#include "cross.h"
#include "drives.h"
#include "logging.h"
#include "support.h"
void CS4231_FeedAuxSource(int src, const int16_t *samples, Bitu frames, unsigned channels, bool swap, Bitu rate); /* cs4231.cpp */
#include "setup.h"

#if (defined( __MINGW32__) && !defined(__MINGW64__ )) || defined(LINUX)
#pragma push_macro("__inline__")
#endif
#include "src/libs/decoders/audio_convert.c"
#include "src/libs/decoders/SDL_sound.c"
#include "src/libs/decoders/vorbis.c"
#include "src/libs/decoders/flac.c"
#include "src/libs/decoders/opus.c"
#include "src/libs/decoders/wav.c"
#include "src/libs/decoders/mp3_seek_table.cpp"
#include "src/libs/decoders/mp3.cpp"
#include "src/libs/decoders/dr_flac.h"
#if (defined( __MINGW32__) && !defined(__MINGW64__ )) || defined(LINUX)
#pragma pop_macro("__inline__")
#endif
#include "src/libs/libchdr/chd.h"
#include "src/libs/libchdr/libchdr_chd.c"
#include "src/libs/libchdr/libchdr_cdrom.c"
#include "src/libs/libchdr/libchdr_flac.c"
#include "src/libs/libchdr/libchdr_huffman.c"
#include "src/libs/libchdr/libchdr_bitstream.c"
#include "src/libs/libchdr/lzma/LzmaDec.c"
#include "src/libs/libchdr/lzma/LzmaEnc.c"
#include "src/libs/libchdr/lzma/LzFind.c"
#include "src/libs/libchdr/zstd/common/entropy_common.c"
#include "src/libs/libchdr/zstd/common/error_private.c"
#include "src/libs/libchdr/zstd/common/fse_decompress.c"
#include "src/libs/libchdr/zstd/common/zstd_common.c"
#include "src/libs/libchdr/zstd/decompress/huf_decompress.c"
#include "src/libs/libchdr/zstd/decompress/zstd_decompress_block.c"
#include "src/libs/libchdr/zstd/decompress/zstd_decompress.c"
#include "src/libs/libchdr/zstd/decompress/zstd_ddict.c"

using namespace std;

// String maximums, local to this file
#define MAX_LINE_LENGTH 512
#define MAX_FILENAME_LENGTH 256

std::string get_basename(const std::string& filename) {
	// Guard against corner cases: '', '/', '\', 'a'
	if (filename.length() <= 1)
		return filename;

	// Find the last slash, but if not is set to zero
	size_t slash_pos = filename.find_last_of("/\\");

	// If the slash is the last character
	if (slash_pos == filename.length() - 1)
		slash_pos = 0;

	// Otherwise if the slash is found mid-string
	else if (slash_pos > 0)
		slash_pos++;
	return filename.substr(slash_pos);
}

// STL type shorteners, local to this file
using track_iter       = vector<CDROM_Interface_Image::Track>::iterator;
using track_const_iter = vector<CDROM_Interface_Image::Track>::const_iterator;
using tracks_size_t    = vector<CDROM_Interface_Image::Track>::size_type;

// Report bad seeks that would go beyond the end of the track
CDROM_Interface_Image::BinaryFile::BinaryFile(const char *filename, bool &error)
        :TrackFile(RAW_SECTOR_SIZE)
{
	file = new ifstream(filename, ios::in | ios::binary);
	// If new fails, an exception is generated and scope leaves this constructor
	error = file->fail();
#if defined(WIN32) && !defined(__MINGW32__) // Wengier: disable for MinGW for now but it appears to work on my MinGW version
    if (error) {
        typedef wchar_t host_cnv_char_t;
        host_cnv_char_t *CodePageGuestToHost(const char *s);
        const host_cnv_char_t* host_name = CodePageGuestToHost(filename);
        if (host_name != NULL) {
            file = new ifstream(host_name, ios::in | ios::binary);
            error = file->fail();
        }
    }
#endif
}

CDROM_Interface_Image::BinaryFile::~BinaryFile()
{
	// Guard: only cleanup if needed
	if (file == nullptr)
		return;

	delete file;
	file = nullptr;
}

bool CDROM_Interface_Image::BinaryFile::read(uint8_t *buffer,int64_t offset, int count)
{
    if (!seek(offset)) return false;
	file->seekg((streampos)offset, ios::beg);
	file->read((char*)buffer, count);
	return !(file->fail());
}

int64_t CDROM_Interface_Image::BinaryFile::getLength()
{
	file->seekg(0, ios::end);
	int64_t length = (int64_t)file->tellg();
	if (file->fail()) return -1;
	return length;
}

uint16_t CDROM_Interface_Image::BinaryFile::getEndian()
{
	// Image files are read into native-endian byte-order
	#if defined(WORDS_BIGENDIAN)
	return AUDIO_S16MSB;
	#else
	return AUDIO_S16LSB;
	#endif
}

bool CDROM_Interface_Image::BinaryFile::seek(int64_t offset)
{
	const auto pos = static_cast<std::streamoff>(offset);
	if (file->tellg() == pos)
		return true;

	file->seekg(pos, std::ios::beg);

	// If the first seek attempt failed, then try harder
	if (file->fail()) {
		file->clear();                   // clear fail and eof bits
		file->seekg(0, std::ios::beg);   // "I have returned."
		file->seekg(pos, std::ios::beg); // "It will be done."
	}
	return !file->fail();
}

uint16_t CDROM_Interface_Image::BinaryFile::decode(uint8_t *buffer)
{
    if (static_cast<uint32_t>(file->tellg()) != audio_pos)
		if (!seek(audio_pos)) return 0;

	file->read((char*)buffer, chunkSize);
    const uint16_t bytes_read = (uint16_t)file->gcount();
    audio_pos += bytes_read;
	if (bytes_read == chunkSize) audio_pos += audio_skip;
	return bytes_read;
}

CDROM_Interface_Image::SplitFile::SplitFile(const std::vector<std::string> &names, bool &error)
	: TrackFile(RAW_SECTOR_SIZE)
{
	error = names.empty();
	for (const std::string &name : names) {
		Part part = {new BinaryFile(name.c_str(), error), length, 0};
		parts.push_back(part);
		if (!error) parts.back().length = part.file->getLength();
		if (error || parts.back().length < 0) {
			error = true;
			return;
		}
		length += parts.back().length;
	}
}

CDROM_Interface_Image::SplitFile::~SplitFile()
{
	for (Part &part : parts) delete part.file;
}

bool CDROM_Interface_Image::SplitFile::read(uint8_t *buffer, int64_t offset, int count)
{
	if (offset < 0 || count < 0 || offset + count > length) return false;
	for (Part &part : parts) { // a sector may be in two of them
		if (count == 0) break;
		const int64_t at = offset - part.start;
		if (at >= part.length) continue;
		const int bytes = (int)(std::min)((int64_t)count, part.length - at);
		if (!part.file->read(buffer, at, bytes)) return false;
		buffer += bytes;
		offset += bytes;
		count -= bytes;
	}
	return count == 0;
}

uint16_t CDROM_Interface_Image::SplitFile::decode(uint8_t *buffer)
{
	const int64_t left = length - (int64_t)audio_pos;
	const uint16_t bytes = (uint16_t)(std::max)((int64_t)0, (std::min)((int64_t)chunkSize, left));
	if (bytes == 0 || !read(buffer, audio_pos, bytes)) return 0;
	audio_pos += bytes;
	if (bytes == chunkSize) audio_pos += audio_skip;
	return bytes;
}

CDROM_Interface_Image::AudioFile::AudioFile(const char *filename, bool &error)
	: TrackFile(4096)
{
	// Use the audio file's actual sample rate and number of channels as opposed to overriding
	Sound_AudioInfo desired = {AUDIO_S16, 0, 0};
	sample = Sound_NewSampleFromFile(filename, &desired, chunkSize);
	if (sample) {
		error = false;
		std::string filename_only(filename);
		filename_only = filename_only.substr(filename_only.find_last_of("\\/") + 1);
		LOG_MSG("CDROM: Loaded %s [%d Hz %d-channel length %.1f min.]", filename_only.c_str(), this->getRate(), this->getChannels(), this->getLength()/10584000.0);
	} else
		error = true;
}

CDROM_Interface_Image::AudioFile::~AudioFile()
{
	// Guard to prevent double-free or nullptr free
	if (sample == nullptr)
		return;

	Sound_FreeSample(sample);
	sample = nullptr;
}

/**
 *  Seek takes in a Redbook CD-DA byte offset relative to the track's start
 *  time and returns true if the seek succeeded.
 * 
 *  When dealing with a raw bin/cue file, this requested byte position maps
 *  one-to-one with the bytes in raw binary image, as we see used in the
 *  BinaryTrack::seek() function.  However, when dealing with codec-based
 *  tracks, we need the codec's help to seek to the equivalent redbook position
 *  within the track, regardless of the track's sampling rate, bit-depth,
 *  or number of channels.  To do this, we convert the byte offset to a
 *  time-offset, and use the Sound_Seek() function to move the read position.
 */
bool CDROM_Interface_Image::AudioFile::seek(int64_t offset)
{
	#ifdef DEBUG
	const auto begin = std::chrono::steady_clock::now();
	#endif

	if (audio_pos == (uint32_t)offset) {
#ifdef DEBUG
		LOG_MSG("CDROM: seek to %u avoided with position-tracking", offset);
#endif
		return true;
    }

	// Convert the byte-offset to a time offset (milliseconds)
	const bool result = Sound_Seek(sample, lround(offset/176.4f));
	audio_pos = result ? (uint32_t)offset : UINT32_MAX;

	#ifdef DEBUG
	const auto end = std::chrono::steady_clock::now();
	LOG_MSG("%s CDROM: seek(%u) took %f ms", get_time(), offset, chrono::duration <double, milli> (end - begin).count());
	#endif

	return result;
}

uint16_t CDROM_Interface_Image::AudioFile::decode(uint8_t *buffer)
{
	const uint16_t bytes = Sound_Decode(sample);
    audio_pos += bytes;
	memcpy(buffer, sample->buffer, bytes);
	return bytes;
}

uint16_t CDROM_Interface_Image::AudioFile::getEndian()
{
	return sample ? sample->actual.format : AUDIO_S16SYS;
}

uint32_t CDROM_Interface_Image::AudioFile::getRate()
{
	uint32_t rate(0);
	if (sample) {
		rate = sample->actual.rate;
	}
	return rate;
}

uint8_t CDROM_Interface_Image::AudioFile::getChannels()
{
	uint8_t channels(0);
	if (sample) {
		channels = sample->actual.channels;
	}
	return channels;
}

int64_t CDROM_Interface_Image::AudioFile::getLength()
{
	int64_t length(-1);

	// GetDuration returns milliseconds ... but getLength needs Red Book bytes.
	const int duration_ms = Sound_GetDuration(sample);
	if (duration_ms > 0) {
		// ... so convert ms to "Red Book bytes" by multiplying with 176.4f,
		// which is 44,100 samples/second * 2-channels * 2 bytes/sample
		// / 1000 milliseconds/second
		length = (int64_t)round(duration_ms * 176.4f);
	}
    #ifdef DEBUG
    LOG_MSG("%s CDROM: AudioFile::getLength is %ld bytes", get_time(), length);
    #endif

	return length;
}

CDROM_Interface_Image::CHDFile::CHDFile(const char* filename, bool& error)
    :TrackFile(RAW_SECTOR_SIZE) // CDAudioCallBack needs 2352
{
    error = chd_open(filename, CHD_OPEN_READ, NULL, &this->chd) != CHDERR_NONE;
    if (!error) {
        this->header           = chd_get_header(this->chd);
        this->hunk_buffer      = new uint8_t[this->header->hunkbytes];
        this->hunk_buffer_next = new uint8_t[this->header->hunkbytes];
    }
}

CDROM_Interface_Image::CHDFile::~CHDFile()
{
    // Guard: only cleanup if needed
    if (this->chd) {
        chd_close(this->chd);
        this->chd = nullptr;
    }

    if (this->hunk_buffer) {
        delete[] this->hunk_buffer;
        this->hunk_buffer = nullptr;
    }

#if !defined(HX_DOS) && !(defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR))
    if (this->hunk_thread) {
        this->hunk_thread->join();
        delete hunk_thread;
        this->hunk_thread = nullptr;
    }
#endif
}

#if !defined(HX_DOS) && !(defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR))
void hunk_thread_func(chd_file* chd, int hunk_index, uint8_t* buffer, bool* error)
{
    // loads one hunk into buffer
    *error = chd_read(chd, hunk_index, buffer) != CHDERR_NONE;
}
#endif

bool CDROM_Interface_Image::CHDFile::read(uint8_t* buffer,int64_t offset, int count)
{
    // we can not read more than a single sector currently
    if (count > RAW_SECTOR_SIZE) {
        return false;
    }

    uint64_t needed_hunk = (uint64_t)offset / (uint64_t)this->header->hunkbytes;

    // EOF
    if (needed_hunk > this->header->totalhunks) {
        return false;
    }

    // read new hunk if needed
    if ((int)needed_hunk != this->hunk_buffer_index) {
#if defined(HX_DOS) || defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR)
        if (chd_read(this->chd, needed_hunk, this->hunk_buffer) != CHDERR_NONE)
            return false;
#else
        // make sure our thread is done
        if (this->hunk_thread) this->hunk_thread->join();

        // can we use our prefetched hunk
        if (((int)needed_hunk == (this->hunk_buffer_index + 1)) && (!this->hunk_thread_error)) {
            // swap pointers and we're good :)
            std::swap(this->hunk_buffer, this->hunk_buffer_next);

        } else {
            // read new hunk
            bool error = true;
            hunk_thread_func(this->chd, (int)needed_hunk, this->hunk_buffer, &error);
            if (error) {
                return false;
            }
        }
#endif

        this->hunk_buffer_index = (int)needed_hunk;

#if !defined(HX_DOS) && !(defined(__MINGW32__) && !defined(__MINGW64_VERSION_MAJOR))
        // prefetch: let our thread decode the next hunk
        if (hunk_thread) delete this->hunk_thread;
        this->hunk_thread = new std::thread(
            [this, needed_hunk]() {
                hunk_thread_func(this->chd, (int)(needed_hunk + 1), this->hunk_buffer_next, &this->hunk_thread_error);
            }
        );
#endif
    }

    // copy data
    uint8_t* source = this->hunk_buffer + ((uint64_t)offset - (uint64_t)needed_hunk * this->header->hunkbytes);
    memcpy(buffer, source, min(count, RAW_SECTOR_SIZE));

    return true;
}

int64_t CDROM_Interface_Image::CHDFile::getLength()
{
    return this->header->logicalbytes;
}

uint16_t CDROM_Interface_Image::CHDFile::getEndian()
{
    // CHD: no idea about this, changing this did not fix the cd audio noise
    // Image files are read into native-endian byte-order
#if defined(WORDS_BIGENDIAN)
    return AUDIO_S16MSB;
#else
    return AUDIO_S16LSB;
#endif
}

bool CDROM_Interface_Image::CHDFile::seek(int64_t offset)
{
    // only checks if seek range is valid ? only used for audio ?
    // only used by PlayAudioSector ?
    if ((uint32_t)((uint64_t)offset / this->header->hunkbytes) < this->header->hunkcount) {
        return true;
    } else {
        return false;
    }
}

static void Endian_A16_Swap(void* src, uint32_t nelements)
{
    uint32_t i;
    uint8_t* nsrc = (uint8_t*)src;

    for (i = 0; i < nelements; i++)
    {
        uint8_t tmp = nsrc[i * 2];

        nsrc[i * 2] = nsrc[i * 2 + 1];
        nsrc[i * 2 + 1] = tmp;
    }
}

uint16_t CDROM_Interface_Image::CHDFile::decode(uint8_t* buffer)
{
    // reads one sector of CD audio ?

    assert(this->audio_pos % 2448 == 0);

    if (this->read(buffer, this->audio_pos, RAW_SECTOR_SIZE)) {
        // chd uses 2448
        this->audio_pos += 2448;

        // no idea if other platforms need this but on windows this is needed or there is only noise
        Endian_A16_Swap(buffer, 588 * 2);

        // we only read the raw audio nothing else
        return RAW_SECTOR_SIZE;
    }
    return 0;
}

// initialize static members
int CDROM_Interface_Image::refCount = 0;
CDROM_Interface_Image::imagePlayer CDROM_Interface_Image::player;

CDROM_Interface_Image::CDROM_Interface_Image(uint8_t subUnit)
{
	class_id = ID_IMAGE;
	this->subUnit = subUnit;
	if (refCount == 0) {
		if (player.channel == NULL) {
			// channel is kept dormant except during cdrom playback periods
			player.channel = MIXER_AddChannel(&CDAudioCallBack, 0, "CDAUDIO");
			player.channel->Enable(false);
			// LOG_MSG("CDROM: Initialized with %d-byte circular buffer", AUDIO_DECODE_BUFFER_SIZE);
		}
	}
	refCount++;
}

CDROM_Interface_Image::~CDROM_Interface_Image()
{
	refCount--;
	if (player.cd == this) { // it is the one that plays: its tracks are about to go
		StopAudio();
		player.cd = NULL;
	}
	ClearTracks();
	// Stop playback before wiping out the CD Player
	if (refCount == 0) {
		StopAudio();
		MIXER_DelChannel(player.channel);
		player.channel = NULL;
		// LOG_MSG("CDROM: Audio channel freed");
	}
}

// Files past the end of an incomplete image are read as if they were shorter: say so in the log. The padding at the end of
// the file system, up to 150 sectors, is not in many complete images (Windows 98).
void CDROM_Interface_Image::LogIfPartMissing(const char *path)
{
	const uint32_t base = GetFileSystemBase();
	const int track = GetTrack(base) - 1;
	uint8_t pvd[COOKED_SECTOR_SIZE];
	if (track < 0 || tracks[track].attr != 0x40 || !ReadSector(pvd, false, base + 16) || memcmp(pvd, "\1CD001", 6) != 0) return;
	const uint32_t size = pvd[80] | (uint32_t)pvd[81] << 8 | (uint32_t)pvd[82] << 16 | (uint32_t)pvd[83] << 24;
	const uint32_t end = tracks[track].start + tracks[track].length;
	// in a later session the size can count from the start of the disc or of the session: take the smaller result
	if ((uint64_t)size > (uint64_t)end + 150u)
		LOG_MSG("CDROM: %s: the data track ends at sector %u, but its file system at %u: is a part of the image missing?", path, end, size);
}

extern bool qmount;
bool CDROM_Interface_Image::SetDevice(const char* path, int forceCD)
{
	(void)forceCD;//UNUSED
	bool refused = false; // no other way to read it is better
	const bool result = LoadCueSheet(path) || LoadCloneCDSheet(path) || LoadMdsFile(path, refused) ||
		(!refused && (LoadIsoFile(path) || LoadChdFile(path)));
	if (!result && !qmount) {
		// print error message on dosbox-x console
		char buf[MAX_LINE_LENGTH];
		snprintf(buf, MAX_LINE_LENGTH, "Could not load image file: %s\r\n", path);
		uint16_t size = (uint16_t)strlen(buf);
		DOS_WriteFile(STDOUT, (uint8_t*)buf, &size);
	}
	if (result) LogIfPartMissing(path);

    int datatracks=0, audiotracks=0;
    for(const auto& track : tracks) {
        if(track.attr == 0x40) {
            datatracks++;
        }
        else if(track.attr == 0) {
            audiotracks++;
        }
    }
    LOG_MSG("CDROM: Image loaded No. of data tracks=%d, audio tracks=%d",
        datatracks, audiotracks-1
        );
    return result;
}

bool CDROM_Interface_Image::GetUPC(unsigned char& attr, char* upc)
{
	attr = 0;
	strcpy(upc, this->mcn.c_str());
	return true;
}

bool CDROM_Interface_Image::GetAudioTracks(int& stTrack, int& end, TMSF& leadOut)
{
	stTrack = 1;
	end = (int)(tracks.size() - 1);
	FRAMES_TO_MSF(tracks[tracks.size() - 1].start + 150, &leadOut.min, &leadOut.sec, &leadOut.fr);

	#ifdef DEBUG
	LOG_MSG("%s CDROM: GetAudioTracks, stTrack=%d, end=%d, leadOut.min=%d, leadOut.sec=%d, leadOut.fr=%d",
      get_time(),
      stTrack,
      end,
	  leadOut.min,
	  leadOut.sec,
	  leadOut.fr);
	#endif

	return true;
}

bool CDROM_Interface_Image::GetAudioTrackInfo(int track, TMSF& start, unsigned char& attr)
{
	if (track < 1 || track > (int)tracks.size()) return false;
	FRAMES_TO_MSF(tracks[track - 1].start + 150, &start.min, &start.sec, &start.fr);
	attr = tracks[track - 1].attr;

	#ifdef DEBUG
	LOG_MSG("%s CDROM: GetAudioTrackInfo track=%d MSF %02d:%02d:%02d, attr=%u",
	  get_time(),
	  track,
	  start.min,
	  start.sec,
	  start.fr,
	  attr
	);
	#endif

	return true;
}

bool CDROM_Interface_Image::GetAudioSub(unsigned char& attr, unsigned char& track, unsigned char& index, TMSF& relPos, TMSF& absPos)
{
	int cur_track = GetTrack(player.currFrame);
	if (cur_track < 1) return false;
	track = (unsigned char)cur_track;
	attr = tracks[track - 1].attr;
	index = 1;
	FRAMES_TO_MSF(player.currFrame + 150, &absPos.min, &absPos.sec, &absPos.fr);
	FRAMES_TO_MSF(player.currFrame - tracks[track - 1].start, &relPos.min, &relPos.sec, &relPos.fr);
	if(IS_PC98_ARCH && player.playbackRemaining == 0 && RunningProgram == "ITP") {
		// POLICENAUTS
		// It freeze at the end of the Konami logo or opening.
		// It seems that the end of CD-DA output is checked by the time and frame of the current track,
		// but the time and frame values of the current track do not seem to be correct.
		// For now, this is handled by returning an error when the CD-DA output is finished.
		return false;
	}

	#ifdef DEBUG
	LOG_MSG("%s CDROM: GetAudioSub attr=%u, track=%u, index=%u", get_time(), attr, track, index);

	LOG_MSG("%s CDROM: GetAudioSub absolute offset (%d), MSF=%d:%d:%d",
      get_time(),
	  player.currFrame + 150,
	  absPos.min,
	  absPos.sec,
	  absPos.fr);
	LOG_MSG("%s CDROM: GetAudioSub relative offset (%d), MSF=%d:%d:%d",
      get_time(),
	  player.currFrame - tracks[track - 1].start,
	  relPos.min,
	  relPos.sec,
	  relPos.fr);
	#endif

	return true;
}

bool CDROM_Interface_Image::GetAudioStatus(bool& playing, bool& pause)
{
	playing = player.isPlaying;
	pause = player.isPaused;

	#ifdef DEBUG
	LOG_MSG("%s CDROM: GetAudioStatus playing=%d, paused=%d", get_time(), playing, pause);
	#endif

	return true;
}

bool CDROM_Interface_Image::GetMediaTrayStatus(bool& mediaPresent, bool& mediaChanged, bool& trayOpen)
{
	mediaPresent = true;
	mediaChanged = false;
	trayOpen = false;

	#ifdef DEBUG
	LOG_MSG("%s CDROM: GetMediaTrayStatus present=%d, changed=%d, open=%d", get_time(), mediaPresent, mediaChanged, trayOpen);
	#endif

	return true;
}

bool CDROM_Interface_Image::PlayAudioSector(unsigned long start, unsigned long len)
{
	bool is_playable(false);
	int track = GetTrack(start) - 1;
    int end = (int)(tracks.size() - 1);

    // The CDROM Red Book standard allows up to 99 tracks, which includes the data track
	if ( track < 0 || track > 99 )
		LOG_MSG("CDROM: Tried to load track #%d, which is invalid", track);

	// Attempting to play zero sectors is a no-op
	else if (len == 0)
		LOG_MSG("CDROM: Tried to play zero sectors, skipping");

	// The maximum storage achieved on a CDROM was ~900MB or just under 100 minutes
	// with overburning, so use this threshold to sanity-check the start sector.
	else if (start > 450000)
		LOG_MSG("CDROM: Tried to read sector %lu, which is beyond the 100-minute maximum of a CDROM", start);

	// We can't play audio from a data track (as it would result in garbage/static)
	else if(track >= 0 && tracks[track].attr == 0x40)
		LOG_MSG("CDROM: Tried to play the data track. Not doing this track, attr = [%d, %d, %d]", (int)start, (int)track, (int)tracks[track].attr);

    else if(track > end)
        LOG_MSG("CDROM: Tried to load track #  % d, which does not exist in cue sheet", track);

    else if (tracks[track].file == NULL)
        LOG_MSG("CDROM: Tried to load track #  % d, but corresponding audio file not found", track);

	// Checks passed, setup the audio stream
	else {
        TrackFile* trackFile = tracks[track].file;
        uint32_t offset;
		// Convert the playback start sector to a time offset (milliseconds) relative to the track
        offset = tracks[track].skip +
            ((start > tracks[track].start) ? (start - tracks[track].start) * tracks[track].sectorSize : 0);
            // Hack: sometimes start < tracks[track].start makes offset a negative value, which can result inadequate offset values
        if(tracks[track].length - start + tracks[track].start < 50) {
            track++;
            offset = (uint32_t)tracks[track].skip;
            LOG_MSG("CDROM: Fall in to track # %d since offset close to next track", track);
            // Hack: sometimes games points to the sector close to the end of previous track
            //       rather than the start of target track, so go to the target track in such case.
        }
    
        is_playable = trackFile->seek(offset);
		// only initialize the player elements if our track is playable
		if (is_playable) {
            trackFile->setAudioPosition(offset);
            trackFile->audio_skip = (uint32_t)(tracks[track].sectorSize - tracks[track].Stored());
			const uint8_t channels = trackFile->getChannels();
			const uint32_t rate = trackFile->getRate();

			player.cd = this;
			player.trackFile = trackFile;
            player.currentTrackIdx = track;
			player.startFrame = start;
			player.currFrame = start;
			player.numFrames = len;
			player.bufferPos = 0;
			player.bufferConsumed = 0;
			player.isPlaying = true;
			player.isPaused = false;

			if ( (!IS_BIGENDIAN && trackFile->getEndian() == AUDIO_S16SYS) ||
			     ( IS_BIGENDIAN && trackFile->getEndian() != AUDIO_S16SYS) )
				player.addSamples = channels ==  2  ? &MixerChannel::AddSamples_s16 \
				                                    : &MixerChannel::AddSamples_m16;
			else
				player.addSamples = channels ==  2  ? &MixerChannel::AddSamples_s16_nonnative \
				                                    : &MixerChannel::AddSamples_m16_nonnative;

			const float bytesPerMs = (float)(rate * channels * 2 / 1000.0);
			player.playbackTotal = lround(len * (double)RAW_SECTOR_SIZE * bytesPerMs / 176.4);
			player.playbackRemaining = player.playbackTotal;

            LOG_MSG("CDROM: Playing track # %d %.1f min.-mark", tracks[track].number, offset * (1 / 10584000.0));

			#ifdef DEBUG
            LOG_MSG(
			   "CDROM: Playing track %d at %.1f KHz %d-channel at start sector %lu (%.1f minute-mark), seek %u (skip=%d,dstart=%d,secsize=%d), for %lu sectors (%.1f seconds)",
			   track,
			   rate/1000.0,
			   channels,
			   start,
			   offset * (1/10584000.0),
			   offset,
			   tracks[track].skip,
			   tracks[track].start,
			   tracks[track].sectorSize,
			   len,
			   player.playbackRemaining / (1000 * bytesPerMs)
			);
			#endif

			// start the channel!
			player.channel->SetFreq(rate);
			player.channel->Enable(true);
		}
	}
	if (!is_playable) StopAudio();
	return is_playable;
}

bool CDROM_Interface_Image::PauseAudio(bool resume)
{
	player.isPaused = !resume;
	if (player.channel)
		player.channel->Enable(resume);
	return true;
}

bool CDROM_Interface_Image::StopAudio(void)
{
	player.isPlaying = false;
	player.isPaused = false;
	if (player.channel)
		player.channel->Enable(false);
	return true;
}

void CDROM_Interface_Image::ChannelControl(TCtrl ctrl)
{
	// Guard: Bail if our mixer channel hasn't been allocated
	if (!player.channel)
		return;

	player.ctrlUsed = (ctrl.out[0]!=0 || ctrl.out[1]!=1 || ctrl.vol[0]<0xfe || ctrl.vol[1]<0xfe);
	player.ctrlData = ctrl;
	// The volume (0 to 255, full at 255) is applied to each sample as it is consumed, with the
	// channel routing; scaling the mixer channel by it too would amplify full volume fourfold.
}

bool CDROM_Interface_Image::ReadSectors(PhysPt buffer, bool raw, unsigned long sector, unsigned long num)
{
	int sectorSize = raw ? RAW_SECTOR_SIZE : COOKED_SECTOR_SIZE;
	Bitu buflen = num * sectorSize;
	uint8_t* buf = new uint8_t[buflen];

	bool success = true; //Gobliiins reads 0 sectors
	for(unsigned long i = 0; i < num; i++) {
		success = ReadSector(&buf[i * sectorSize], raw, sector + i);
		if (!success) {
			buflen = i * sectorSize; // those before it
			break;
		}
	}

	MEM_BlockWrite(buffer, buf, buflen);
	delete[] buf;
	return success;
}

bool CDROM_Interface_Image::ReadSectorsHost(void *buffer, bool raw, unsigned long sector, unsigned long num)
{
	Bitu sectorSize = raw ? RAW_SECTOR_SIZE : COOKED_SECTOR_SIZE;
	uint8_t* buf = (uint8_t*)buffer;
	bool success = true; //Gobliiins reads 0 sectors
	for(unsigned long i = 0; i < num; i++) {
		success = ReadSector(&buf[i * sectorSize], raw, sector + i);
		if (!success) break;
		if (raw && buf[i * sectorSize + 2068] && sector < tracks[0].length && !tracks[0].mode2) {
			// ECMA-130: The Intermediate field shall consist of 8 (00)-bytes recorded in positions 2068 to 2075
			// We report a non-zero value as a sector read error. This is to satisfy copy protection checks which expect certain sectors to be bad.
			// Some raw CD image formats represent bad sectors on the original media by filling up the entire sector beyond the header with a dummy byte like 0x55.
			return false;
		}
	}

	return success;
}

bool CDROM_Interface_Image::LoadUnloadMedia(bool unload)
{
	(void)unload; // unused by part of the API
	return true;
}

int CDROM_Interface_Image::GetTrack(unsigned long sector)
{
/*  vector<Track>::iterator i = tracks.begin();
	vector<Track>::iterator end = tracks.end() - 1;

	while(i != end) {
		Track &curr = *i;
		Track &next = *(i + 1);
		if (curr.start <= sector && sector < next.start) return curr.number;
        i++;
	}
*/
    int end = tracks.size() - 1;
    int i = 0;
    while(i < end) {
        uint32_t next = tracks[i + 1].pregap ? tracks[i+1].pregap : tracks[i+1].start;
        // Multisession: the last track of a session ends at the session's lead-out; the lead-out
        // and the next session's lead-in in between are not readable.
        if (tracks[i + 1].session != tracks[i].session && i + 1 < end) next = SessionEnd(tracks[i].session);
        if((tracks[i].pregap ? tracks[i].pregap : tracks[i].start) <= sector && sector < next) {
            //LOG_MSG("CDROM: GetTrack sector=%d start %d next %d number %d", sector, tracks[i].pregap, tracks[i+1].pregap, tracks[i].number);
            return tracks[i].number;
        }
        i++;
    }
    return -1;
}

/* where the 2048 bytes of user data are in what an image stores of a data sector */
static int UserDataOffset(int stored, bool mode2)
{
	if (stored == 2352) return mode2 ? 24 : 16; /* sync, header, sub-header of mode 2 */
	if (stored == 2336) return 8; /* mode 2 without sync and header */
	return 0;
}

bool CDROM_Interface_Image::ReadSector(uint8_t *buffer, bool raw, unsigned long sector)
{
	const int track = GetTrack(sector)-1;
    // LOG_MSG("CDROM: Readsector sector=%d, track=%d", sector, track);
    if (track < 0) return false;
    int64_t seek = (int64_t)tracks[track].skip + ((int64_t)sector - (int64_t)tracks[track].start) * tracks[track].sectorSize;
	int length = (raw ? RAW_SECTOR_SIZE : COOKED_SECTOR_SIZE);
	const int stored = tracks[track].Stored();
	if (sector < tracks[track].start && sector < tracks[track].pregap + tracks[track].generated) { // silence, or an empty data sector
		if (raw && (tracks[track].attr & 0x40)) return false;
		memset(buffer, 0, (size_t)length);
		return true;
	}
	if (raw && stored == 2336 && tracks[track].mode2) { // only sync and header are missing
		CDROM_SectorHeader(buffer, sector, 2);
		return tracks[track].file->read(buffer + 16, seek, stored);
	}
	if (raw && stored != RAW_SECTOR_SIZE) return false;
	if (!raw) seek += UserDataOffset(stored, tracks[track].mode2);

	// LOG_MSG("CDROM: ReadSector track=%d, desired raw=%s, sector=%ld, length=%d", track, raw ? "true":"false", sector, length);
	if (!tracks[track].file->read(buffer, seek, length)) return false;
	if (tracks[track].swapped) Endian_A16_Swap(buffer, (uint32_t)length / 2u);
	return true;
}

/* EDC of a CD-ROM data sector (ECMA-130 Annex A: CRC-32, x^32+x^31+x^16+x^15+x^4+x^3+x+1, LSB first) */
static uint32_t cdimage_edc(const uint8_t *src,size_t size) {
	static uint32_t lut[256];
	static bool lut_init = false;
	if (!lut_init) {
		for (uint32_t i = 0; i < 256; i++) {
			uint32_t e = i;
			for (unsigned int k = 0; k < 8; k++) e = (e >> 1u) ^ ((e & 1u) ? 0xD8018001u : 0u);
			lut[i] = e;
		}
		lut_init = true;
	}
	uint32_t edc = 0;
	while (size--) edc = (edc >> 8u) ^ lut[(edc ^ (*src++)) & 0xFFu];
	return edc;
}

/* A Mode 1 or Mode 2 Form 1 sector of an image that stores whole sectors (2352 or 2448 bytes)
 * whose EDC does not match: a real drive cannot correct it and fails the read (SafeDisc and
 * other copy protections record such sectors on purpose). Images with only the user data
 * (ISO, 2048-byte tracks) cannot tell. */
bool CDROM_Interface_Image::SectorHasBadEDC(unsigned long sector)
{
	const int track = GetTrack(sector)-1;
	if (track < 0) return false;
	if (tracks[track].Stored() != RAW_SECTOR_SIZE) return false;
	if (!(tracks[track].attr & 0x40)) return false; /* audio */

	uint8_t raw[RAW_SECTOR_SIZE];
	if (!ReadSector(raw,true,sector)) return false;
	if (raw[15] == 1) {
		const uint32_t stored = (uint32_t)raw[0x810] | ((uint32_t)raw[0x811] << 8u) | ((uint32_t)raw[0x812] << 16u) | ((uint32_t)raw[0x813] << 24u);
		return cdimage_edc(raw,0x810) != stored;
	}
	if (raw[15] == 2 && memcmp(raw + 16,raw + 20,4) == 0 && !(raw[18] & 0x20)) { /* Mode 2 Form 1 */
		const uint32_t stored = (uint32_t)raw[0x818] | ((uint32_t)raw[0x819] << 8u) | ((uint32_t)raw[0x81A] << 16u) | ((uint32_t)raw[0x81B] << 24u);
		return cdimage_edc(raw + 16,0x808) != stored;
	}
	return false;
}

int CDROM_Interface_Image::GetSectorMode(unsigned long sector)
{
	const int track = GetTrack(sector)-1;
	if (track < 0) return -1;
	if (!(tracks[track].attr & 0x40)) return 0;
	return tracks[track].mode2 ? 2 : 1;
}

bool CDROM_Interface_Image::PlayNextAudioTrack(void)
{
    const int totalTracks = (int)tracks.size() - 1; 
    for(int i = player.currentTrackIdx + 1; i < totalTracks; i++) {
        if(tracks[i].attr != 0x40 && tracks[i].file != nullptr) {
            return player.cd->PlayAudioSector(tracks[i].start, tracks[i].length);
        }
    }

    // No more playable tracks, so stop playback
    player.cd->StopAudio();
    return false;
}

void CDROM_Interface_Image::CDAudioCallBack(Bitu len)
{
	// Our member object "playbackRemaining" holds the
	// exact number of stream-bytes we need to play before meeting the
	// DOS program's desired playback duration in sectors. We simply
	// decrement this counter each callback until we're done.
	if (len == 0 || !player.isPlaying || player.isPaused) return;


	// determine bytes per request (16-bit samples)
	const uint8_t channels = player.trackFile->getChannels();
	const uint8_t bytes_per_request = channels * 2;
	uint16_t total_requested = (uint16_t)(len * bytes_per_request);

	while (total_requested > 0) {
		uint16_t requested = total_requested;

		// Every now and then the callback wants a big number of bytes,
		// which can exceed our circular buffer. In these cases we need
		// read through as many iteration of our circular buffer as needed.
		if (total_requested > AUDIO_DECODE_BUFFER_SIZE) {
			requested = AUDIO_DECODE_BUFFER_SIZE;
			total_requested -= AUDIO_DECODE_BUFFER_SIZE;
		}
		else {
			total_requested = 0;
		}

		// Three scenarios in order of probability:
		//
		// 1. Consume: If our decoded circular buffer is sufficiently filled to
		//	     satisfy the requested size, then feed the callback with
		//	     the requested number of bytes.
		//
		// 2. Wrap: If we've decoded and consumed to edge of our buffer, then
		//	     we need to wrap any remaining decoded-but-not-consumed
		//	     samples back around to the front of the buffer.
		//
		// 3. Fill: When out circular buffer is too depleted to satisfy the
		//	     requested size, then perform chunked-decode reads from
		//	     the audio-codec to either fill our buffer or satisfy our
		//	     remaining playback - whichever is smaller.
		//
		while (true) {

			// 1. Consume
			// ==========
			if (player.bufferPos - player.bufferConsumed >= requested) {
				if (player.ctrlUsed && channels <= 2) {
					int16_t* samples = (int16_t*)&player.buffer[player.bufferConsumed];
					const Bitu frames = requested / bytes_per_request;
					for (Bitu pos = 0; pos < frames; pos++) {
						// read the frame first: a swapped routing would read a channel already overwritten
						int16_t sample[2];
						for (uint8_t i=0; i < channels; i++) {
							const uint8_t source = (channels == 2) ? player.ctrlData.out[i] : 0;
							#if defined(WORDS_BIGENDIAN)
							sample[i] = (int16_t)host_readw((HostPt) & samples[pos * channels + source]);
							#else
							sample[i] = samples[pos * channels + source];
							#endif
						}
						for (uint8_t i=0; i < channels; i++) {
							samples[pos * channels + i] = (int16_t)(sample[i] * player.ctrlData.vol[i] / 255.0);
						}
					}
				}
				// uses either the stereo or mono and native or nonnative AddSamples call assigned during construction
				(player.channel->*player.addSamples)(requested / bytes_per_request, (int16_t*)(player.buffer + player.bufferConsumed) );
				/* a CS4231 (GUS MAX, WSS) with CD audio on an AUX input can record it */
				CS4231_FeedAuxSource(1/*CS4231_AUX_CD*/, (const int16_t*)(player.buffer + player.bufferConsumed), requested / bytes_per_request,
					channels, player.addSamples == &MixerChannel::AddSamples_s16_nonnative || player.addSamples == &MixerChannel::AddSamples_m16_nonnative,
					(Bitu)player.trackFile->getRate());
				player.bufferConsumed += requested;

				player.playbackRemaining -= requested;
				if (player.playbackRemaining < 0)
					player.playbackRemaining = 0;

				// Games can query the current Red Book MSF frame-position, so we keep that up-to-date here.
				// We scale the final number of frames by the percent complete, which
				// avoids having to keep track of the equivalent number of Red Book frames
				// read (which would involve converting the compressed streams data-rate into
				// CDROM Red Book rate, which is more work than simply scaling).
				//
				const float playbackPercentSoFar = static_cast<float>(player.playbackTotal - player.playbackRemaining) / player.playbackTotal;
				player.currFrame = (uint32_t)(player.startFrame + ceil(player.numFrames * playbackPercentSoFar));
				break;
				// printProgress( (player.bufferPos - player.bufferConsumed)/(float)AUDIO_DECODE_BUFFER_SIZE, "consume");
			}

			// 2. Wrap
			// =======
			else {
				memcpy(player.buffer,
					   player.buffer + player.bufferConsumed,
					   player.bufferPos - player.bufferConsumed);
				player.bufferPos -= player.bufferConsumed;
				player.bufferConsumed = 0;
				// printProgress( (player.bufferPos - player.bufferConsumed)/(float)AUDIO_DECODE_BUFFER_SIZE, "wrap");
			}

			// 3. Fill
			// =======
			const uint16_t chunkSize = player.trackFile->chunkSize;
			while(AUDIO_DECODE_BUFFER_SIZE - player.bufferPos >= chunkSize &&
			      (player.bufferPos - player.bufferConsumed < player.playbackRemaining ||
				   player.bufferPos - player.bufferConsumed < requested) ) {

				const uint16_t decoded = player.trackFile->decode(player.buffer + player.bufferPos);
				player.bufferPos += decoded;

				// if we decoded less than expected, which could be due to EOF or if the CUE file specified
				// an exact "INDEX 01 MIN:SEC:FRAMES" value but the compressed track is ever-so-slightly less than
				// that specified, then simply pad with zeros.
				const int16_t underDecode = chunkSize - decoded;
				if (underDecode > 0) {

                    #ifdef DEBUG
					LOG_MSG("%s CDROM: Underdecoded by %d. Feeding mixer with zeros.", get_time(), underDecode);
                    #endif

					memset(player.buffer + player.bufferPos, 0, underDecode);
					player.bufferPos += underDecode;

                    const uint32_t rate = player.trackFile->getRate();
                    const uint8_t channels = player.trackFile->getChannels();
                    const int32_t bytesPerSec = rate * channels * 2;

#if 0 // Dosbox-staging requires this for Alone in the Dark 2, but since it did work without it on DOSBox-X, we will disable this for now 
                    const int32_t twoSecBytes = bytesPerSec * 2;

                    if(player.playbackRemaining < twoSecBytes) {
#else
                    if(player.playbackRemaining < bytesPerSec * 0.001) { // Stop playback if less than 1 ms remaining
#endif
                        player.cd->StopAudio();
                    }
                    else 
                        player.cd->PlayNextAudioTrack();
                    
                    return;
				}
				// printProgress( (player.bufferPos - player.bufferConsumed)/(float)AUDIO_DECODE_BUFFER_SIZE, "fill");
			} // end of fill-while
		} // end of decode and fill loop
	} // end while total_requested

	if (player.playbackRemaining <= 0) {
		player.cd->StopAudio();
		// printProgress( (player.bufferPos - player.bufferConsumed)/(float)AUDIO_DECODE_BUFFER_SIZE, "stop");
	}
}

bool CDROM_Interface_Image::LoadIsoFile(const char* filename)
{
	tracks.clear();
	// data track
	Track track = {0, 0, 0, 0, 0, 0, 0, false, NULL};
	track.number = 1;
	track.attr = 0x40;//data

	const std::vector<std::vector<std::string>> sets = FindMdfParts(filename);
	for (const std::vector<std::string> &names : sets) {
		track.file = OpenImage(names);
		if (track.file != NULL && DetectSectorType(track)) {
			if (names.size() > 1) LOG_MSG("CDROM: %s: %u files", filename, (unsigned int)names.size());
			break;
		}
		delete track.file;
		track.file = NULL;
	}
	if (track.file == NULL) return false;

    int64_t len=track.file->getLength();
	track.length = (int)(len / track.sectorSize);
	// LOG_MSG("LoadIsoFile: %s, track 1, 0x40, sectorSize=%d, mode2=%s", filename, track.sectorSize, track.mode2 ? "true":"false");

	tracks.push_back(track);

	// leadout track
	track.number = 2;
	track.attr = 0;
	track.start = track.length;
	track.length = 0;
	track.file = NULL;
	tracks.push_back(track);
	return true;
}

// try to detect iso type
bool CDROM_Interface_Image::DetectSectorType(Track &track) const
{
	if (CanReadPVD(track.file, COOKED_SECTOR_SIZE, false)) {
		track.sectorSize = COOKED_SECTOR_SIZE;
		track.mode2 = false;
	} else if (CanReadPVD(track.file, RAW_SECTOR_SIZE, false)) {
		track.sectorSize = RAW_SECTOR_SIZE;
		track.mode2 = false;
	} else if (CanReadPVD(track.file, 2336, true)) {
		track.sectorSize = 2336;
		track.mode2 = true;
	} else if (CanReadPVD(track.file, RAW_SECTOR_SIZE, true)) {
		track.sectorSize = RAW_SECTOR_SIZE;
		track.mode2 = true;
	} else if (CanReadPVD(track.file, 2448, false)) {
		track.sectorSize = 2448;
		track.mode2 = false;
	} else {
		return false;
	}
	return true;
}

bool CDROM_Interface_Image::CanReadPVD(TrackFile *file, int sectorSize, bool mode2) const
{
	uint8_t pvd[COOKED_SECTOR_SIZE];
	const int offset = UserDataOffset(sectorSize == 2448 ? RAW_SECTOR_SIZE : sectorSize, mode2);
	int seek = 16 * sectorSize + offset;	// first vd is located at sector 16
	file->read(pvd, seek, COOKED_SECTOR_SIZE);
	// pvd[0] = descriptor type, pvd[1..5] = standard identifier, pvd[6] = iso version (+8 for High Sierra)
	if ((pvd[0] == 1 && !strncmp((char*)(&pvd[1]), "CD001", 5) && pvd[6] == 1) ||
		(pvd[8] == 1 && !strncmp((char*)(&pvd[9]), "CDROM", 5) && pvd[14] == 1))
			return true; // At least ISO 9660 compliant

#if !defined(OSFREE)
	// Hm, maybe the ISO image is pure UDF
	seek = 256 * sectorSize + offset;	// anchor volume descriptor pointer at sector 256
	file->read(pvd, seek, COOKED_SECTOR_SIZE);
	{
		UDFTagId aid;

		if (aid.get(COOKED_SECTOR_SIZE,pvd)) {
			if (aid.TagIdentifier == 2/*Anchor volume descriptor*/ || aid.TagLocation == 256)
				return true; // The ISO image is pure UDF
		}
	}
#endif

	return false;
}

#if defined(WIN32)
static string dirname(char * file) {
	char * sep = strrchr_dbcs(file, '\\');
	if (sep == nullptr)
		sep = strrchr(file, '/');
	if (sep == nullptr)
		return "";
	else {
		int len = (int)(sep - file);
		char tmp[MAX_FILENAME_LENGTH];
		safe_strncpy(tmp, file, len+1);
		return tmp;
	}
}
#endif

struct ImageCCDEntry {
	int		Point = -1;
	int		Session = -1;
	int		ADR = -1;
	int		Control = -1;
	int		TrackNo = -1;
	int		AMin = -1,ASec = -1,AFrame = -1;
	long		ALBA = -99999999/*can be -150*/,Zero = -1;
	int		PMin = -1,PSec = -1,PFrame = -1;
	long		PLBA = -99999999;
};

static void CloneCDEntryToTrack(CDROM_Interface_Image::Track &trk,ImageCCDEntry &ent) {
	trk.number = ent.Point;
	trk.session = 1; // (LoadCloneCDSheet places multisession tracks after loading)
	trk.sectorSize = RAW_SECTOR_SIZE;
	if (ent.Control & 0x04) trk.attr = 0x40;//data
	else trk.attr = 0x00;//audio
	trk.start = ent.PLBA;
}

bool CDROM_Interface_Image::LoadCloneCDSheet(const char *cuefile) {
	// If we're going to support CUE vs CCD vs anything else then this function must
	// reject any file who's file extension is not .CCD
	{
		const char *s = strrchr(cuefile,'.');
		if (!s) return false;
		if (strcasecmp(s,".ccd")) return false;
	}

	enum {
		NONE=0,
		CLONECD,
		DISC,
		ENTRY,
		TRACKSEC
	};
	std::map<int,long> trackIndex0;       // [TRACK n] INDEX 0= (pregap start, stored in the .img)
	std::map<int,long> sessionLeadOutLBA; // A2 of every session
	std::map<int,int> trackSession;       // Point -> Session
	std::map<int,int> trackMode;          // [TRACK n] MODE= (0 audio, 1 Mode 1, 2 Mode 2)

	/* locate corresponding IMG file */
	std::string imgfile;
	{
		const char *ext = strrchr(cuefile,'.');
		if (!ext) return false;
		imgfile = std::string(cuefile,(size_t)(ext-cuefile));
		imgfile += ".img";
//		LOG_MSG("CUE: %s",cuefile);
//		LOG_MSG("IMG: %s",imgfile.c_str());
	}

	Track track = {0, 0, 0, 0, 0, 0, 0, false, NULL};
	long leadOutLBA = -1;
	int currentTrackSec = -1;
	ImageCCDEntry entry;
	tracks.clear();
	sessionLeadOuts.clear();
	int mode=NONE;
	int shift = 0;
	int currPregap = 0;
	int totalPregap = 0;
	int prestart = -1;
	int Version=0;
	//int Sessions=0;
	int TocEntries=0;
	bool isCloneCD=false;
	int currentEntry = -1;
	std::string currentSection;
	char tmp[MAX_FILENAME_LENGTH];  // dirname can change its argument
	safe_strncpy(tmp, cuefile, MAX_FILENAME_LENGTH);
	string pathname(dirname(tmp));
	ifstream in;
	in.open(cuefile, ios::in);
	if (in.fail()) return false;

	bool error = true;
	track.file = new BinaryFile(imgfile.c_str(), error);
	if (!track.file) {
		LOG_MSG("Unable to load image file %s\n",imgfile.c_str());
		return false;
	}

	while(!in.eof()) {
		// get next line
		char buf[MAX_LINE_LENGTH],*s;
		in.getline(buf, MAX_LINE_LENGTH);
		if (in.fail() && !in.eof()) return false;  // probably a binary file
		s = buf;

		while (*s == ' ') s++;
		if (*s == 0) continue;

		if (*s == '[') {
			s++;
			char *base = s;
			while (*s != 0 && *s != ']') s++;
			currentSection = std::string(base,(size_t)(s-base));

			if (mode == ENTRY) {
//				LOG_MSG("Entry point %02x\n",entry.Point);
				if (entry.Point == 0xA2) { leadOutLBA = entry.PLBA; sessionLeadOutLBA[entry.Session > 0 ? entry.Session : 1] = entry.PLBA; }
				else if (entry.Point > 0 && entry.Point <= TocEntries) {
					CloneCDEntryToTrack(track,entry);
					trackSession[entry.Point] = entry.Session > 0 ? entry.Session : 1;
					AddTrack(track, shift, prestart, totalPregap, currPregap);
				}
				entry = ImageCCDEntry();
			}

			mode = NONE;
			if (currentSection == "CloneCD") {
				mode = CLONECD;
			}
			else if (currentSection == "Disc") {
				mode = DISC;
			}
			else if (strncmp(currentSection.c_str(),"Entry ",6) == 0) {
				const char *s = currentSection.c_str()+5;
				while (*s == ' ') s++;

				if (isdigit(*s)) {
					currentEntry = atoi(s);
					if (currentEntry >= 0 && currentEntry < TocEntries) {
						mode = ENTRY;
					}
				}
			}
			else if (strncmp(currentSection.c_str(),"TRACK ",6) == 0) {
				currentTrackSec = atoi(currentSection.c_str()+6);
				mode = TRACKSEC;
			}

//			LOG_MSG("[%s]",currentSection.c_str());

			continue;
		}
		else {
			std::string name,value;
			char *base_name = s;
			while (*s != 0 && *s != '=' && *s != '\r' && *s != '\n') s++;
			name = std::string(base_name,(size_t)(s-base_name));
			if (*s == '=') {
				s++;
				char *base_value = s;
				while (*s != 0 && *s != '\r' && *s != '\n') s++;
				value = std::string(base_value,(size_t)(s-base_value));
			}

			switch (mode) {
				case CLONECD:
					if (name == "Version") {
						Version = atoi(value.c_str());
						if (Version >= 3) {
							isCloneCD = true;
						}
					}
					break;
				case DISC:
					if (name == "TocEntries")
						TocEntries = strtol(value.c_str(),NULL,0);
					#if 0
					else if (name == "Sessions")
						Sessions = strtol(value.c_str(),NULL,0);
					#endif
					break;
				case ENTRY:
					if (name == "Session")
						entry.Session = strtol(value.c_str(),NULL,0);
					else if (name == "Point")
						entry.Point = strtol(value.c_str(),NULL,0);
					else if (name == "ADR")
						entry.ADR = strtol(value.c_str(),NULL,0);
					else if (name == "Control")
						entry.Control = strtol(value.c_str(),NULL,0);
					else if (name == "TrackNo")
						entry.TrackNo = strtol(value.c_str(),NULL,0);
					else if (name == "AMin")
						entry.AMin = strtol(value.c_str(),NULL,0);
					else if (name == "ASec")
						entry.ASec = strtol(value.c_str(),NULL,0);
					else if (name == "AFrame")
						entry.AFrame = strtol(value.c_str(),NULL,0);
					else if (name == "ALBA")
						entry.ALBA = strtol(value.c_str(),NULL,0);
					else if (name == "Zero")
						entry.Zero = strtol(value.c_str(),NULL,0);
					else if (name == "PMin")
						entry.PMin = strtol(value.c_str(),NULL,0);
					else if (name == "PSec")
						entry.PSec = strtol(value.c_str(),NULL,0);
					else if (name == "PFrame")
						entry.PFrame = strtol(value.c_str(),NULL,0);
					else if (name == "PLBA")
						entry.PLBA = strtol(value.c_str(),NULL,0);
					break;
				case TRACKSEC:
					if (name == "INDEX 0")
						trackIndex0[currentTrackSec] = strtol(value.c_str(),NULL,0);
					else if (name == "MODE")
						trackMode[currentTrackSec] = (int)strtol(value.c_str(),NULL,0);
					break;
			};

//			LOG_MSG("[%s] '%s'='%s' mode=%u curEnt=%d",currentSection.c_str(),name.c_str(),value.c_str(),(unsigned int)mode,currentEntry);
		}
	}

	if (mode == ENTRY) {
		if (entry.Point == 0xA2) { leadOutLBA = entry.PLBA; sessionLeadOutLBA[entry.Session > 0 ? entry.Session : 1] = entry.PLBA; }
		else if (entry.Point > 0 && entry.Point <= TocEntries) {
			CloneCDEntryToTrack(track,entry);
			trackSession[entry.Point] = entry.Session > 0 ? entry.Session : 1;
			AddTrack(track, shift, prestart, totalPregap, currPregap);
			entry = ImageCCDEntry();
		}
	}

	// lead out
	if (leadOutLBA >= 0) {
		track.number = 1+tracks.size();
		track.attr = 0;//sync with load iso
		track.start = leadOutLBA;
		track.length = 0;
		track.file = NULL;
		AddTrack(track, shift, -1, totalPregap, 0);
		// AddTrack (made for cue sheets) does not place the lead-out at A2: before this the TOC
		// reported the last track's start as the lead-out (the last track had no length).
		// The TOC's A2 is the lead-out.
		if (!tracks.empty()) {
			tracks.back().start = (uint32_t)leadOutLBA;
			tracks.back().pregap = 0;
		}
	}

	// Mode 2 (CD-ROM XA) data tracks: user data starts 24 bytes into the raw sector, not 16.
	for (auto &t : tracks)
		if (t.attr == 0x40 && trackMode.count(t.number) && trackMode[t.number] == 2) t.mode2 = true;

	// Multisession: the .img holds the sessions one after the other without the lead-out and
	// lead-in between them, so the file positions are not the LBAs. A track's data starts at its
	// [TRACK n] INDEX 0 when there is one (the pregap of a later session's first track is stored
	// then; without it, it is not), and a session's last track ends at that session's A2.
	if (sessionLeadOutLBA.size() > 1 && tracks.size() > 1) {
		const size_t n = tracks.size() - 1;
		for (size_t i = 0; i < n; i++)
			if (trackSession.count(tracks[i].number)) tracks[i].session = trackSession[tracks[i].number];
		uint64_t fileSector = 0;
		for (size_t i = 0; i < n; i++) {
			Track &t = tracks[i];
			const long stored = (std::min<long>)((long)t.start, trackIndex0.count(t.number) ? (std::max)(0L, trackIndex0[t.number]) : (long)t.start);
			long end;
			if (i + 1 < n && tracks[i + 1].session == t.session) {
				const Track &nx = tracks[i + 1];
				end = trackIndex0.count(nx.number) ? (std::min<long>)(trackIndex0[nx.number], (long)nx.start) : (long)nx.start;
			} else {
				if (!sessionLeadOutLBA.count(t.session)) return false;
				end = sessionLeadOutLBA[t.session];
				if (t.session < tracks[n - 1].session) sessionLeadOuts.push_back((uint32_t)end);
			}
			if (end < (long)t.start) return false;
			t.skip = (uint32_t)((fileSector + (uint64_t)(t.start - stored)) * (uint64_t)t.sectorSize);
			t.length = (uint32_t)(end - (long)t.start);
			t.pregap = (uint32_t)stored;
			fileSector += (uint64_t)(end - stored);
		}
		tracks[n].session = tracks[n - 1].session;
	}

//	LOG_MSG("Version=%d TocEntries=%d Sessions=%d\n",Version,TocEntries,Sessions);

#if 0//DEBUG
	LOG_MSG("Tracks:");
	for (size_t si=0;si < tracks.size();si++) {
		LOG_MSG("  Number:     %u",tracks[si].number);
		LOG_MSG("  Attr:       0x%02x",tracks[si].attr);
		LOG_MSG("  Start:      %lu",(unsigned long)tracks[si].start);
		LOG_MSG("  Length:     %lu\n",(unsigned long)tracks[si].length);
	}
#endif

	return (leadOutLBA >= 0 && isCloneCD);
}

/* Alcohol 120% image: the .mds file has the track table, the .mdf file the sectors. The structures of version 1 as
 * libmirage (cdemu) describes them:
 *   header:  0 "MEDIA DESCRIPTOR", 16 version, 18 medium (10h and up: DVD), 20 number of sessions, 80 session blocks
 *   session (24 bytes): 0 first sector, 4 lead-out, 8 number, 10 number of track blocks, 20 track blocks
 *   track (80 bytes):   0 mode, 1 subchannel (8: 96 bytes after each sector), 2 ADR/control, 4 point, 12 extra block,
 *                       16 bytes per sector, 36 first sector, 40 file offset (64 bits), 48 number of files, 52 footer
 *   extra block:        0 sectors of the pregap, which is not in the file, 4 length of the track
 *   footer:             0 file name, 4 not zero: the name is UTF-16
 * An image split into several files has as many footers one after the other.
 * In version 2 (DAEMON Tools) all of this is encrypted. */
static uint32_t MdsGet(const std::vector<uint8_t> &mds, uint64_t offset, unsigned int bytes, bool &good)
{
	uint32_t v = 0;
	if (offset + bytes > mds.size()) good = false;
	else for (unsigned int i = 0; i < bytes; i++) v |= (uint32_t)mds[(size_t)offset + i] << (8u * i);
	return v;
}

static std::string MdsFileName(const std::vector<uint8_t> &mds, uint32_t footer)
{
	std::string name;
	bool good = true;
	uint64_t at = MdsGet(mds, footer, 4, good);
	const bool wide = MdsGet(mds, (uint64_t)footer + 4, 4, good) != 0;
	while (good && name.size() < 4096) {
		const uint32_t c = MdsGet(mds, at, wide ? 2 : 1, good);
		if (!good || c == 0) break;
		at += wide ? 2 : 1;
		if (!wide || c < 0x80) name += (char)c;
		else if (c < 0x800) { name += (char)(0xC0 | (c >> 6)); name += (char)(0x80 | (c & 0x3F)); }
		else { name += (char)(0xE0 | (c >> 12)); name += (char)(0x80 | ((c >> 6) & 0x3F)); name += (char)(0x80 | (c & 0x3F)); }
	}
	return name;
}

bool CDROM_Interface_Image::FileExists(const std::string &name)
{
	bool error = true;
	BinaryFile file(name.c_str(), error);
	return !error;
}

CDROM_Interface_Image::TrackFile* CDROM_Interface_Image::OpenImage(const std::vector<std::string> &names)
{
	bool error = true;
	TrackFile *file;
	if (names.size() == 1) file = new BinaryFile(names[0].c_str(), error);
	else file = new SplitFile(names, error);
	if (error) {
		delete file;
		file = NULL;
	}
	return file;
}

/* The files of an image for which there is no list: only the file itself, but the first part of a split .mdf file has others
 * next to it, .md1, .md2 and so on. The first one can be .md0. If there is a .mdf file as well, it is the first or the last:
 * the caller takes what has a volume descriptor where it belongs. No result: a part is missing. */
std::vector<std::vector<std::string>> CDROM_Interface_Image::FindMdfParts(const std::string &name)
{
	std::vector<std::vector<std::string>> sets;
	const size_t dot = name.rfind('.');
	const std::string ext = dot == std::string::npos ? std::string() : name.substr(dot);
	if (strcasecmp(ext.c_str(), ".mdf") != 0 && strcasecmp(ext.c_str(), ".md0") != 0) {
		sets.push_back({name});
		return sets;
	}
	const auto find = [&](const std::string &e) {
		const std::string base = name.substr(0, dot);
		if (!strcasecmp(ext.c_str(), ("." + e).c_str())) return name;
		if (FileExists(base + "." + e)) return base + "." + e;
		std::string upper = e;
		for (char &c : upper) c = (char)toupper((unsigned char)c);
		return FileExists(base + "." + upper) ? base + "." + upper : std::string();
	};
	const std::string mdf = find("mdf"), md0 = find("md0");
	std::vector<std::string> numbered;
	if (!md0.empty()) numbered.push_back(md0);
	unsigned int missing = 0;
	for (unsigned int i = 1; i < 100; i++) {
		const std::string part = find("md" + std::to_string(i));
		if (part.empty()) {
			if (missing == 0) missing = i;
			if (i >= missing + 9) break;
		}
		else if (missing != 0) {
			LOG_MSG("CDROM: %s: the file .md%u of the image is missing", name.c_str(), missing);
			return sets;
		}
		else numbered.push_back(part);
	}
	if (mdf.empty()) sets.push_back(numbered);
	else {
		std::vector<std::string> first(1, mdf);
		first.insert(first.end(), numbered.begin(), numbered.end());
		sets.push_back(first);
		if (!md0.empty()) {
			numbered.push_back(mdf);
			sets.push_back(numbered);
		}
	}
	return sets;
}

bool CDROM_Interface_Image::LoadMdsTracks(const std::vector<uint8_t> &mds, const std::string &mdsname, const std::string &mdfname, bool &refused)
{
	bool good = true;
	const bool dvd = MdsGet(mds, 18, 2, good) >= 0x10;
	const uint32_t sessions = MdsGet(mds, 20, 2, good);
	const uint32_t sessionBlocks = MdsGet(mds, 80, 4, good);
	TrackFile *file = NULL;
	std::vector<std::string> fileNames; // of the parts of 'file' as in the .mds file, if there are several
	uint32_t end = 0;

	ClearTracks();
	for (uint32_t s = 0; good && s < sessions; s++) {
		const uint64_t sb = sessionBlocks + (uint64_t)s * 24;
		const uint32_t leadout = MdsGet(mds, sb + 4, 4, good);
		const uint32_t blocks = MdsGet(mds, sb + 10, 1, good);
		const uint32_t trackBlocks = MdsGet(mds, sb + 20, 4, good);
		if (s != 0) sessionLeadOuts.push_back(end);

		for (uint32_t b = 0; good && b < blocks; b++) {
			const uint64_t tb = trackBlocks + (uint64_t)b * 80;
			const uint32_t point = MdsGet(mds, tb + 4, 1, good);
			if (!good || point < 1 || point > 99) continue; // A0h-A2h, B0h, C0h

			const uint32_t mode = MdsGet(mds, tb, 1, good) & 7;
			const uint32_t control = MdsGet(mds, tb + 2, 1, good);
			const uint32_t extra = MdsGet(mds, tb + 12, 4, good);
			const uint32_t files = MdsGet(mds, tb + 48, 4, good);
			const uint32_t footer = MdsGet(mds, tb + 52, 4, good);
			uint32_t pregap = 0;
			Track track = {0, 0, 0, 0, 0, 0, 0, false, NULL};

			track.number = (int)point;
			track.session = (int)s + 1;
			track.attr = (mode != 1 && (control & 4)) ? 0x40 : 0;
			track.mode2 = track.attr != 0 && mode != 2;
			track.sectorSize = (int)MdsGet(mds, tb + 16, 2, good);
			track.dataSize = track.sectorSize - (MdsGet(mds, tb + 1, 1, good) == 8 ? 96 : 0);
			track.start = MdsGet(mds, tb + 36, 4, good);
			track.skip = MdsGet(mds, tb + 40, 4, good);
			if (MdsGet(mds, tb + 44, 4, good) != 0) good = false;
			if (!dvd) {
				pregap = MdsGet(mds, extra, 4, good);
				track.length = MdsGet(mds, (uint64_t)extra + 4, 4, good);
			}
			if (files > 100) good = false;
			if (track.dataSize < COOKED_SECTOR_SIZE || track.dataSize > RAW_SECTOR_SIZE ||
				(track.attr == 0 && track.dataSize != RAW_SECTOR_SIZE) || track.number != (int)tracks.size() + 1) good = false;
			if (!good) break;

			// next to the .mds file, with the name in it ("*.mdf": the same name) or, if they were renamed, the same name
			const std::string base = mdsname.substr(0, mdsname.size() - 4);
			const std::string dir = mdsname.substr(0, mdsname.size() - get_basename(mdsname).size());
			std::vector<std::string> listed;
			if (files > 1) {
				for (uint32_t i = 0; i < files; i++) listed.push_back(get_basename(MdsFileName(mds, footer + i * 16)));
			}
			if (files > 1 && (file == NULL || listed != fileNames)) {
				std::vector<std::string> names;
				for (const std::string &part : listed) {
					const size_t dot = part.rfind('.');
					const std::string ext = dot == std::string::npos ? std::string() : part.substr(dot);
					std::string lower = ext, upper = ext;
					for (char &c : lower) c = (char)tolower((unsigned char)c);
					for (char &c : upper) c = (char)toupper((unsigned char)c);
					const std::string candidates[] = {dir + part, base + ext, base + lower, base + upper};
					for (const std::string &c : candidates) {
						if (part.empty() || (&c != candidates && ext.empty()) || !FileExists(c)) continue;
						names.push_back(c);
						break;
					}
					if (names.size() != (size_t)(&part - listed.data()) + 1) {
						LOG_MSG("CDROM: %s: the file %s of the image is missing", mdsname.c_str(), part.c_str());
						refused = true;
						good = false;
						break;
					}
				}
				file = good ? OpenImage(names) : NULL;
				if (file == NULL) {
					good = false;
					break;
				}
				fileNames = listed;
			}
			if (file == NULL) {
				const std::string name = get_basename(MdsFileName(mds, footer));
				std::vector<std::string> names;
				if (!mdfname.empty()) names.push_back(mdfname);
				else {
					if (name.compare(0, 2, "*.") == 0) names.push_back(base + name.substr(1));
					else if (!name.empty()) names.push_back(dir + name);
					names.push_back(base + ".mdf");
					names.push_back(base + ".MDF");
				}
				for (size_t i = 0; i < names.size() && file == NULL; i++) {
					bool error = true;
					file = new BinaryFile(names[i].c_str(), error);
					if (error) {
						delete file;
						file = NULL;
					}
				}
				if (file == NULL) {
					LOG_MSG("CDROM: %s: the .mdf file was not found", mdsname.c_str());
					good = false;
					break;
				}
			}
			track.file = file;
			const int64_t bytes = file->getLength() - (int64_t)track.skip;
			if (dvd && bytes > 0) track.length = (uint32_t)(bytes / track.sectorSize);
			if ((int64_t)track.length * track.sectorSize > bytes) {
				LOG_MSG("CDROM: %s: the .mdf file is too short for track %d", mdsname.c_str(), track.number);
				good = false;
			}
			if (track.length == 0 || track.start > 0x1000000 || track.length > 0x1000000 || track.start < end) good = false;
			if (!tracks.empty() && pregap != 0) { // the first track begins at sector 0
				track.generated = (std::min)(pregap, track.start - (std::min)(end, track.start));
				track.pregap = track.start - track.generated;
			}
			end = track.start + track.length;
			tracks.push_back(track);
		}
		if (good && !dvd && leadout < 0x1000000) end = (std::max)(end, leadout);
	}
	if (!good || tracks.empty()) {
		if (tracks.empty() || tracks.back().file != file) delete file;
		ClearTracks();
		return false;
	}

	Track track = {0, 0, 0, 0, 0, 0, 0, false, NULL}; // lead-out
	track.number = (int)tracks.size() + 1;
	track.session = tracks.back().session;
	track.start = end;
	tracks.push_back(track);
	return true;
}

bool CDROM_Interface_Image::LoadMdsFile(const char *path, bool &refused)
{
	const std::string name(path);
	const size_t dot = name.rfind('.');
	if (dot == std::string::npos || (strcasecmp(path + dot, ".mds") != 0 && strcasecmp(path + dot, ".mdf") != 0 &&
		strcasecmp(path + dot, ".md0") != 0)) return false;
	const std::string base = name.substr(0, dot);
	const bool mdf = strcasecmp(path + dot, ".mds") != 0; // use the track table if there is one, else it is a plain image

	bool error = true;
	std::string mdsname = mdf ? base + ".mds" : name;
	std::vector<uint8_t> mds;
	for (int i = 0; i < (mdf ? 2 : 1) && error; i++) {
		if (i != 0) mdsname = base + ".MDS";
		BinaryFile file(mdsname.c_str(), error);
		const int64_t length = error ? 0 : file.getLength();
		if (length < 88 || length > 16 * 1024 * 1024) error = true;
		else {
			mds.resize((size_t)length);
			error = !file.read(mds.data(), 0, (int)length);
		}
	}
	if (error || memcmp(mds.data(), "MEDIA DESCRIPTOR", 16) != 0) return false;
	if (mds[16] == 1) {
		if (LoadMdsTracks(mds, mdsname, mdf ? name : std::string(), refused)) return true;
		LOG_MSG("CDROM: %s cannot be used%s", mdsname.c_str(), mdf && !refused ? ", reading the .mdf file as a plain image" : "");
		return false;
	}
	LOG_MSG("CDROM: %s has version %u, which is encrypted: reading the .mdf file as a plain image without audio tracks", mdsname.c_str(), mds[16]);
	if (!mdf) {
		for (const char *ext : {".mdf", ".MDF", ".md0", ".MD0"})
			if (FileExists(base + ext)) return LoadIsoFile((base + ext).c_str());
	}
	return false;
}

bool CDROM_Interface_Image::LoadCueSheet(const char *cuefile)
{
	// reject any file which are not a CUE sheet, GOG is so smart that they set several different extensions so that we can't assume .cue only.
    // Known extensions at the moment are: .cue, .ins, .dat, .inst (not sure it is an exhaustive list)
	{
		const char *s = strrchr(cuefile,'.');
		if (!s) return false;
		if (!strcasecmp(s,".ccd") || !strcasecmp(s, ".chd") || !strcasecmp(s, ".iso") || !strcasecmp(s, ".img") || !strcasecmp(s, ".gog")
            || !strcasecmp(s, ".mds") || !strcasecmp(s, ".mdf") || !strcasecmp(s, ".bin")) return false;
	}

	Track track = {0, 0, 0, 0, 0, 0, 0, false, NULL};
	tracks.clear();
	sessionLeadOuts.clear();
	int session = 1; // REM SESSION nn (CDRWIN multisession cue sheets)
//	int curr_track = 0; // unused
	int shift = 0;
	int currPregap = 0;
	int totalPregap = 0;
	int prestart = -1;
	bool success;
	bool canAddTrack = false;
	char tmp[MAX_FILENAME_LENGTH];  // dirname can change its argument
	safe_strncpy(tmp, cuefile, MAX_FILENAME_LENGTH);
	string pathname(dirname(tmp));
	ifstream in;
	in.open(cuefile, ios::in);
	if (in.fail()) return false;

	while(!in.eof()) {
		// get next line
		char buf[MAX_LINE_LENGTH];
		in.getline(buf, MAX_LINE_LENGTH);
		if (in.fail() && !in.eof()) return false;  // probably a binary file
		istringstream line(buf);

		string command;
		GetCueKeyword(command, line);

		if (command == "TRACK") {
			if (canAddTrack) success = AddTrack(track, shift, prestart, totalPregap, currPregap);
			else success = true;

            track.start = 0;
			track.skip = 0;
            track.pregap = 0;
			currPregap = 0;
			prestart = -1;

			line >> track.number;
			track.session = session;
			string type;
			GetCueKeyword(type, line);

			if (type == "AUDIO") {
				track.sectorSize = RAW_SECTOR_SIZE;
				track.attr = 0;
				track.mode2 = false;
			} else if (type == "MODE1/2048") {
				track.sectorSize = COOKED_SECTOR_SIZE;
				track.attr = 0x40;
				track.mode2 = false;
			} else if (type == "MODE1/2352") {
				track.sectorSize = RAW_SECTOR_SIZE;
				track.attr = 0x40;
				track.mode2 = false;
			} else if (type == "MODE2/2336") {
				track.sectorSize = 2336;
				track.attr = 0x40;
				track.mode2 = true;
			} else if (type == "MODE2/2352") {
				track.sectorSize = RAW_SECTOR_SIZE;
				track.attr = 0x40;
				track.mode2 = true;
			} else if (type == "MODE1/2448") {
				track.sectorSize = 2448;
				track.attr = 0x40;
				track.mode2 = false;
			} else success = false;

			canAddTrack = true;
		}
		else if (command == "INDEX") {
			int index;
			line >> index;
			int frame;
			success = GetCueFrame(frame, line);

            if(index == 1) {
                track.start = frame;
            }
            else if(index == 0) {
                prestart = frame;
            }
			// ignore other indices
		}
		else if (command == "FILE") {
			if (canAddTrack) success = AddTrack(track, shift, prestart, totalPregap, currPregap);
			else success = true;
			canAddTrack = false;

			string filename;
			GetCueString(filename, line);
			GetRealFileName(filename, pathname);
			string type;
			GetCueKeyword(type, line);

			track.file = NULL;
			bool error = true;
			if (type == "BINARY") {
				track.file = new BinaryFile(filename.c_str(), error);
			}
            else
                track.file = new AudioFile(filename.c_str(), error);
                // SDL_Sound first tries using a decoder having a matching registered extension
                // as the filename, and then falls back to trying each decoder before finally
                // giving up.
            if (error) {
                delete track.file;
                track.file = NULL;
                success = false;
            }
		}
		else if (command == "PREGAP") success = GetCueFrame(currPregap, line);
		else if (command == "CATALOG") success = GetCueString(mcn, line);
		else if (command == "REM") {
			// "REM SESSION nn" starts a session (CDRWIN multisession cue sheets); other REMs are comments.
			// "REM LEAD-OUT mm:ss:ff" (a session's lead-out start) is not needed: the gap between
			// sessions follows from the multisession rules (see AddTrack).
			string what;
			GetCueKeyword(what, line);
			if (what == "SESSION") {
				int n = 0;
				line >> n;
				if (n > session) session = n;
			}
			success = true;
		}
		// ignored commands
		else if (command == "CDTEXTFILE" || command == "FLAGS" || command == "ISRC"
			|| command == "PERFORMER" || command == "POSTGAP"
			|| command == "SONGWRITER" || command == "TITLE" || command == "") success = true;
		// failure
		else {
			delete track.file;
			track.file = NULL;
			success = false;
		}
		if (!success) return false;
	}
	// add last track
	if (!AddTrack(track, shift, prestart, totalPregap, currPregap)) return false;

	// add leadout track
	track.number++;
	track.attr = 0;//sync with load iso
	track.start = 0;
	track.length = 0;
	track.file = NULL;
	if(!AddTrack(track, shift, -1, totalPregap, 0)) return false;

#ifdef DEBUG
    int end = tracks.size() - 1;
    int i = 0;
    while(i <= end) {
        LOG_MSG("CDROM: track %d start %d pregap %d length %d", i, tracks[i].start, tracks[i].pregap, tracks[i].length);
        i++;
    }
#endif

	return true;
}

std::vector<string> split_string_to_list(const std::string& str, const std::string& delim)
{
    std::vector<string> tokens;
    size_t prev = 0, pos = 0;
    do
    {
        pos = str.find(delim, prev);
        if (pos == string::npos) pos = str.length();
        string token = str.substr(prev, pos - prev);
        if (!token.empty()) tokens.push_back(token);
        prev = pos + delim.length();
    } while (pos < str.length() && prev < str.length());
    return tokens;
}

bool CDROM_Interface_Image::LoadChdFile(const char* chdfile)
{
    /*
        ToDo:
            - check if this is a CD and not an HDD CHD
            - check for CDROM_TRACK_METADATA_TAG or CDROM_OLD_METADATA_TAG (?)
    */
    tracks.clear();
    bool     error       = true;
    CHDFile* file        = new CHDFile(chdfile, error);
    Track    track       = { 0, 0, 0, 0, 0, 0, 0, false, file };
    int      shift       = 0;
    int      currPregap  = 0;
    int      totalPregap = 0;
    int      prestart    = -1;
    if (!error) {
        // iterate over all track entries
        char   metadata[256];
        int    index        = 0;
        UINT32 count        = 0;
        UINT32 tag          = 0;
        UINT8  flags        = 0;
        int    total_frames = 0;
        int    prev_padding = 0; // sectors in the file after the previous track
        while (chd_get_metadata(file->getChd(), CDROM_TRACK_METADATA2_TAG, index, &metadata, 256, &count, &tag, &flags) == CHDERR_NONE) {
            // parse track
            // TRACK:1 TYPE:MODE1_RAW SUBTYPE:NONE FRAMES:206931 PREGAP:0 P
            std::vector<string> tokens = split_string_to_list(metadata, " ");
            track.start                = 0;
            track.skip                 = 0;
            currPregap                 = 0;
            prestart                   = -1;
            bool   pregap_stored       = false;
            int    frames              = 0;
            for (unsigned int i = 0; i < tokens.size(); i++) {
                // "TRACK:1" > "TRACK" "1"
                std::vector<string> track_meta = split_string_to_list(tokens[i], ":");
                std::string         key        = track_meta[0];
                std::string         value      = track_meta[1];

                if (key == "TRACK") {
                    // track index
                    track.number = std::stoi(value);
                } else if (key == "TYPE") {
                    // track type
                    if (value == "AUDIO") {
                        track.dataSize   = RAW_SECTOR_SIZE;
                        track.attr       = 0;
                        track.mode2      = false;
                    } else if (value == "MODE1") {
                        track.dataSize   = COOKED_SECTOR_SIZE;
                        track.attr       = 0x40;
                        track.mode2      = false;
                    } else if (value == "MODE1_RAW") {
                        track.dataSize   = RAW_SECTOR_SIZE;
                        track.attr       = 0x40;
                        track.mode2      = false;
                    } else if (value == "MODE2" || value == "MODE2_FORM_MIX") {
                        track.dataSize   = 2336;
                        track.attr       = 0x40;
                        track.mode2      = true;
                    } else if (value == "MODE2_FORM1") {
                        track.dataSize   = COOKED_SECTOR_SIZE;
                        track.attr       = 0x40;
                        track.mode2      = true;
                    } else if (value == "MODE2_FORM2") {
                        track.dataSize   = 2324; // user data only
                        track.attr       = 0x40;
                        track.mode2      = true;
                    } else if (value == "MODE2_RAW") {
                        track.dataSize   = RAW_SECTOR_SIZE;
                        track.attr       = 0x40;
                        track.mode2      = true;
                    } else {
                        // unknown track mode
                        return false;
                    };
                } else if (key == "SUBTYPE") {
                    if (value == "RAW") {
                        //track.sectorSize += 96;
                        // is subchannel data even supported?
                    }
                } else if (key == "FRAMES") {
                    frames        = std::stoi(value);
                    track.start   = total_frames;
                    total_frames += frames;
                    track.length  = frames;

                } else if (key == "PREGAP") {
                    currPregap = std::stoi(value);
                } else if (key == "PGTYPE") {
                    // "VAUDIO": the pregap is in the file, "AUDIO": it is not (PREGAP in a cue sheet)
                    pregap_stored = value[0] == 'V';
                }

            }

            // chd has the pregap added to FRAMES if it is in the file
            // this is needed or track.start and track.length do not match with LoadCueSheet for the same image
            // creates the same track list as LoadCueSheet
            if (currPregap && pregap_stored) {
                prestart      = track.start;
                track.start  += currPregap;
                track.length -= currPregap;
                currPregap    = 0;
            }

            track.sectorSize = 2448; // chd always uses 2448
            track.swapped    = track.attr == 0;
            // the tracks are padded to multiples of 4 sectors in the file, AddTrack adds this to the offset
            track.skip       = (uint32_t)(prev_padding * track.sectorSize);
            prev_padding     = (4 - frames % 4) % 4;
            if (!AddTrack(track, shift, prestart, totalPregap, currPregap)) {
                return false;
            }

            index += 1;
        }

        // no tracks found
        if (tracks.empty()) return false;

        // add leadout track
        track.number++;
        track.attr   = 0; // sync with load iso
        track.start  = 0;
        track.length = 0;
        track.skip   = 0;
        track.file   = NULL;
        if (!AddTrack(track, shift, -1, totalPregap, 0)) return false;

        return true;

    } else {
        return false;
    }
}

bool CDROM_Interface_Image::AddTrack(Track &curr, int &shift, int prestart, int &totalPregap, int currPregap)
{
	// Multisession: the first track of a new session starts after the previous session's
	// lead-out (6750 sectors after session 1, 2250 after later ones), the new session's lead-in
	// (4500) and its 150-sector pregap. None of it is in the image file except the pregap when
	// the cue sheet gives INDEX 00 (libmirage reads CDRWIN sheets this way; Discweaver writes
	// them with one file per track).
	int sessionGap = 0;
	if (!tracks.empty() && curr.file != NULL && curr.session > tracks.back().session) {
		sessionGap = (tracks.back().session == 1 ? 6750 : 2250) + 4500;
		if (prestart < 0) currPregap += 150; // pregap not in the file
	}

	// frames between index 0(prestart) and 1(curr.start) must be skipped
	int skip;
	if (prestart >= 0) {
		if ((unsigned int)prestart > curr.start) return false;
		skip = curr.start - prestart;
        //LOG_MSG("CDROM Addtrack skip=%d prestart=%d curr.start=%d", skip, prestart, curr.start);
	} else skip = 0;

	// first track (track number must be 1)
	if (tracks.empty()) {
        if(curr.number != 1) return false;
        curr.pregap = 0; // first track starts from sector zero, right?
        curr.skip = skip * curr.sectorSize; //
		curr.start += currPregap;
		totalPregap = currPregap;
		tracks.push_back(curr);
		return true;
	}

	Track &prev = *(tracks.end() - 1);

	// current track consumes data from the same file as the previous
	if (prev.file == curr.file) {
        //LOG_MSG("CDROM: curr.number, curr.start, shift %d", curr.number, curr.start, shift);
        curr.start += shift;
		if (!prev.length) {
			prev.length = curr.start + totalPregap - prev.start - skip;
		}
        curr.skip += prev.skip + prev.length * prev.sectorSize + skip * curr.sectorSize;
		if (sessionGap) sessionLeadOuts.push_back(prev.start + prev.length);
		totalPregap += currPregap + sessionGap;
		curr.start += totalPregap;
		// index 0: the stored pregap (INDEX 00) and a PREGAP command's generated one
        curr.pregap = curr.start - skip - currPregap;
        curr.generated = (uint32_t)currPregap;
        // current track uses a different file as the previous track
	} else {
		if (!prev.length) {
			int64_t tmp = prev.file->getLength() - prev.skip;
			prev.length = (int)(tmp / prev.sectorSize);
			if (tmp % prev.sectorSize != 0) prev.length++; // padding
		}
		if (sessionGap) sessionLeadOuts.push_back(prev.start + prev.length);
		curr.start += prev.start + prev.length + currPregap + sessionGap;
        curr.pregap = curr.start - skip - currPregap;
        curr.generated = (uint32_t)currPregap;
        curr.skip = skip * curr.sectorSize;
		shift += prev.start + prev.length;
		totalPregap = currPregap + sessionGap;
	}

	#ifdef DEBUG
    LOG_MSG("CDROM: AddTrack number=%d, attr=%d, start=%d, length=%.1fmin.",
        curr.number, curr.attr, curr.start, curr.file ? curr.file->getLength() * (1 / 10584000.0) : -1);
    //LOG_MSG("CDROM: AddTrack cur.start=%d cur.len=%d cur.start+len=%d | prev.start=%d prev.len=%d prev.start+len=%d",
	//        curr.start, curr.length, curr.start + curr.length,
	//        prev.start, prev.length, prev.start + prev.length);
	#endif

	// error checks
	if (curr.number <= 1) return false;
	if (prev.number + 1 != curr.number) return false;
	if (curr.start < prev.start + prev.length) return false;

	tracks.push_back(curr);
	return true;
}

// Lead-out LBA of a session (the disc's lead-out for the last one).
uint32_t CDROM_Interface_Image::SessionEnd(int session) const
{
	if (session >= 1 && (size_t)session <= sessionLeadOuts.size()) return sessionLeadOuts[(size_t)session - 1];
	return tracks.empty() ? 0 : tracks.back().start;
}

int CDROM_Interface_Image::GetSessionCount(void)
{
	return tracks.empty() ? 1 : (std::max)(1, tracks.back().session);
}

bool CDROM_Interface_Image::GetSessionInfo(int session, int& firstTrack, int& lastTrack, TMSF& leadOut, unsigned char& discType)
{
	firstTrack = lastTrack = 0;
	discType = 0x00;
	const int n = (int)tracks.size() - 1; // (without the lead-out entry)
	for (int i = 0; i < n; i++) {
		if (tracks[i].session != session) continue;
		if (!firstTrack) firstTrack = tracks[i].number;
		lastTrack = tracks[i].number;
		if (tracks[i].attr == 0x40 && tracks[i].mode2) discType = 0x20; // CD-ROM XA
	}
	if (!firstTrack) return false;
	FRAMES_TO_MSF(SessionEnd(session) + 150, &leadOut.min, &leadOut.sec, &leadOut.fr);
	return true;
}

uint32_t CDROM_Interface_Image::GetFileSystemBase(void)
{
	// The first data track of the last session that has data (single session: track 1 -> 0).
	const int n = (int)tracks.size() - 1;
	int session = 0;
	uint32_t base = 0;
	for (int i = 0; i < n; i++) {
		if (tracks[i].attr != 0x40) continue;
		if (tracks[i].session != session) {
			session = tracks[i].session;
			base = tracks[i].start;
		}
	}
	return session > 1 ? base : 0;
}

bool CDROM_Interface_Image::HasDataTrack(void) const
{
	//Data track has attribute 0x40
	for (const auto &track : tracks) {
		if (track.attr == 0x40) {
			return true;
		}
	}
	return false;
}

bool CDROM_Interface_Image::HasAudioTrack(void) const
{
	//Audio track has attribute 0x00
	for (const auto &track : tracks) {
		if (track.attr == 0x00) {
			return true;
		}
	}
	return false;
}

bool CDROM_Interface_Image::GetRealFileName(string &filename, string &pathname) const
{
	struct stat test;

	// check if file with path relative to cue file exists, before the working directory: another
	// disc's file with the same name, track01.bin for example, can be there
	string tmpstr(pathname + "/" + filename);
	if (stat(tmpstr.c_str(), &test) == 0) {
		filename = tmpstr;
		return true;
	}
	// check if file exists (a full path, or relative to the working directory)
	if (stat(filename.c_str(), &test) == 0) {
		return true;
	}
	// finally check if file is in a dosbox local drive
	char fullname[CROSS_LEN];
	char tmp[CROSS_LEN];
	safe_strncpy(tmp, filename.c_str(), CROSS_LEN);
	uint8_t drive;
	if (!DOS_MakeName(tmp, fullname, &drive)) {
		return false;
	}

	localDrive *ldp = dynamic_cast<localDrive*>(Drives[drive]);
	if (ldp) {
		ldp->GetSystemFilename(tmp, fullname);
		if (stat(tmp, &test) == 0) {
			filename = tmp;
			return true;
		}
	}

#if !defined (WIN32)
	/**
	 *  Consider the possibility that the filename has a windows directory
	 *  separator (inside the CUE file) which is common for some commercial
	 *  re-releases of DOS games using DOSBox
	 */
	string copy = filename;
	size_t l = copy.size();
	for (size_t i = 0; i < l;i++) {
		if (copy[i] == '\\') copy[i] = '/';
	}

	tmpstr = pathname + "/" + copy;
	if (stat(tmpstr.c_str(), &test) == 0) {
		filename = tmpstr;
		return true;
	}

	if (stat(copy.c_str(), &test) == 0) {
		filename = copy;
		return true;
	}
#endif
	return false;
}

bool CDROM_Interface_Image::GetCueKeyword(string &keyword, istream &in) const
{
	in >> keyword;
	for (Bitu i = 0; i < keyword.size(); i++) {
		keyword[i] = static_cast<char>(toupper(keyword[i]));
	}
	return true;
}

bool CDROM_Interface_Image::GetCueFrame(int &frames, istream &in) const
{
	string msf;
	in >> msf;
	int min, sec, fr;
	bool success = sscanf(msf.c_str(), "%d:%d:%d", &min, &sec, &fr) == 3;
	frames = MSF_TO_FRAMES(min, sec, fr);
	return success;
}

bool CDROM_Interface_Image::GetCueString(string &str, istream &in) const
{
	int pos = (int)in.tellg();
	in >> str;
	if (str[0] == '\"') {
		if (str[str.size() - 1] == '\"') {
			str.assign(str, 1, str.size() - 2);
		} else {
			in.seekg(pos, ios::beg);
			char buffer[MAX_FILENAME_LENGTH];
			in.getline(buffer, MAX_FILENAME_LENGTH, '\"');	// skip
			in.getline(buffer, MAX_FILENAME_LENGTH, '\"');
			str = buffer;
		}
	}
	return true;
}

void CDROM_Interface_Image::ClearTracks()
{
	vector<Track>::iterator i = tracks.begin();
	vector<Track>::iterator end = tracks.end();

	TrackFile* last = NULL;
	while(i != end) {
		Track &curr = *i;
		if (curr.file != last) {
			delete curr.file;
			last = curr.file;
		}
		i++;
	}
	tracks.clear();
	sessionLeadOuts.clear();
}

void CDROM_Image_ShutDown(Section* /*sec*/) {
	Sound_Quit();
}

void CDROM_Image_Init() {
	Sound_Init();
	AddExitFunction(AddExitFunctionFuncPair(CDROM_Image_ShutDown));
}
