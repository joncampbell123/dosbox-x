/* APWIN: Win32 test of Ensoniq's Windows 95 AudioPCI driver (eapci95.drv/eapci.vxd), for DOSBox-X's
 * [audiopci] type=es1370; w95test.py installs the driver in a copy of a Windows 95 disk image and runs this
 * through WIN.INI run=.
 *
 *   - lists the waveOut, midiOut and mixer devices (the driver gives "AudioPCI Wave Out", "AudioPCI MIDI
 *     Synth", "AudioPCI MIDI Out")
 *   - plays 2 s of 16 bit stereo at 22050 Hz, 440 Hz left and 880 Hz right, and waits for WHDR_DONE
 *   - plays a piano A4 (note 69) for 1.5 s on MIDI device 0 (the wavetable synthesizer)
 *   - each playback is captured to its own WAV file through the DOSBox-X integration device (port 28h)
 *   - writes C:\APWIN.LOG (END on the last line) and shuts Windows down
 *
 * Build (Open Watcom): wcl386 -bt=nt -l=nt_win apwin.c winmm.lib */
#include <windows.h>
#include <mmsystem.h>
#include <stdio.h>
#include <math.h>
static HANDLE lg;
static void L(const char *fmt,...) { char b[512]; DWORD w; va_list ap; va_start(ap,fmt); wvsprintf(b,fmt,ap); va_end(ap); WriteFile(lg,b,lstrlen(b),&w,NULL); FlushFileBuffers(lg); }
void outb(unsigned short p,unsigned char v);
#pragma aux outb = "out dx,al" parm [dx] [al]
static void ig_write(unsigned long reg,unsigned long val){ int i; outb(0x2A,0); for(i=0;i<4;i++) outb(0x28,(unsigned char)(reg>>(i*8))); for(i=0;i<4;i++) outb(0x29,(unsigned char)(val>>(i*8))); }
#define RATE 22050
#define FRAMES (RATE*2)
static short buf[FRAMES*2];
int WINAPI WinMain(HINSTANCE h,HINSTANCE p,LPSTR c,int s) {
	UINT n,i; WAVEOUTCAPS caps; MIDIOUTCAPS mc; HWAVEOUT wo; WAVEFORMATEX wf; WAVEHDR hdr; MMRESULT r; DWORD t;
	lg=CreateFile("C:\\APWIN.LOG",GENERIC_WRITE,FILE_SHARE_READ,NULL,CREATE_ALWAYS,0,NULL);
	n=waveOutGetNumDevs(); L("waveOut devices: %u\r\n",n);
	for(i=0;i<n;i++){ waveOutGetDevCaps(i,&caps,sizeof(caps)); L("  %u: %s (MID %u PID %u)\r\n",i,caps.szPname,caps.wMid,caps.wPid); }
	n=midiOutGetNumDevs(); L("midiOut devices: %u\r\n",n);
	for(i=0;i<n;i++){ midiOutGetDevCaps(i,&mc,sizeof(mc)); L("  %u: %s\r\n",i,mc.szPname); }
	L("mixer devices: %u\r\n",mixerGetNumDevs());
	for(i=0;i<FRAMES;i++){ buf[i*2]=(short)(12000*sin(2*3.14159265*440.0*i/RATE)); buf[i*2+1]=(short)(12000*sin(2*3.14159265*880.0*i/RATE)); }
	wf.wFormatTag=WAVE_FORMAT_PCM; wf.nChannels=2; wf.nSamplesPerSec=RATE; wf.wBitsPerSample=16; wf.nBlockAlign=4; wf.nAvgBytesPerSec=RATE*4; wf.cbSize=0;
	r=waveOutOpen(&wo,WAVE_MAPPER,&wf,0,0,CALLBACK_NULL); L("waveOutOpen: %u\r\n",r);
	if(r==0){
		memset(&hdr,0,sizeof(hdr)); hdr.lpData=(LPSTR)buf; hdr.dwBufferLength=sizeof(buf);
		waveOutPrepareHeader(wo,&hdr,sizeof(hdr));
		ig_write(0x00C54010UL,4);
		r=waveOutWrite(wo,&hdr,sizeof(hdr)); L("waveOutWrite: %u\r\n",r);
		t=GetTickCount(); while(!(hdr.dwFlags&WHDR_DONE) && GetTickCount()-t<10000) Sleep(50);
		L("done flag %u after %u ms\r\n",(hdr.dwFlags&WHDR_DONE)?1:0,GetTickCount()-t);
		Sleep(300);
		ig_write(0x00C54010UL,4);
		waveOutUnprepareHeader(wo,&hdr,sizeof(hdr)); waveOutClose(wo);
	}
	{
		HMIDIOUT mo; r=midiOutOpen(&mo,0,0,0,CALLBACK_NULL); L("midiOutOpen synth: %u\r\n",r);
		if(r==0){
			Sleep(500);
			ig_write(0x00C54010UL,4);
			midiOutShortMsg(mo,0x000000C0); midiOutShortMsg(mo,0x00644590); Sleep(1500);
			midiOutShortMsg(mo,0x00004580); Sleep(500);
			ig_write(0x00C54010UL,4);
			midiOutClose(mo);
		}
	}
	L("END\r\n"); CloseHandle(lg);
	ExitWindowsEx(EWX_SHUTDOWN|EWX_FORCE,0);
	return 0;
}
