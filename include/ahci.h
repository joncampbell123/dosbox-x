/*
 * Serial ATA host controller (AHCI) emulation
 *
 * The controller is in ahci.cpp. The drives on its ports are those of ide.cpp: a SATA drive executes the ATA and ATAPI
 * commands of an IDE drive, only the way of the registers and the data to it is another one (the frames of Serial ATA).
 * Each port is an internal IDE controller without registers that has one drive, which reports to the SATA controller.
 */

#ifndef DOSBOX_AHCI_H
#define DOSBOX_AHCI_H

#include <stddef.h>
#include <stdint.h>
#include <string>

#include "ide.h"
#include "scsi.h"

#define SATA_MAX_PORTS		6

/* The place of a port in the IDE drive functions (IDE_CDROM_Attach() and so on): the controllers after those of the SCSI
 * bus, the drive is always the master */
#define IDE_SATA_FIRST		(MAX_IDE_CONTROLLERS + IDE_SCSI_CONTROLLERS)
#define IDE_SATA_INDEX(port)	((signed char)(IDE_SATA_FIRST + (port)))

/* ahci.cpp: the number of ports, 0 if there is no SATA controller */
unsigned int SATA_Ports(void);
/* parse the port of IMGMOUNT ("0"), -1 if it is not one */
int SATA_ParsePort(const std::string &s);

/* a save state was loaded, the IRQ lines, events and drives included */
void AHCI_StateLoaded(void);

/* the SATA controller, as the drives see it */
class SATAHost {
public:
	virtual ~SATAHost() {}
	/* the drive goes on to another phase (IDE_SATA_Phase()). Called from inside the drive's command execution */
	virtual void DriveReady(unsigned int port) = 0;
	/* a drive was attached to the port or detached from it */
	virtual void DriveChanged(unsigned int port) = 0;
};

enum class SATADrive { None, Disk, Packet };

/* what the drive waits for */
enum class SATAPhase {
	Idle,		/* it is done with the command */
	Busy,		/* it works on the command */
	Packet,		/* it wants the command packet */
	DataIn,		/* data for the host are in the buffer */
	DataOut		/* it wants the buffer filled */
};

/* the registers a drive reports in a frame */
struct SATARegisters {
	uint8_t status,error,device,count,count_exp;
	uint8_t lba[6];
	bool dma;	/* the command moves its data by DMA, otherwise PIO */
};

/* ide.cpp: the drives, for the SATA controller */
bool IDE_SATA_StateLoaded(unsigned int port);				/* the save state being loaded had this drive */
void IDE_SATA_CreatePorts(class Section *settings,SATAHost *host,unsigned int ports);
void IDE_SATA_DestroyPorts(void);
SATADrive IDE_SATA_Type(unsigned int port);
void IDE_SATA_Command(unsigned int port,const uint8_t fis[20]);		/* Register - Host to Device FIS */
bool IDE_SATA_IsQueued(unsigned int port,const uint8_t fis[20]);	/* READ or WRITE FPDMA QUEUED, and the drive knows it */
void IDE_SATA_QueuedError(unsigned int port,unsigned int tag);		/* the queued command failed: for the error log */
void IDE_SATA_Packet(unsigned int port,const uint8_t cdb[12]);
SATAPhase IDE_SATA_Phase(unsigned int port,uint8_t *&buffer,size_t &len);
void IDE_SATA_DataDone(unsigned int port);				/* the data phase is over */
void IDE_SATA_Registers(unsigned int port,SATARegisters &r);
double IDE_SATA_TransferTime(unsigned int port,size_t len);		/* in ms, for the data on the link */
void IDE_SATA_Abort(unsigned int port);					/* forget the command in progress */
void IDE_SATA_Reset(unsigned int port,bool hard);			/* software reset, or COMRESET */

#endif
