#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <assert.h>
#include <string>
#include <cstring>
#include <fstream>
#include "SDL.h"
#include "menu.h"
#include "shell.h"
#include "cross.h"
#include "render.h"
#include "mapper.h"
#include "control.h"
#include "logging.h"
#include "mixer.h"
#include "build_timestamp.h"
#include "callback.h"
#include "cpu.h"
#include "cpu_state.h"
#include "core_kvm.h"
#ifdef WIN32
#include "direct.h"
#endif
#if defined (__OpenBSD__) || defined (__APPLE__)
#else
#include <malloc.h>
#endif
#if defined(unix) || defined(__APPLE__)
# include <utime.h>
#endif

#define MAXU32 0xffffffff
#include "zip.h"
#include "unzip.h"
#include "ioapi.h"
#include "vs/zlib/contrib/minizip/zip.c"
#include "vs/zlib/contrib/minizip/unzip.c"
#include "vs/zlib/contrib/minizip/ioapi.c"
#include "zipcppstdbuf.h"
#if !defined(HX_DOS)
#include "../libs/tinyfiledialogs/tinyfiledialogs.h"
#endif

#ifdef C_SDL2
extern SDL_AudioDeviceID SDL2_AudioDevice; /* valid IDs are 2 or higher, 1 for compat, 0 is never a valid ID */
#endif

extern unsigned int page;
extern int autosave_last[10], autosave_count;
extern std::string autosave_name[10], savefilename;
extern bool use_save_file, clearline, dos_kernel_disabled;
bool auto_save_state=false;
bool noremark_save_state = false;
bool force_load_state = false;
void DiskImages_Save(std::ostream &stream); /* dos_files.cpp */
void ResetForLoadState(void); /* sdlmain.cpp */
std::string saveloaderr="";
void refresh_slots(void);
void GFX_LosingFocus(void), GFX_ReleaseMouse(void), MAPPER_ReleaseAllKeys(void), resetFontSize(void);
bool systemmessagebox(char const * aTitle, char const * aMessage, char const * aDialogType, char const * aIconType, int aDefaultButton);
extern std::string working_dir;

/* Set while a state is saved or loaded for the debugger (SAVESTATE, LOADSTATE): nobody is
 * at the window to answer a dialog, so an error is logged instead of shown, a confirmation
 * is answered no, and no remark is asked for. */
static bool unattended_save_state = false;

namespace
{
	std::string getTime(bool date=false)
	{
		const time_t current = time(NULL);
		tm* timeinfo;
		timeinfo = localtime(&current); //convert to local time
		char buffer[80];
		if (date)
			::strftime(buffer, 80, "%Y-%m-%d %H:%M", timeinfo);
		else
			::strftime(buffer, 50, "%H:%M:%S", timeinfo);
		return buffer;
	}

	std::string getType() {
		switch (machine) {
			case MCH_HERC:
				return "MCH_HERC";
			case MCH_CGA:
				return "MCH_CGA";
			case MCH_OLIVETTI:
				return "MCH_OLIVETTI";
			case MCH_3270PC:
				return "MCH_3270PC";
			case MCH_TANDY:
				return "MCH_TANDY";
			case MCH_PCJR:
				return "MCH_PCJR";
			case MCH_EGA:
				return "MCH_EGA";
			case MCH_VGA:
				return "MCH_VGA";
			case MCH_AMSTRAD:
				return "MCH_AMSTRAD";
			case MCH_PC98:
				return "MCH_PC98";
			case MCH_FM_TOWNS:
				return "MCH_FM_TOWNS";
			case MCH_MCGA:
				return "MCH_MCGA";
			case MCH_MDA:
				return "MCH_MDA";
			default:
				return "MCH_OTHER";
		}
	}

	size_t GetGameState();

	class SlotPos
	{
		public:
			SlotPos() : slot(0) {}

			void next()
			{
				++slot;
				slot %= SaveState::SLOT_COUNT*SaveState::MAX_PAGE;
				if (page!=GetGameState()/SaveState::SLOT_COUNT) {
					page=(unsigned int)GetGameState()/SaveState::SLOT_COUNT;
					refresh_slots();
				}
			}

			void previous()
			{
				slot += SaveState::SLOT_COUNT*SaveState::MAX_PAGE - 1;
				slot %= SaveState::SLOT_COUNT*SaveState::MAX_PAGE;
				if (page!=GetGameState()/SaveState::SLOT_COUNT) {
					page=(unsigned int)GetGameState()/SaveState::SLOT_COUNT;
					refresh_slots();
				}
			}

			void set(int value)
			{
				slot = value;
			}

			operator size_t() const
			{
				return slot;
			}
		private:
			size_t slot;
	};

	SlotPos currentSlot;

	void notifyError(const std::string& message, bool log=true)
	{
		if (log || unattended_save_state) LOG_MSG("%s",message.c_str());
		if (!unattended_save_state) systemmessagebox("Error",message.c_str(),"ok","error", 1);
	}

	/* The encoding of the callback instructions in guest memory (see callback.h), stored as
	 * Callback_Encoding. States saved before that entry existed use FE38. */
	const char *CallbackEncodingName(bool int3_prefix)
	{
		return int3_prefix ? "INT3+FE38" : "FE38";
	}

	size_t GetGameState(void) {
		return currentSlot;
	}

	void SetGameState(int value) {
		char name[6]="slot0";
		name[4]='0'+(char)(currentSlot%SaveState::SLOT_COUNT);
		mainMenu.get_item(name).check(false).refresh_item(mainMenu);
		currentSlot.set(value);
		if (page!=currentSlot/SaveState::SLOT_COUNT) {
			page=(unsigned int)(currentSlot/SaveState::SLOT_COUNT);
			refresh_slots();
		}
		name[4]='0'+(char)(currentSlot%SaveState::SLOT_COUNT);
		mainMenu.get_item(name).check(true).refresh_item(mainMenu);
		const bool emptySlot = SaveState::instance().isEmpty(currentSlot);
		LOG_MSG("Active save slot: %d %s", (int)currentSlot + 1,  emptySlot ? "[Empty]" : "");
	}

	void SaveGameStateNow(void) {

		GFX_LosingFocus();

		try
		{
			//LOG_MSG("Saving state to slot: %d", (int)currentSlot + 1);
			SaveState::instance().save(currentSlot);
			if (page!=GetGameState()/SaveState::SLOT_COUNT)
				SetGameState((int)currentSlot);
			else
				refresh_slots();
		}
		catch (const SaveState::Error& err)
		{
			notifyError(err);
		}
	}


	void SaveGameState(bool pressed) {
		if (!pressed) return;
		/* the automatic save has set the slot for this call only, and waited itself (vga_draw.cpp) */
		if (auto_save_state) SaveGameStateNow();
		else DOSBOX_WhenSettled(SaveGameStateNow);
	}

