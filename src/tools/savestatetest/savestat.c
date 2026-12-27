/* Program for savestatetest.py, see README.md. Build: wcl -bt=dos -ml savestat.c
 * The time that delay() reads comes from INT 21h AH=2Ch, for which the DOS kernel of DOSBox-X runs INT 1Ah in an
 * emulation loop of its own. */
#include <conio.h>
#include <dos.h>

static void mark(const char *name) {
	int handle;
	if (_dos_creat(name,0,&handle) == 0) _dos_close(handle);
}

int main(int argc,char **argv) {
	if (argc > 1 && argv[1][0] == 'w') { /* wait for a state to be loaded */
		mark("WAIT.NOW");
		delay(10000);
		return 1;
	}
	if (argc > 1 && argv[1][0] == 'k') { /* wait for a key that does not come */
		mark("SAVE.NOW");
		getch();
		return 1;
	}
	mark("SAVE.NOW");
	delay(1000);
	mark("LOAD.NOW");
	delay(1500);
	mark("END.NOW");
	return 0;
}
