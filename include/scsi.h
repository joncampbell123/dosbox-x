/*
 * SCSI host adapter emulation
 *
 * The host adapters are in scsi.cpp. The CD-ROM drives on the SCSI bus are the drives of ide.cpp: ATAPI is the SCSI
 * command set in IDE packets, so the same drive executes the commands of both. The hard disks are there too: the disk
 * image, mechanics and timing of the IDE disk, with SCSI commands. A SCSI bus is a number of internal IDE controllers
 * without registers, whose drives report to the host adapter and not to an IDE interrupt.
 */

#ifndef DOSBOX_SCSI_H
#define DOSBOX_SCSI_H

#include <stddef.h>
#include <stdint.h>
#include <string>

#include "ide.h"

#define SCSI_MAX_TARGETS	8

/* The place of a SCSI ID in the IDE drive functions (IDE_CDROM_Attach() and so on): the controllers after the IDE ones,
 * two drives each */
#define IDE_SCSI_CONTROLLERS	(SCSI_MAX_TARGETS / 2)
#define IDE_SCSI_INDEX(id)	((signed char)(MAX_IDE_CONTROLLERS + ((id) >> 1)))
#define IDE_SCSI_SLAVE(id)	(((id) & 1) != 0)

/* scsi.cpp: is there a host adapter that a drive can be attached to, and is this ID one it can have */
bool SCSI_AdapterPresent(void);
bool SCSI_ValidDriveID(int id);
/* parse the ID of IMGMOUNT ("3"), -1 if it is not one */
int SCSI_ParseID(const std::string &s);

/* ------------------------------------------------------------------------------------------
 * aspi.cpp: the ASPI manager of the DOSBox-X DOS kernel
 * ------------------------------------------------------------------------------------------ */

void ASPI_Init(void);
void ASPI_Setup(void);		/* when the DOS kernel starts */
/* Windows 3.x starts (INT 2Fh AX=1605h). In enhanced mode this adds VASPID.386 to the list of virtual device drivers in ES:BX */
void ASPI_WindowsStart(bool enhanced);

/* what a drive waits for (IDE_SCSI_Phase()) */
enum class SCSIPhase {
	Busy,		/* it works on the command */
	DataIn,		/* data for the host are in the buffer */
	DataOut,	/* it wants the buffer filled */
	Status		/* the command is done */
};

/* ------------------------------------------------------------------------------------------
 * scsi.cpp: the bus of the emulated card without its registers, for the ASPI manager. The card must exist, except for
 * SCSI_DirectAttach(), SCSI_DirectDetach() and SCSI_DirectCard().
 * ------------------------------------------------------------------------------------------ */

#define SCSI_DIRECT_COMMAND_MS	0.05	/* from the drive to the host */

class SCSIDirectUser {
public:
	virtual ~SCSIDirectUser() {}
	/* the drive goes on with the command, or the time of SCSI_DirectSchedule() is over */
	virtual void Event(unsigned int id) = 0;
};

struct SCSIDirectCard {
	uint16_t	base = 0;
	uint8_t		irq = 0;
	uint8_t		id = 7;			/* its own SCSI ID */
	const char	*name = "";
};

bool SCSI_DirectAttach(SCSIDirectUser *user);
void SCSI_DirectDetach(void);
SCSIDirectCard SCSI_DirectCard(void);
void SCSI_DirectSchedule(unsigned int id,double ms);
/* true: the answer is there already. False: Event() comes */
bool SCSI_DirectCommand(unsigned int id,unsigned int lun,const uint8_t cdb[12]);
SCSIPhase SCSI_DirectPhase(unsigned int id,uint8_t *&buffer,size_t &len);
void SCSI_DirectDataDone(unsigned int id);
uint8_t SCSI_DirectEnd(unsigned int id);	/* in the status phase: the status, and the target is free again */
size_t SCSI_DirectSense(unsigned int id,uint8_t *p,size_t len);
void SCSI_DirectAbort(unsigned int id);
void SCSI_DirectReset(unsigned int id);
void SCSI_DirectIRQ(bool level);		/* the interrupt of the card */
uint8_t SCSI_DirectTargets(void);		/* for save states */
void SCSI_DirectRestore(uint8_t targets,bool level);

/* the host adapter of the bus */
class SCSIHost {
public:
	virtual ~SCSIHost() {}
	/* the drive left the busy phase. Called from inside the drive's command execution: the host adapter looks at the
	 * phase later, from an event of its own */
	virtual void TargetReady(unsigned int id) = 0;
	/* a drive was attached or detached: only a USB port notices */
	virtual void TargetChanged(unsigned int id) { (void)id; }
};

/* ide.cpp: the bus with its drives, for the host adapter */
void IDE_SCSI_CreateBus(class Section *settings,SCSIHost *host);	/* [scsi] has the drive settings of [ide] */
void IDE_SCSI_DestroyBus(void);
bool IDE_SCSI_Present(unsigned int id);
bool IDE_SCSI_IsDisk(unsigned int id);
int IDE_SCSI_BIOSDrive(unsigned int id);				/* INT 13h number of a hard disk, or -1 */
void IDE_SCSI_Command(unsigned int id,const uint8_t cdb[12]);
SCSIPhase IDE_SCSI_Phase(unsigned int id,uint8_t *&buffer,size_t &len);
void IDE_SCSI_DataDone(unsigned int id);				/* the data phase is over */
bool IDE_SCSI_CheckCondition(unsigned int id);				/* status phase: CHECK CONDITION or GOOD */
void IDE_SCSI_SetSense(unsigned int id,uint8_t key,uint8_t asc,uint8_t ascq);
size_t IDE_SCSI_TakeSense(unsigned int id,uint8_t *p,size_t len);	/* the sense data, which are then cleared */
void IDE_SCSI_Abort(unsigned int id);					/* forget the command in progress */
void IDE_SCSI_ResetDrive(unsigned int id);				/* bus reset, bus device reset */

#endif