	void LoadGameStateNow(void) {

		//    if (SaveState::instance().isEmpty(currentSlot))
		//    {
		//        LOG_MSG("[%s]: State %d is empty!", getTime().c_str(), currentSlot + 1);
		//        return;
		//    }

		try
		{
			//LOG_MSG("Loading state from slot: %d", (int)currentSlot + 1);
			SaveState::instance().load(currentSlot);
#if defined(USE_TTF)
			if (ttf.inUse) resetFontSize();
#endif
		}
		catch (const SaveState::Error& err)
		{
			notifyError(err);
		}
	}

	void LoadGameState(bool pressed) {
		if (pressed) DOSBOX_WhenSettled(LoadGameStateNow);
	}

	void NextSaveSlot(bool pressed) {
		if (!pressed) return;

		char name[6]="slot0";
		name[4]='0'+(char)(currentSlot%SaveState::SLOT_COUNT);
		mainMenu.get_item(name).check(false).refresh_item(mainMenu);
		currentSlot.next();
		if (currentSlot/SaveState::SLOT_COUNT==page) {
			name[4]='0'+(char)(currentSlot%SaveState::SLOT_COUNT);
			mainMenu.get_item(name).check(true).refresh_item(mainMenu);
		}

		const bool emptySlot = SaveState::instance().isEmpty(currentSlot);
		LOG_MSG("Active save slot: %d %s", (int)currentSlot + 1, emptySlot ? "[Empty]" : "");
	}

	void PreviousSaveSlot(bool pressed) {
		if (!pressed) return;

		char name[6]="slot0";
		name[4]='0'+(char)(currentSlot%SaveState::SLOT_COUNT);
		mainMenu.get_item(name).check(false).refresh_item(mainMenu);
		currentSlot.previous();
		if (currentSlot/SaveState::SLOT_COUNT==page) {
			name[4]='0'+(char)(currentSlot%SaveState::SLOT_COUNT);
			mainMenu.get_item(name).check(true).refresh_item(mainMenu);
		}

		const bool emptySlot = SaveState::instance().isEmpty(currentSlot);
		LOG_MSG("Active save slot: %d %s", (int)currentSlot + 1, emptySlot ? "[Empty]" : "");
	}

	void LastAutoSaveSlot(bool pressed) {
		if (!pressed) return;
		int index=0;
		for (int i=1; i<10&&i<=autosave_count; i++) if (autosave_name[i].size()&&!strcasecmp(RunningProgram.c_str(), autosave_name[i].c_str())) index=i;
		if (autosave_last[index]<1) return;

		char name[6]="slot0";
		name[4]='0'+(char)(currentSlot%SaveState::SLOT_COUNT);
		mainMenu.get_item(name).check(false).refresh_item(mainMenu);
		currentSlot.set(autosave_last[index]-1);
		if (page!=currentSlot/SaveState::SLOT_COUNT) {
			page=(unsigned int)(currentSlot/SaveState::SLOT_COUNT);
			refresh_slots();
		}
		name[4]='0'+(char)(currentSlot%SaveState::SLOT_COUNT);
		mainMenu.get_item(name).check(true).refresh_item(mainMenu);

		const bool emptySlot = SaveState::instance().isEmpty(currentSlot);
		LOG_MSG("Active save slot: %d %s", (int)currentSlot + 1, emptySlot ? "[Empty]" : "");
	}
}

std::string GetPlatform(bool save) {
	char platform[30];
	strcpy(platform, 
#if defined(HX_DOS)
			"DOS "
#elif defined(__MINGW32__)
			"MinGW "
#elif defined(WIN32)
			"Windows "
#elif defined(LINUX)
			"Linux "
#elif unix
			"Unix "
#elif defined(MACOSX)
			"macOS "
#elif defined(OS2)
			"OS/2 "
#else
			save?"Other ":""
#endif
	      );
	if (!save) strcat(platform, (std::string(SDL_STRING)+", ").c_str());
#if defined(_M_X64) || defined (_M_AMD64) || defined (_M_ARM64) || defined (_M_IA64) || defined(__ia64__) || defined(__LP64__) || defined(_WIN64) || defined(__x86_64__) || defined(__aarch64__) || defined(__powerpc64__)
	strcat(platform, "64");
#else
	strcat(platform, "32");
#endif
	strcat(platform, save?"-bit build":"-bit");
	return std::string(platform);
}

size_t GetGameState_Run(void) { return GetGameState(); }
void SetGameState_Run(int value) { SetGameState(value); }
void SaveGameState_Run(void) { SaveGameState(true); }
void LoadGameState_Run(void) { LoadGameState(true); }
void NextSaveSlot_Run(void) { NextSaveSlot(true); }
void PreviousSaveSlot_Run(void) { PreviousSaveSlot(true); }
void LastAutoSaveSlot_Run(void) { LastAutoSaveSlot(true); }

void ShowStateInfo(bool pressed) {
	if (!pressed) return;
	std::string message = "Save to: "+(use_save_file&&savefilename.size()?"File "+savefilename:"Slot "+std::to_string(GetGameState_Run()+1))+"\n"+SaveState::instance().getName(GetGameState_Run(), true);
	systemmessagebox("Saved state information", message.c_str(), "ok","info", 1);
}

void AddSaveStateMapper() {
	DOSBoxMenu::item *item;
	MAPPER_AddHandler(SaveGameState, MK_s, MMODHOST,"savestate","Save state", &item);
	item->set_text("Save state");
	MAPPER_AddHandler(LoadGameState, MK_l, MMODHOST,"loadstate","Load state", &item);
	item->set_text("Load state");
	MAPPER_AddHandler(ShowStateInfo, MK_nothing, 0,"showstate","Display state info", &item);
	item->set_text("Display state information");
	MAPPER_AddHandler(PreviousSaveSlot, MK_comma, MMODHOST,"prevslot","Previous save slot", &item);
	item->set_text("Select previous slot");
	MAPPER_AddHandler(NextSaveSlot, MK_period, MMODHOST,"nextslot","Next save slot", &item);
	item->set_text("Select next slot");
}

#ifndef WIN32
char* itoa(int value, char* str, int radix) {
	/**
	 * C++ version 0.4 char* style "itoa":
	 * Written by LukÃ¡s Chmela
	 * Released under GPLv3.
	 */
	// check that the radix if valid
	if (radix < 2 || radix > 36) { *str = '\0'; return str; }

	char* ptr = str, *ptr1 = str, tmp_char;
	int tmp_value;

	do {
		tmp_value = value;
		value /= radix;
		*ptr++ = "zyxwvutsrqponmlkjihgfedcba9876543210123456789abcdefghijklmnopqrstuvwxyz" [35 + (tmp_value - value * radix)];
	} while ( value );

	// Apply negative sign
	if (tmp_value < 0) *ptr++ = '-';
	*ptr-- = '\0';
	while(ptr1 < ptr) {
		tmp_char = *ptr;
		*ptr--= *ptr1;
		*ptr1++ = tmp_char;
	}
	return str;
}
#endif

