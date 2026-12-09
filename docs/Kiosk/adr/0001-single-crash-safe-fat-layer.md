# One crash-safe FAT layer for every write to a user's disk image

**Status:** accepted, Phase 9 step 2 (PR #8, `316e3ac22`, hardened in `3d925d09a` and `e0177999f`)

The kiosk writes into disk images the user owns: the boot injector adds an `AUTOEXEC.BAT` hook, Mode B import copies a game into a machine's HDD, and the crawler reads them. By Phase 8 each of these had its own FAT and partition code (`BootInjector`, `FatImageWriter` in the importer, `FatReadOnlyVfs` in the crawler). The two writers wrote in place with no recovery, and the three disagreed on which partition was the volume. We replaced all three with one layer, `src/kiosk/fs/fat_volume.{h,cpp}`. Every consumer goes through it, and every metadata write is committed through an fsync'd undo journal beside the image (`<image>.kiosk-journal`), so a power cut leaves the image either as it was or fully written.

## Considered options

The record of step 2 states the problem (the stacks acted on different volumes) and the fix, not the alternatives. *Reconstructed for this record:* **keep the three stacks and fix each**, which means every fix made three times and leaves them free to drift apart again; **write through DOSBox-X's own FAT driver (`fatDrive`)**, which is built for a running guest (DOS structures, drive letters, caching), writes in place and would tie host-side tools to emulator globals; and **copy, edit, rename over the original**, which doubles the space and time of a small edit to a multi-GB image.

## Consequences

- New data goes only into clusters that were free at mount, so only metadata sectors (FAT, directories, FSInfo) need the journal. The journal stores each sector's original and new bytes plus the image size and an anchor-sector CRC; recovery restores torn sectors and quarantines a journal that belongs to another image (`.bad`). The current format is v5, which adds an owner tag (step 5, part 15); v4 journals are still recovered.
- The commit point is a durable invalidation of the journal header. An I/O error keeps the journal for the next open.
- Per-image shared/exclusive locks serialise writers, readers and recovery, and a guest launch settles any pending journal (rolled back, or rolled forward when its tagged owner committed) and pins the HDD for the session (`PinForGuestSession`), so nothing writes under a mounted guest.
- The layer is the only place partition selection lives: superfloppy first, then FAT-typed MBR entries, active first. A change there changes what all three consumers see.
- Mode B import later (step 5, PR #22) made its publication two-phase on top of this: the catalog commit and the FAT commit point are ordered, and journal recovery asks the catalog whether the item was published.