SaveState& SaveState::instance() {
	static SaveState singleton;
	return singleton;
}

void SaveState::registerComponent(const std::string& uniqueName, Component& comp) {
	components.insert(std::make_pair(uniqueName, CompData(comp)));
}

#define CASESENSITIVITY (0)
#define MAXFILENAME (256)

void zipSetCurrentTime(zip_fileinfo &zi) {
	zi.dosDate = 0;
	zi.internal_fa = 0;
	zi.external_fa = 0;
	zi.tmz_date.tm_sec = 0;
	zi.tmz_date.tm_min = 0;
	zi.tmz_date.tm_hour = 0;
	zi.tmz_date.tm_mday = 0;
	zi.tmz_date.tm_mon = 0;
	zi.tmz_date.tm_year = 0;

	time_t tm_t = time(NULL);
	struct tm* filedate = localtime(&tm_t);
	if (filedate != NULL) {
		zi.tmz_date.tm_sec  = filedate->tm_sec;
		zi.tmz_date.tm_min  = filedate->tm_min;
		zi.tmz_date.tm_hour = filedate->tm_hour;
		zi.tmz_date.tm_mday = filedate->tm_mday;
		zi.tmz_date.tm_mon  = filedate->tm_mon;
		zi.tmz_date.tm_year = filedate->tm_year;
	}
}

#ifdef __APPLE__
// In darwin and perhaps other BSD variants off_t is a 64 bit value, hence no need for specific 64 bit functions
#define FOPEN_FUNC(filename, mode) fopen(filename, mode)
#define FTELLO_FUNC(stream) ftello(stream)
#define FSEEKO_FUNC(stream, offset, origin) fseeko(stream, offset, origin)
#else
#define FOPEN_FUNC(filename, mode) fopen64(filename, mode)
#define FTELLO_FUNC(stream) ftello64(stream)
#define FSEEKO_FUNC(stream, offset, origin) fseeko64(stream, offset, origin)
#endif

int flagged_backup(char *zip);
int flagged_restore(char* zip);

int zipOutOpenFile(zipFile zf,const char *zfname,zip_fileinfo &zi,const bool compress) {
	/* raw: zip_ostreambuf compresses the data itself, on more than one thread */
	return zipOpenNewFileInZip3_64(zf,zfname,&zi,
		NULL,0,NULL,0,NULL/* comment*/,
		compress ? Z_DEFLATED : 0,
		compress ? zip_ostreambuf::level : 0,compress ? 1 : 0/*raw*/,
		-MAX_WBITS, DEF_MEM_LEVEL, Z_DEFAULT_STRATEGY,
		NULL/*password*/,0/*crcFile*/,1/*zip64*/);
}

/* see DOSBOX_InNestedCall() */
static bool saving_nested = false, saving_restart = false, saving_lost = false;
static int loaded_program = -1; /* DOSBOX_ProgramRuns() of the state */
static int loaded_nested = -1; /* -1 for a state without the information */

namespace {
class SerializeNestedCall : public SerializeGlobalPOD {
public:
	SerializeNestedCall() : SerializeGlobalPOD("NestedCall") {}
	bool optional() const override { return true; }
	void missing() override {
		loaded_nested = loaded_program = -1;
		DOS_ForgetInputLine();
		DOS_ForgetLostCalls();
	}
private:
	void getBytes(std::ostream& stream) override {
		const uint8_t nested = saving_nested ? 1 : 0, program = DOSBOX_ProgramRuns() ? 1 : 0;
		SerializeGlobalPOD::getBytes(stream);
		WRITE_POD( &nested, nested );
		WRITE_POD( &program, program );
		DOS_SaveInputCall(stream,saving_restart,saving_lost);
	}
	void setBytes(std::istream& stream) override {
		uint8_t nested = 0, program = 0;
		SerializeGlobalPOD::setBytes(stream);
		READ_POD( &nested, nested );
		loaded_nested = nested != 0 ? 1 : 0;
		READ_POD( &program, program );
		loaded_program = program != 0 ? 1 : 0;
		DOS_LoadInputCall(stream);
	}
} dummy_nested_call;
}

/* A state was loaded: the program in it goes on in the emulation loop that it needs */
static void nested_call_loaded(const bool at_prompt) {
	/* not at the prompt of the shell, which goes on there after the program of the state */
	const bool same = loaded_program == (DOSBOX_ProgramRuns() ? 1 : 0);
	if (loaded_nested == 0 && same && DOSBOX_LeaveNestedCalls()) return;
	if (loaded_nested == (DOSBOX_InNestedCall() ? 1 : 0)) return;
	if (loaded_nested < 0 && !DOSBOX_InNestedCall()) return;
	if (loaded_nested == 0 && loaded_program == 1 && at_prompt) return; /* the shell reads its next command after the program */
	LOG_MSG("Save state: %s inside a DOS or BIOS call that DOSBox-X runs. The program may not continue correctly.",
		loaded_nested > 0 ? "the state was saved" : "loaded");
}

bool SaveState::save(size_t slot) { //throw (Error)
	if (slot >= SLOT_COUNT*MAX_PAGE)  return false;
	CPU_SyncState();
#if C_KVM
	KVM_HoldTSC(); /* the guest is not to see the time that saving takes */
#endif
	/* the program waits for a key in a DOS call: save it before the call */
	const DOS_RestartInputCall restart;
	saving_restart = restart.active;
	saving_lost = !restart.active && DOS_NestedCallRestarts();
	saving_nested = DOSBOX_InNestedCall() && !saving_restart && !saving_lost;
	if (saving_nested && DOSBOX_ProgramRuns())
		LOG_MSG("Save state: the program is in the middle of a DOS or BIOS call that DOSBox-X runs. The state can only be loaded "
			"while it is in the same call.");
#ifdef C_SDL2
        SDL_PauseAudioDevice(SDL2_AudioDevice, 0);
#else
        SDL_PauseAudio(0);
#endif
	bool save_err=false;
	bool compresssaveparts = static_cast<Section_prop *>(control->GetSection("dosbox"))->Get_bool("compresssaveparts");
	const char *save_remark = "";
#if !defined(HX_DOS)
	if (auto_save_state)
		save_remark = "Auto-save";
	else if (!noremark_save_state && !unattended_save_state) {
		/* NTS: tinyfd_inputBox() returns a string from an internal statically declared char array.
		 *      It is not necessary to free the return string, but it is important to understand that
		 *      the next call to tinyfd_inputBox() will obliterate the previously returned string.
		 *      See src/libs/tinyfiledialogs/tinyfiledialogs.c line 5069 --J.C. */
		/* NTS: The code was originally written to declare save_remark as char* default assigned to string
		 *      constant "", but GCC (rightfully so) complains you're pointing char* at something that
		 *      is stored const by the compiler. "save_remark" is not modified past this point, so it
		 *      has been changed to const char* and the return value of tinyfd_inputBox() is given to
		 *      a local temporary char* string where the modification can be made, and *then* assigned
		 *      to the const char* string for the rest of this function. */
		bool fs=GFX_IsFullscreen();
		if (fs) GFX_SwitchFullScreen();
		MAPPER_ReleaseAllKeys();
		GFX_LosingFocus();
		GFX_ReleaseMouse();
		char *new_remark = tinyfd_inputBox("Save state", "Please enter remark for the state (optional; 30 characters maximum). Click the Cancel button to cancel the saving.", " ");
		MAPPER_ReleaseAllKeys();
		GFX_LosingFocus();
		if (fs&&!GFX_IsFullscreen()) GFX_SwitchFullScreen();
		if (new_remark==NULL) return false;
		new_remark=trim(new_remark);
		if (strlen(new_remark)>30) new_remark[30]=0;
		save_remark = new_remark;
	}
#endif
	int errclose;
	std::string path;
	bool Get_Custom_SaveDir(std::string& savedir);
	if(!Get_Custom_SaveDir(path)) {
        path = working_dir + CROSS_FILESPLIT + "save";
        Cross::CreateDir(path);
    }
    path += CROSS_FILESPLIT;

	std::string temp, save2;
	std::stringstream slotname;
	slotname << slot+1;
	temp=path;
	std::string save=use_save_file&&savefilename.size()?savefilename:temp+slotname.str()+".sav";
    LOG_MSG("Saving state to slot: %d (%s)", (int)slot + 1, save.c_str());

	zipFile zf;
	{
		const char *global_comment = "DOSBox-X save state";
		zlib_filefunc64_def ffunc;
#ifdef USEWIN32IOAPI
		fill_win32_filefunc64A(&ffunc);
#else
		fill_fopen64_filefunc(&ffunc);
#endif
		remove(save.c_str());
		zf = zipOpen2_64(save.c_str(),APPEND_STATUS_CREATE,&global_comment,&ffunc);
	}
	if (zf == NULL) { save_err = true; goto done; }

	{
		zip_fileinfo zi; zipSetCurrentTime(zi);
		if ((errclose=zipOutOpenFile(zf,"DOSBox-X_Version",zi,compresssaveparts)) != ZIP_OK) { save_err = true; goto done; }
		zip_ostreambuf zos(zf,compresssaveparts); std::ostream emulatorversion(&zos);

		emulatorversion << "DOSBox-X " << VERSION << " (" << SDL_STRING << ")" << std::endl << GetPlatform(true) << std::endl << UPDATED_STR;
		/* 2025/01/12: Backwards compat: The old code compressed data to zlib, even though the ZIP support code
		 *             already applies compression. This is to tell the old code that we did not compress the
		 *             data (the ZIP support code did though). */
		emulatorversion << std::endl << "No compression";

		if ((errclose=zos.close()) != ZIP_OK) { save_err = true; goto done; }
	}
	{
		zip_fileinfo zi; zipSetCurrentTime(zi);
		if ((errclose=zipOutOpenFile(zf,"Program_Name",zi,compresssaveparts)) != ZIP_OK) { save_err = true; goto done; }
		zip_ostreambuf zos(zf,compresssaveparts); std::ostream programname(&zos);

		programname << RunningProgram;

		if ((errclose=zos.close()) != ZIP_OK) { save_err = true; goto done; }
	}
	{
		zip_fileinfo zi; zipSetCurrentTime(zi);
		if ((errclose=zipOutOpenFile(zf,"Memory_Size",zi,compresssaveparts)) != ZIP_OK) { save_err = true; goto done; }
		zip_ostreambuf zos(zf,compresssaveparts); std::ostream memorysize(&zos);

		memorysize << std::to_string( MEM_TotalPages());

		if ((errclose=zos.close()) != ZIP_OK) { save_err = true; goto done; }
	}
	{
		zip_fileinfo zi; zipSetCurrentTime(zi);
		if ((errclose=zipOutOpenFile(zf,"Memory_Size_4GB",zi,compresssaveparts)) != ZIP_OK) { save_err = true; goto done; }
		zip_ostreambuf zos(zf,compresssaveparts); std::ostream memorysize(&zos);

		memorysize << std::to_string( MEM_TotalPagesAt4GB());

		if ((errclose=zos.close()) != ZIP_OK) { save_err = true; goto done; }
	}
	{
		zip_fileinfo zi; zipSetCurrentTime(zi);
		if ((errclose=zipOutOpenFile(zf,"Machine_Type",zi,compresssaveparts)) != ZIP_OK) { save_err = true; goto done; }
		zip_ostreambuf zos(zf,compresssaveparts); std::ostream machinetype(&zos);

		machinetype << getType();

		if ((errclose=zos.close()) != ZIP_OK) { save_err = true; goto done; }
	}
	{
		zip_fileinfo zi; zipSetCurrentTime(zi);
		if ((errclose=zipOutOpenFile(zf,"Callback_Encoding",zi,compresssaveparts)) != ZIP_OK) { save_err = true; goto done; }
		zip_ostreambuf zos(zf,compresssaveparts); std::ostream callbackencoding(&zos);

		callbackencoding << CallbackEncodingName(CALLBACK_Int3Prefix);

		if ((errclose=zos.close()) != ZIP_OK) { save_err = true; goto done; }
	}
	if (cpu_long.active) {
		/* the guest runs in 64-bit mode, which not every session can continue (see load()) */
		zip_fileinfo zi; zipSetCurrentTime(zi);
		if ((errclose=zipOutOpenFile(zf,"CPU_Long_Mode",zi,compresssaveparts)) != ZIP_OK) { save_err = true; goto done; }
		zip_ostreambuf zos(zf,compresssaveparts); std::ostream longmode(&zos);

		longmode << (CPU_IsCoreI7() ? "core_i7" : "opteron");

		if ((errclose=zos.close()) != ZIP_OK) { save_err = true; goto done; }
	}
	{
		zip_fileinfo zi; zipSetCurrentTime(zi);
		if ((errclose=zipOutOpenFile(zf,"Time_Stamp",zi,compresssaveparts)) != ZIP_OK) { save_err = true; goto done; }
		zip_ostreambuf zos(zf,compresssaveparts); std::ostream timestamp(&zos);

		timestamp << getTime(true);

		if ((errclose=zos.close()) != ZIP_OK) { save_err = true; goto done; }
	}
	{
		zip_fileinfo zi; zipSetCurrentTime(zi);
		if ((errclose=zipOutOpenFile(zf,"Save_Remark",zi,compresssaveparts)) != ZIP_OK) { save_err = true; goto done; }
		zip_ostreambuf zos(zf,compresssaveparts); std::ostream saveremark(&zos);

		saveremark << std::string(save_remark);

		if ((errclose=zos.close()) != ZIP_OK) { save_err = true; goto done; }
	}
	{
		zip_fileinfo zi; zipSetCurrentTime(zi);
		if ((errclose=zipOutOpenFile(zf,"Disk_Images",zi,compresssaveparts)) != ZIP_OK) { save_err = true; goto done; }
		zip_ostreambuf zos(zf,compresssaveparts); std::ostream diskimages(&zos);

		DiskImages_Save(diskimages);

		if ((errclose=zos.close()) != ZIP_OK) { save_err = true; goto done; }
	}
	for (CompEntry::iterator i = components.begin(); i != components.end(); ++i) {
		zip_fileinfo zi; zipSetCurrentTime(zi);
		if ((errclose=zipOutOpenFile(zf,i->first.c_str(),zi,compresssaveparts)) != ZIP_OK) { save_err = true; goto done; }
		zip_ostreambuf zos(zf,compresssaveparts); std::ostream ss(&zos);

		i->second.comp.getBytes(ss);

		if ((errclose=zos.close()) != ZIP_OK) { save_err = true; goto done; }
	}

done:
	if (zf != NULL) {
		errclose = zipClose(zf,NULL);
		if (errclose != ZIP_OK) save_err = true;
	}

	if (!dos_kernel_disabled) flagged_backup((char *)save.c_str());

	if (save_err)
		notifyError(MSG_Get("SAVE_FAILED"));
	else
		LOG_MSG("[%s]: Saved. (Slot %d)", getTime().c_str(), (int)slot+1);
	return !save_err;
}

void savestatecorrupt(const char* part) {
	LOG_MSG("Save state corrupted! Program in inconsistent state! - %s", part);
	systemmessagebox("Error", MSG_Get("SAVE_CORRUPTED"),"ok","error", 1);
}

/* dos_files.cpp */
void DiskImages_Forget(void);
std::string DiskImages_Check(std::istream &stream, bool &guest);

bool confres=false;
std::string loadstate_detail_saved;
std::string loadstate_detail_current;
bool loadstateconfirm(int ind) {
	if (ind<0||ind>5) return false;
	if (unattended_save_state) return false;
	confres=true;
	GUI_Shortcut(ind==5?45:23+ind);
	bool ret=confres;
	confres=false;
	return ret;
}

/* true while the components of a state are loaded. The CPU comes before the memory, so the guest's memory cannot be
 * used through the page tables then: a page fault would run the guest in the middle of the load. */
static bool savestate_loading = false;

bool SaveState_IsLoading(void) {
	return savestate_loading;
}

/* DOSBox-X's own DOS is gone once another system was booted. A state of it is loaded by its first shell after a reset,
 * which brings it back. All questions are asked before the reset. */
static struct {
	bool reset, load; /* to do: the reset, then the loading */
	size_t slot;
	bool use_file, unattended;
	std::string file;
} after_reset;

static void load_after_reset(void) {
	if (!after_reset.load) return;
	after_reset.load = false;
	struct Restore { /* the menu's own settings, however this ends */
		const bool unattended = unattended_save_state, use_file = use_save_file, force = force_load_state;
		const std::string name = savefilename;
		~Restore() { unattended_save_state = unattended; use_save_file = use_file; force_load_state = force; savefilename = name; }
	} restore;
	unattended_save_state = after_reset.unattended;
	use_save_file = after_reset.use_file;
	savefilename = after_reset.file;
	force_load_state = true;
	try {
		if (!SaveState::instance().load(after_reset.slot)) LOG_MSG("Save state: not loaded after the reset");
#if defined(USE_TTF)
		else if (ttf.inUse) resetFontSize();
#endif
	}
	catch (const SaveState::Error& err) {
		notifyError(err);
	}
}

static void reset_for_load(void) {
	if (!after_reset.reset) return;
	after_reset.reset = false;
	LOG_MSG("Save state: resetting the machine, the state is one of DOSBox-X's own DOS");
	ResetForLoadState();
}

/* for the debugger: the state is not loaded yet */
bool SaveState_LoadsAfterReset(void) {
	return after_reset.reset;
}

/* for the first shell: true if it has to go to its prompt at once, where the state is loaded */
bool SaveState_LoadAfterReset(void) {
	after_reset.reset = false;
	if (!after_reset.load) return false;
	DOSBOX_QueueSettled(load_after_reset);
	return true;
}

bool SaveState::load(size_t slot) const { //throw (Error)
	struct LoadingFlag {
		LoadingFlag() { savestate_loading = true; }
		~LoadingFlag() { savestate_loading = false; }
	} loading_flag;

	//	if (isEmpty(slot)) return;
	CPU_SyncState(); /* the loaded state replaces DOSBox-X's copy, which then counts */
	bool load_err=false,reset=false;
	const bool at_prompt=DOS_PromptWaits();
	after_reset.reset=after_reset.load=false;
#ifdef C_SDL2
        SDL_PauseAudioDevice(SDL2_AudioDevice, 0);
#else
        SDL_PauseAudio(0);
#endif
	std::string path;
	int err;
	bool Get_Custom_SaveDir(std::string& savedir);
	if(!Get_Custom_SaveDir(path)) {
        path = working_dir + CROSS_FILESPLIT + "save";
    }
    path += CROSS_FILESPLIT;

	std::string temp;
	temp = path;
	std::stringstream slotname;
	slotname << slot+1;
	std::string save=use_save_file&&savefilename.size()?savefilename:temp+slotname.str()+".sav";
	std::ifstream check_slot;
	check_slot.open(save.c_str(), std::ifstream::in);
	if(check_slot.fail()) {
		LOG_MSG("No saved slot - %d (%s)",(int)slot+1,save.c_str());
		notifyError(use_save_file&&savefilename.size()?"The selected save file is currently empty.":"The selected save slot is an empty slot.", false);
		load_err=true;
		return false;
	}
	check_slot.close();
    LOG_MSG("Loading state from slot: %d (%s)", (int)slot + 1, save.c_str());

	unz_file_info64 file_info;
	unzFile zf;
	{
		zlib_filefunc64_def ffunc;
#ifdef USEWIN32IOAPI
		fill_win32_filefunc64A(&ffunc);
#else
		fill_fopen64_filefunc(&ffunc);
#endif
		zf = unzOpen2_64(save.c_str(),&ffunc);
	}
	if (zf == NULL) { load_err=true; goto done; }

	{
		if ((err=unzLocateFile(zf,"DOSBox-X_Version",1/*case sensitive*/)) != UNZ_OK) { load_err=true; goto done; }
		if ((err=unzGetCurrentFileInfo64(zf,&file_info,NULL,0,NULL,0,NULL,0)) != UNZ_OK) { load_err=true; goto done; }
		if ((err=unzOpenCurrentFile(zf)) != UNZ_OK) { load_err=true; goto done; }
		zip_istreambuf zis(zf);

		char buffer[4096];
		std::streamsize sz = zis.xsgetn((zip_istreambuf::char_type*)buffer,sizeof(buffer)-1); buffer[sz] = 0;

		char *p;
		if (strstr(buffer, "\nNo compression") != NULL) {
			/* 2025/01/12: Removal of this string is required to match version string below even if now ignored */
			p=strrchr(buffer, '\n');
			if (p!=NULL) *p=0;
		}
		p=strrchr(buffer, '\n'); /* Remove i.e. "Linux" */
		if (p!=NULL) *p=0;
		std::string emulatorversion = std::string("DOSBox-X ") + VERSION + std::string(" (") + SDL_STRING + std::string(")");
		if (strcasecmp(buffer,emulatorversion.c_str())) {
			loadstate_detail_saved = strlen(buffer) ? std::string(buffer) : std::string("(none)");
			loadstate_detail_current = emulatorversion;
			if(!force_load_state&&!loadstateconfirm(0)) {
				LOG_MSG("Aborted. Check your DOSBox-X version: %s",buffer);
				load_err=true;
				goto done;
			}
		}

		if ((err=zis.close()) != ZIP_OK) { load_err=true; goto done; }
	}

	{
		if ((err=unzLocateFile(zf,"Program_Name",1/*case sensitive*/)) != UNZ_OK) { load_err=true; goto done; }
		if ((err=unzGetCurrentFileInfo64(zf,&file_info,NULL,0,NULL,0,NULL,0)) != UNZ_OK) { load_err=true; goto done; }
		if ((err=unzOpenCurrentFile(zf)) != UNZ_OK) { load_err=true; goto done; }
		zip_istreambuf zis(zf);

		char buffer[4096];
		size_t length = (size_t)zis.xsgetn((zip_istreambuf::char_type*)buffer,sizeof(buffer)-1); buffer[length] = 0;

		if (!length||(size_t)length!=RunningProgram.size()||strncmp(buffer,RunningProgram.c_str(),length)) {
			buffer[length]='\0';
			loadstate_detail_saved = length ? std::string(buffer) : std::string("(none)");
			loadstate_detail_current = RunningProgram.empty() ? std::string("(none)") : RunningProgram;
			if(!force_load_state&&!loadstateconfirm(1)) {
				LOG_MSG("Aborted. Check your program name: %s",buffer);
				load_err=true;
				goto done;
			}
			if (length<9) {
				static char pname[9];
				if (length) {
					strncpy(pname,buffer,length);
					pname[length]=0;
				} else
					strcpy(pname, "DOSBOX-X");
				RunningProgram=pname;
				void GFX_SetTitle(int32_t cycles, int frameskip, Bits timing, bool paused);
				GFX_SetTitle(-1,-1,-1,false);
			}
		}

		if ((err=zis.close()) != ZIP_OK) { load_err=true; goto done; }
	}

	{
		/* pages below and above 4GB, states saved before there was the second entry have none above */
		unsigned long long saved_pages[2] = {0,0};
		const unsigned long long current_pages[2] = {MEM_TotalPages(),MEM_TotalPagesAt4GB()};
		static const char * const entries[2] = {"Memory_Size","Memory_Size_4GB"};

		for (unsigned int i=0;i < 2;i++) {
			if ((err=unzLocateFile(zf,entries[i],1/*case sensitive*/)) != UNZ_OK) {
				if (i == 1) break;
				load_err=true; goto done;
			}
			if ((err=unzGetCurrentFileInfo64(zf,&file_info,NULL,0,NULL,0,NULL,0)) != UNZ_OK) { load_err=true; goto done; }
			if ((err=unzOpenCurrentFile(zf)) != UNZ_OK) { load_err=true; goto done; }
			zip_istreambuf zis(zf);

			char buffer[64];
			size_t length = (size_t)zis.xsgetn((zip_istreambuf::char_type*)buffer,sizeof(buffer)-1); buffer[length] = 0;
			saved_pages[i] = strtoull(buffer,NULL,10);

			if ((err=zis.close()) != ZIP_OK) { load_err=true; goto done; }
		}

		if (saved_pages[0] != current_pages[0] || saved_pages[1] != current_pages[1]) {
			loadstate_detail_saved = std::to_string((saved_pages[0]+saved_pages[1])/256u) + " MB";
			loadstate_detail_current = std::to_string((current_pages[0]+current_pages[1])/256u) + " MB";
			/* The saved memory would not fit into the memory of this session, so this is refused even if loading is forced. */
			if (saved_pages[0] > current_pages[0] || saved_pages[1] > current_pages[1]) {
				notifyError("This state cannot be loaded. It was saved with " + loadstate_detail_saved + " of memory, more than the " +
					loadstate_detail_current + " of this session. Set \"memsize\" in the [dosbox] section to the size of the state, "
					"restart DOSBox-X, then load the state again.");
				load_err=true;
				goto done;
			}
			if(!force_load_state&&!loadstateconfirm(2)) {
				LOG_MSG("Aborted. Check your memory size: %s", loadstate_detail_saved.c_str());
				load_err=true;
				goto done;
			}
		}
	}

	{
		if ((err=unzLocateFile(zf,"Machine_Type",1/*case sensitive*/)) != UNZ_OK) { load_err=true; goto done; }
		if ((err=unzGetCurrentFileInfo64(zf,&file_info,NULL,0,NULL,0,NULL,0)) != UNZ_OK) { load_err=true; goto done; }
		if ((err=unzOpenCurrentFile(zf)) != UNZ_OK) { load_err=true; goto done; }
		zip_istreambuf zis(zf);

		char buffer[4096];
		size_t length = (size_t)zis.xsgetn((zip_istreambuf::char_type*)buffer,sizeof(buffer)-1); buffer[length] = 0;

		char str[20];
		strcpy(str, getType().c_str());
		if(!length||(size_t)length!=strlen(str)||strncmp(buffer,str,length)) {
			buffer[length]='\0';
			loadstate_detail_saved = length ? std::string(buffer) : std::string("(none)");
			loadstate_detail_current = std::string(str);
			if(!force_load_state&&!loadstateconfirm(3)) {
				LOG_MSG("Aborted. Check your machine type: %s",buffer);
				load_err=true;
				goto done;
			}
		}

		if ((err=zis.close()) != ZIP_OK) { load_err=true; goto done; }
	}

	{
		/* The callback instructions are in the saved memory, and the CPU core of this session
		 * cannot run the other encoding, so a mismatch is refused even if loading is forced. */
		std::string saved_encoding = CallbackEncodingName(false);
		if (unzLocateFile(zf,"Callback_Encoding",1/*case sensitive*/) == UNZ_OK) {
			if ((err=unzGetCurrentFileInfo64(zf,&file_info,NULL,0,NULL,0,NULL,0)) != UNZ_OK) { load_err=true; goto done; }
			if ((err=unzOpenCurrentFile(zf)) != UNZ_OK) { load_err=true; goto done; }
			zip_istreambuf zis(zf);

			char buffer[64];
			size_t length = (size_t)zis.xsgetn((zip_istreambuf::char_type*)buffer,sizeof(buffer)-1); buffer[length] = 0;
			saved_encoding = buffer;

			if ((err=zis.close()) != ZIP_OK) { load_err=true; goto done; }
		}

		const std::string current_encoding = CallbackEncodingName(CALLBACK_Int3Prefix);
		if (saved_encoding != current_encoding) {
			notifyError("This state cannot be loaded. It was saved with the DOSBox-X callback instructions in guest memory "
				"encoded as " + saved_encoding + ", but this session encodes them as " + current_encoding + ". "
				"The INT3+FE38 encoding is the one used with the KVM CPU core. Loading the state would leave callback "
				"instructions that this session cannot execute, so the emulated machine would crash.\n\n"
				"Set \"callback int3 prefix\" in the [cpu] section to " + std::string(saved_encoding == "INT3+FE38" ? "true" : "false") + ", "
				"restart DOSBox-X, then load the state again.");
			load_err=true;
			goto done;
		}
	}

	/* Only cputype=opteron and core_i7 have the 64-bit mode of the CPU: refused elsewhere, even if loading is forced. And
	 * with the other one of the two: they have their own model specific registers, among them those of SYSCALL */
	if (unzLocateFile(zf,"CPU_Long_Mode",1/*case sensitive*/) == UNZ_OK) {
		if ((err=unzGetCurrentFileInfo64(zf,&file_info,NULL,0,NULL,0,NULL,0)) != UNZ_OK) { load_err=true; goto done; }
		if ((err=unzOpenCurrentFile(zf)) != UNZ_OK) { load_err=true; goto done; }
		zip_istreambuf zis(zf);

		char buffer[64];
		size_t length = (size_t)zis.xsgetn((zip_istreambuf::char_type*)buffer,sizeof(buffer)-1); buffer[length] = 0;
		std::string saved_type = buffer;
		if (saved_type == "1") saved_type = "opteron"; /* before there was core_i7 */

		if ((err=zis.close()) != ZIP_OK) { load_err=true; goto done; }

		if (!CPU_HasLongMode || saved_type != (CPU_IsCoreI7() ? "core_i7" : "opteron")) {
			notifyError("This state cannot be loaded. The guest was in the 64-bit mode of the CPU when it was saved, with "
				"cputype=" + saved_type + ".\n\nSet \"cputype\" to \"" + saved_type + "\" in the [cpu] section, restart DOSBox-X, "
				"then load the state again.");
			load_err=true;
			goto done;
		}
	}

	/* the last question: nothing has been changed yet */
	DiskImages_Forget();
	if (unzLocateFile(zf,"Disk_Images",1/*case sensitive*/) == UNZ_OK) {
		if ((err=unzGetCurrentFileInfo64(zf,&file_info,NULL,0,NULL,0,NULL,0)) != UNZ_OK) { load_err=true; goto done; }
		if ((err=unzOpenCurrentFile(zf)) != UNZ_OK) { load_err=true; goto done; }
		zip_istreambuf zis(zf); std::istream ss(&zis);

		bool guest = false;
		const std::string problems = DiskImages_Check(ss,guest);

		if ((err=zis.close()) != ZIP_OK) { load_err=true; goto done; }

		reset = dos_kernel_disabled && !guest;

		if (!problems.empty()) {
			LOG_MSG("The hard disk images are not as they were when the state was saved:\n%s",problems.c_str());
			/* DOSBox-X's own DOS reads the disk again, and programs save files all the time: no question there */
			loadstate_detail_saved = problems;
			if (guest && !force_load_state && !loadstateconfirm(5)) {
				LOG_MSG("Aborted. The guest system would damage the file system on the disk");
				load_err=true;
				goto done;
			}
		}
	}

	/* saved in the middle of a call that DOSBox-X runs, and there is none now: the program would end at once */
	if (!DOSBOX_InNestedCall() && !force_load_state && unzLocateFile(zf,"NestedCall",1) == UNZ_OK) {
		uint8_t nested = 0;
		if ((err=unzOpenCurrentFile(zf)) != UNZ_OK) { load_err=true; goto done; }
		if (unzReadCurrentFile(zf,&nested,1) != 1) nested = 0;
		unzCloseCurrentFile(zf);
		if (nested != 0) {
			LOG_MSG("Save state: not loaded. It was saved in the middle of a DOS or BIOS call that DOSBox-X runs, and can only be "
				"loaded while the program is in the same call.");
			load_err=true;
			goto done;
		}
	}

	if (reset) {
		after_reset.slot = slot;
		after_reset.use_file = use_save_file;
		after_reset.file = savefilename;
		after_reset.unattended = unattended_save_state;
		after_reset.reset = after_reset.load = true;
		unzClose(zf);
		DOSBOX_QueueSettled(reset_for_load);
		return true;
	}

	for (CompEntry::const_iterator i = components.begin(); i != components.end(); ++i) {
		if ((err=unzLocateFile(zf,i->first.c_str(),1/*case sensitive*/)) != UNZ_OK) {
			if (i->second.comp.optional()) { /* saved before the component existed */
				i->second.comp.missing();
				continue;
			}
			load_err=true; goto done;
		}
		if ((err=unzGetCurrentFileInfo64(zf,&file_info,NULL,0,NULL,0,NULL,0)) != UNZ_OK) { load_err=true; goto done; }
		if ((err=unzOpenCurrentFile(zf)) != UNZ_OK) { load_err=true; goto done; }
		zip_istreambuf zis(zf); std::istream ss(&zis);

		i->second.comp.setBytes(ss);

		if ((err=zis.close()) != ZIP_OK) { load_err=true; goto done; }
	}

done:
	if (zf != NULL) {
		err = unzClose(zf);
		if (err != UNZ_OK) load_err = true;
	}

	if (!dos_kernel_disabled) flagged_restore((char *)save.c_str());
	if (!load_err) nested_call_loaded(at_prompt);
	if (!load_err) LOG_MSG("[%s]: Loaded. (Slot %d)", getTime().c_str(), (int)slot+1);
	return !load_err;
}

/* the state that was saved last can only be loaded in the same call, see above */
bool SaveState_SavedNested(void) {
	return saving_nested && DOSBOX_ProgramRuns();
}

bool SaveState_Unattended(bool load, size_t slot, const std::string &file) {
	/* the menu's own settings are put back however this ends, an exception included */
	struct Restore {
		const bool unattended = unattended_save_state, use_file = use_save_file;
		const std::string name = savefilename;
		~Restore() { unattended_save_state = unattended; use_save_file = use_file; savefilename = name; }
	} restore;
	use_save_file = !file.empty();
	if (!file.empty()) savefilename = file;
	unattended_save_state = true;
	bool ok = false;
	try {
		ok = load ? SaveState::instance().load(slot) : SaveState::instance().save(slot);
	}
	catch (const SaveState::Error& err) {
		LOG_MSG("%s", err.c_str());
	}
	if (ok && !load && file.empty()) refresh_slots();
#if defined(USE_TTF)
	if (ok && load && ttf.inUse) resetFontSize();
#endif
	return ok;
}

bool SaveState::isEmpty(size_t slot) const {
	if (slot >= SLOT_COUNT*MAX_PAGE) return true;
	std::string path;
	bool Get_Custom_SaveDir(std::string& savedir);
	if(Get_Custom_SaveDir(path)) {
		path+=CROSS_FILESPLIT;
	} else {
		extern std::string capturedir;
		const size_t last_slash_idx = capturedir.find_last_of("\\/");
		if (std::string::npos != last_slash_idx) {
			path = capturedir.substr(0, last_slash_idx);
		} else {
			path = ".";
		}
		path += CROSS_FILESPLIT;
		path +="save";
		path += CROSS_FILESPLIT;
	}
	std::string temp;
	temp = path;
	std::stringstream slotname;
	slotname << slot+1;
	std::string save=temp+slotname.str()+".sav";
	std::ifstream check_slot;
	check_slot.open(save.c_str(), std::ifstream::in);
	return check_slot.fail();
}

void SaveState::removeState(size_t slot) const {
	if (slot >= SLOT_COUNT*MAX_PAGE) return;
	std::string path;
	bool Get_Custom_SaveDir(std::string& savedir);
	if(Get_Custom_SaveDir(path)) {
		path+=CROSS_FILESPLIT;
	} else {
		extern std::string capturedir;
		const size_t last_slash_idx = capturedir.find_last_of("\\/");
		if (std::string::npos != last_slash_idx) {
			path = capturedir.substr(0, last_slash_idx);
		} else {
			path = ".";
		}
		path += CROSS_FILESPLIT;
		path +="save";
		path += CROSS_FILESPLIT;
	}
	std::string temp;
	temp = path;
	std::stringstream slotname;
	slotname << slot+1;
	std::string save=temp+slotname.str()+".sav";
	std::ifstream check_slot;
	check_slot.open(save.c_str(), std::ifstream::in);
	if(check_slot.fail()) {
		LOG_MSG("No saved slot - %d (%s)",(int)slot+1,save.c_str());
		notifyError("The selected save slot is an empty slot.", false);
		return;
	}
	if (loadstateconfirm(4)) {
		check_slot.close();
		remove(save.c_str());
		check_slot.open(save.c_str(), std::ifstream::in);
		if (!check_slot.fail()) notifyError("Failed to remove the state in the save slot.");
		if (page!=GetGameState()/SaveState::SLOT_COUNT)
			SetGameState((int)slot);
		else
			refresh_slots();
	}
}

std::string SaveState::getName(size_t slot, bool nl) const {
	if (slot >= SLOT_COUNT*MAX_PAGE) return "["+std::string(MSG_Get("EMPTY_SLOT"))+"]";
	std::string path;
	bool Get_Custom_SaveDir(std::string& savedir);
	if(Get_Custom_SaveDir(path)) {
		path+=CROSS_FILESPLIT;
	} else {
		extern std::string capturedir;
		const size_t last_slash_idx = capturedir.find_last_of("\\/");
		if (std::string::npos != last_slash_idx) {
			path = capturedir.substr(0, last_slash_idx);
		} else {
			path = ".";
		}
		path += CROSS_FILESPLIT;
		path +="save";
		path += CROSS_FILESPLIT;
	}
	std::string temp;
	temp = path;
	std::stringstream slotname;
	slotname << slot+1;
	std::string save=nl&&use_save_file&&savefilename.size()?savefilename:temp+slotname.str()+".sav";
	std::ifstream check_slot;
	check_slot.open(save.c_str(), std::ifstream::in);
	if (check_slot.fail()) return nl?"(Empty state)":"["+std::string(MSG_Get("EMPTY_SLOT"))+"]";
	check_slot.close();

	unzFile zf;
	{
		zlib_filefunc64_def ffunc;
#ifdef USEWIN32IOAPI
		fill_win32_filefunc64A(&ffunc);
#else
		fill_fopen64_filefunc(&ffunc);
#endif
		zf = unzOpen2_64(save.c_str(),&ffunc);
	}
	if (zf == NULL) return "(Error slot)";

	int err;
	std::string ret;
	char buffer1[4096];
	unz_file_info64 file_info;

	if (	(err=unzLocateFile(zf,"Program_Name",1/*case sensitive*/)) == UNZ_OK &&
		(err=unzGetCurrentFileInfo64(zf,&file_info,NULL,0,NULL,0,NULL,0)) == UNZ_OK) {
		if ((err=unzOpenCurrentFile(zf)) == UNZ_OK) {
			zip_istreambuf zis(zf);
			size_t length = (size_t)zis.xsgetn((zip_istreambuf::char_type*)buffer1,sizeof(buffer1)-1); buffer1[length] = 0;
			zis.close();
			ret += nl?"Program: "+(!strlen(buffer1)?"-":std::string(buffer1))+"\n":"[Program: "+std::string(buffer1)+"]";
		}
	}

	if (	(err=unzLocateFile(zf,"Time_Stamp",1/*case sensitive*/)) == UNZ_OK &&
		(err=unzGetCurrentFileInfo64(zf,&file_info,NULL,0,NULL,0,NULL,0)) == UNZ_OK) {
		if ((err=unzOpenCurrentFile(zf)) == UNZ_OK) {
			zip_istreambuf zis(zf);
			size_t length = (size_t)zis.xsgetn((zip_istreambuf::char_type*)buffer1,sizeof(buffer1)-1); buffer1[length] = 0;
			zis.close();
			ret += nl?"Timestamp: "+(!strlen(buffer1)?"-":std::string(buffer1))+"\n":" ("+std::string(buffer1)+")";
		}
	}

	if (	(err=unzLocateFile(zf,"Save_Remark",1/*case sensitive*/)) == UNZ_OK &&
		(err=unzGetCurrentFileInfo64(zf,&file_info,NULL,0,NULL,0,NULL,0)) == UNZ_OK) {
		if ((err=unzOpenCurrentFile(zf)) == UNZ_OK) {
			zip_istreambuf zis(zf);
			size_t length = (size_t)zis.xsgetn((zip_istreambuf::char_type*)buffer1,sizeof(buffer1)-1); buffer1[length] = 0;
			zis.close();
			if (length != 0) ret += nl?"Remark: "+(!strlen(buffer1)?"-":std::string(buffer1))+"\n":" - "+std::string(buffer1);
		}
	}
    unzClose(zf);
	return ret;
}
