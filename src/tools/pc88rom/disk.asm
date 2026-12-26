; ROM of the disk unit of the emulated PC-8801 (a PC-80S31 with 2D drives), for DOSBox-X.
;
; This is not NEC's ROM and has no code of it. It has the commands that the computer sends, and because games load
; their own code into the unit that calls the ROM, the routines, tables and work bytes of the real one are at their
; addresses ("at"). See README.md for the interface.
;
; Registers of the disk routines: B number of sectors, C drive, D track (both sides counted if the drive is set to
; two sides), E sector, HL buffer. They come back unchanged, carry set is an error.

; ports
TC      equ 0F8h        ; in: terminal count. out: motors
PRECOMP equ 0F7h
FDCSTAT equ 0FAh
FDCDATA equ 0FBh
PA      equ 0FCh        ; from the computer
PB      equ 0FDh        ; to the computer
PC      equ 0FEh        ; in: bit 0 DAV, 1 RFD, 2 DAC, 3 ATN of the computer
PCTL    equ 0FFh        ; bit set/reset of our lines: bit 4 DAV, 5 RFD, 6 DAC
DAV_ON  equ 9
DAV_OFF equ 8
RFD_ON  equ 0Bh
RFD_OFF equ 0Ah
DAC_ON  equ 0Dh
DAC_OFF equ 0Ch

; work area
gaps    equ 7F00h       ; pointers into the precompensation table, one of each drive
count   equ 7F08h       ; sectors in the buffer
motor   equ 7F09h       ; FFh: on
tries   equ 7F0Ah
lastgap equ 7F0Bh
lastcmd equ 7F0Ch       ; the last command of the controller,
results equ 7F0Dh       ; and its 7 result bytes
status  equ 7F14h       ; bit 0 error, 6 there are data in the buffer, 7 set
drives  equ 7F15h       ; bits 4-5: there is a drive
busy    equ 7F16h       ; FFh: ATN of the computer ends the command
tracks  equ 7F17h       ; not 0: "read" keeps the whole track in the buffer,
b_drive equ 7F18h       ; that of this drive (FFh: none)
b_track equ 7F19h       ; and track
b_sector equ 7F1Ah      ; and "send" begins with this sector
surface equ 7F1Bh       ; bits 0-3: two sides
sides   equ 7F1Ch       ; the same as FFh or 0 of each drive
verify  equ 7F1Eh       ; not 0: compare after writing
reading equ 7F1Fh       ; 0: compare only
hook    equ 7F20h       ; called by RST 8
trap_pc equ 7F28h
modes   equ 7F44h       ; 1: 2D, FFh: no drive
stack   equ 8000h
buffer  equ 5000h

        at 0000h
        jp start
        at 0008h
        di
        call hook
        jp trap
        at 0010h
        jp receive
        at 0018h
        jp send
        at 0020h
        jp fdcout
        at 0024h
        jp receive
        jp send
        jp main
        jp read
        jp compare
        jp write
        jp home
        jp format_track
        jp format
        jp fdcin
        jp fdcout
        jp result
        jp receive2
        jp send2

; RST 8, the end of some loaders: where it was goes to the computer
trap:   ex (sp),hl
        dec hl
        ld (trap_pc),hl
        ld a,h
        rst 18h
        ld a,l
        rst 18h
        jr main

start:  ld sp,stack
        ld hl,7F00h             ; the work area
        ld de,7F01h
        ld bc,7Fh
        ld (hl),0
        ldir
        ld hl,modes
        ld (hl),1
        inc hl
        ld (hl),1
        inc hl
        ld (hl),0FFh
        inc hl
        ld (hl),0FFh
        ld hl,7F00h
        ld a,4
.gap:   ld (hl),gaptab & 255
        inc hl
        ld (hl),gaptab >> 8
        inc hl
        dec a
        jr nz,.gap
        jp start3

        at 00B1h
start3: ld a,0C9h
        ld (hook),a
        ld a,0FFh
        ld (b_drive),a
        ld a,91h                ; port A and the lower half of C are inputs
        out (PCTL),a
        jr main

        at 00C1h
main:   ld sp,stack
        call main_address       ; the commands return to here
        push hl
        ld b,20                 ; the motors go off after some seconds
.wait:  in a,(PC)
        and 8
        jr nz,command
        dec l
        jr nz,.wait
        dec h
        jr nz,.wait
        djnz .wait
        xor a
        ld (motor),a
        out (TC),a
        jr .wait

        at 00E1h
        jp home
        at 00E8h
command: xor a                  ; ATN: a command follows
        ld (busy),a
        rst 10h
        at 00EDh
        cp COMMANDS
        ret nc
        push af
        call motor_on
        ld a,0FFh
        ld (busy),a
        jr dispatch

        at 010Dh
dispatch: pop af
        ld hl,table
        ld c,a
        ld b,0
        add hl,bc
        add hl,bc
        ld a,(hl)
        inc hl
        ld h,(hl)
        ld l,a
        jp (hl)

; Loaders have a loop for the commands of their own, which uses this table
        at 011Bh
        dw initialize,c_write,c_read,c_send,copy,c_format,c_status,c_drives
        dw c_test,c_dump,c_precomp,c_send_memory,c_get_memory,c_run,c_load,c_save
        dw c_boot,c_write_fast,c_send_fast,c_results,c_sense,c_send_memory2,c_get_memory2,c_surface
        dw c_get_surface,c_verify,c_no_verify,nothing,nothing,nothing,nothing
        at 0159h
c_precomp: rst 10h
        jp c_precomp2

; ---- 00h: start
        at 015Dh
initialize: call specify
        ld a,80h
        ld (status),a
        ld a,3Fh
        ld (drives),a
        ld c,1
.drive: ld d,10
        call seek
        call home
        jr nc,.good
        ld a,(drives)
        ld b,0EFh               ; bit 4 for drive 0, bit 5 for drive 1
        bit 0,c
        jr z,.first
        ld b,0DFh
.first: and b
        ld (drives),a
.good:  dec c
        jp p,.drive
        ret

        at 0196h
home:   jp recalibrate

        at 01AAh
seek:   ld a,c
        cp 2
        ccf
        ret c
        call track_change
        cp 40
        ccf
        ret c
        at 01B6h
        push de
        ld a,0Fh
        call fdccmd
        ld a,c
        rst 20h
        call cylinder
        rst 20h
        call seek_end
        pop de
        ret nc
        jp recalibrate_error

        at 01CCh
seek_end: ei                    ; D is not used
        halt
        di
        ld a,8
        rst 20h
        call fdcin
        and 0DFh
        xor c
        ld e,a
        call fdcin
        xor a
        or e
        ret z
        scf
        ret

        at 01E7h
format_track: call go
        ret c
        ld a,5
        ld (tries),a
        jp format_again

        at 0203h
        jp read
        at 0263h
result: push bc                 ; the seven result bytes
        push hl
        call unit
        ld c,a
        ld hl,results
        call fdcin
        ld (hl),a               ; ST0: without "seek end" it has to be the drive
        inc hl
        xor c
        and 0DFh
        ld c,a
        jp result2

        at 029Ah
fdcin:  in a,(FDCSTAT)
        cpl
        and 0C0h
        jr nz,fdcin
        in a,(FDCDATA)
        ret
        at 02A4h
fdccmd: ld (lastcmd),a
        at 02A7h
fdcout: push af
.wait:  in a,(FDCSTAT)
        and 0C0h
        cp 80h
        jr nz,.wait
        pop af
        out (FDCDATA),a
        ret
        at 02B4h
        jp spin_up
        at 02B7h
long_pause: push hl
        ld hl,0
.more:  dec hl
        ld a,h
        or l
        jr nz,.more
        pop hl
        ret

        at 02C2h
format: call home
        ret c
        ld d,0
.next:  call format_track
        ret c
        inc d
        call cylinder
        cp 40
        jr c,.next
        ret

        at 02D5h
read:   db 0F6h                 ; OR AFh: not 0, and the next instruction is skipped
        at 02D6h
compare: xor a
        ld (reading),a
        call go
        ret c
        call set_gap
        jp read2

        at 02FEh                ; the transfer alone: BC bytes, D = 0. BC, DE and HL of the routine are on the stack
        jp read2.byte
        at 0310h
status_ok: ld a,80h
        ld (status),a
        ret
        at 031Ch
        jp failed
        at 033Bh
        jp read2.check
        at 0347h
store_count: ld a,b
        ld (count),a
        jp has_data

        at 035Bh
set_gap: ld a,c
        push hl
        call gap_pointer
        ld a,(hl)
        inc hl
        ld h,(hl)
        ld l,a
        ld a,(hl)
        jr set_gap2
        at 036Bh
        jp data_done
        at 036Eh
set_gap2: out (PRECOMP),a
        ld (lastgap),a
        pop hl
        ret
        at 0375h
next_gap: ld a,c                ; after an error the next one
        push de
        push hl
        call gap_pointer
        ld e,(hl)
        inc hl
        ld d,(hl)
        inc de
        jp next_gap2

        at 0396h
write:  call go
        ret c
        call set_gap
        jp write2

        at 03E9h
sense:  ld a,4                  ; the state of drive C
        rst 20h
        ld a,c
        rst 20h
        jp fdcin

        at 03F1h
parameters: call unit           ; drive and head, C H R N EOT GPL DTL
        rst 20h
        call cylinder
        rst 20h
        call head
        rst 20h
        ld a,e
        rst 20h
        jp parameters2

        at 040Eh
unit:   call two_sides          ; A = drive and head as the controller wants them
        and a
        ld a,c
        ret z
        ld a,d
        and 1
        rlca
        rlca
        or c
        ret
        at 041Bh
cylinder: call two_sides
        and a
        ld a,d
        ret z
        rra
        ret
        at 0423h
two_sides: push bc
        push hl
        ld hl,sides
        ld b,0
        add hl,bc
        ld a,(hl)
        pop hl
        pop bc
        ret
        at 042Fh
head:   call two_sides
        and a
        ret z
        ld a,d
        and 1
        ret

; ---- 04h: copy. B sectors from C D E to another place
        at 0438h
copy:   call get_bcde
        push bc
        push de
        ld hl,4000h
        push hl
        call read
        pop hl
        pop de
        pop bc
        jr c,.end               ; its parameters are read in any case
        ld a,b
        jp copy2
.end:   jp copy_error

        at 0455h
from_carry: ld a,0              ; the status from the carry
        rla
        or 80h
        ld (status),a
        ret

; ---- 01h: write what the computer sends. 11h: the same with two bytes for each handshake
        at 045Eh
c_write: db 0F6h                ; OR 37h: no carry, and the next instruction is skipped
        at 045Fh
c_write_fast: scf
        push af
        call get_bcde
        ld hl,4000h
        jp c_write2
        at 0470h
        jp get_bcde
c_write2: pop af
        push hl
        push bc
        jp c_write3
        at 0481h
        jp receive

; ---- 02h: read into the buffer
        at 048Ch
c_read: call get_bcde
        at 048Fh
        ld a,b
        ld (count),a
        jp c_read2
        at 049Ch
read_status: call read
        ld a,81h
        jr c,set_status
        at 04A3h
has_data: ld a,0C0h
        at 04A5h
set_status: ld (status),a
        ret
        at 04B7h
        jp send

        at 04D9h
failed: ld a,81h
        jr set_status

; ---- 03h: send the buffer. 12h: two bytes for each handshake
        at 04DDh
c_send: db 0F6h                 ; as above
        at 04DEh
c_send_fast: scf
        jp c_send2
.sector: ld b,80h
.pair:  push af
        call send_pair
        pop af
        djnz .pair
        dec c
        jr nz,.sector
        jr data_done
        at 0502h
data_done: ld a,(status)
        and 0BFh
        ld (status),a
        ret

        at 050Bh
c_status: ld a,(status)         ; 06h
        jp send
        at 0511h
c_drives: ld a,(drives)         ; 07h
        jp send
        at 0517h
c_format: rst 10h               ; 05h
        ld c,a
        call format
        jp from_carry

        at 052Fh
c_send_memory: call get_bcde    ; 0Bh: from BC, DE bytes
        at 0532h
.next:  ld a,d
        or e
        ret z
        ld a,(bc)
        rst 18h
        inc bc
        dec de
        jr .next
        at 053Bh
c_get_memory: call get_bcde     ; 0Ch
        at 053Eh
.next:  ld a,d
        or e
        ret z
        rst 10h
        ld (bc),a
        inc bc
        dec de
        jr .next
        at 0547h
c_send_memory2: call pairs      ; 15h
        at 054Ah
.next:  ld a,d
        or e
        ret z
        call send2
        dec de
        jr .next
        at 0553h
c_get_memory2: call pairs       ; 16h
        at 0556h
.next:  ld a,d
        or e
        ret z
        call receive2
        dec de
        jr .next
        at 055Fh
pairs:  call get_bcde
        srl d
        rr e
        ld h,b
        ld l,c
        ret
        at 056Ch
c_run:  call get_hl             ; 0Dh: go to an address
        pop af
        jp (hl)
        at 0571h
c_load: call get_bcde           ; 0Eh: read to an address
        jp c_load2
        at 057Fh
c_save: call get_bcde           ; 0Fh: write from an address
        call get_hl
        call write
        jp from_carry
        at 058Eh
c_boot: call initialize         ; 10h: run the first sector
        ld bc,0100h
        ld de,1
        ld hl,buffer
        call read
        jp c,main
        pop af
        jp buffer
        at 05A9h
c_results: ld b,8               ; 13h
        ld hl,lastcmd
.next:  ld a,(hl)
        rst 18h
        inc hl
        djnz .next
        ret
        at 05B4h
c_sense: rst 10h                ; 14h
        ld c,a
        call sense
        jp send
        at 05BCh
c_surface: rst 10h              ; 17h
        at 05BDh
        ld (surface),a
        ld hl,sides
        ld b,4
.next:  rra
        push af
        sbc a,a
        ld (hl),a
        pop af
        jp c_surface2
        at 05CEh
c_get_surface: ld a,(surface)   ; 18h
        jp send
        at 05D4h
c_verify: db 0F6h               ; 19h
        at 05D5h
c_no_verify: xor a              ; 1Ah
        ld (verify),a
        ret
c_surface2: inc hl
        djnz c_surface.next
        ret

        at 0649h
c_test: ld a,80h                ; 08h: the test of the memory finds nothing
        ld (status),a
        jp send
        at 0693h
c_dump: call get_hl             ; 09h: from HL to BC
        rst 10h
        ld b,a
        rst 10h
        ld c,a
.next:  ld a,(hl)
        rst 18h
        inc hl
        ld a,l
        cp c
        jr nz,.next
        ld a,h
        cp b
        jr nz,.next
        ret

        at 06A6h
get_bcde: rst 10h
        ld b,a
        rst 10h
        ld c,a
        rst 10h
        ld d,a
        rst 10h
        ld e,a
        ret
        at 06AFh
get_hl: rst 10h
        ld h,a
        rst 10h
        ld l,a
        ret

        at 06C9h
track_change: call cylinder
        at 06CCh
        push af
        ld a,7
        out (TC),a
        pop af
        ret

; ---- the lines to the computer
        at 06D9h
receive: ld a,RFD_ON
        out (PCTL),a
.dav:   in a,(PC)
        rra
        jr c,.there
        and 4                   ; ATN
        jr z,.dav
        ld a,(busy)
        and a
        jr z,.dav
        jp main
.there: ld a,RFD_OFF
        out (PCTL),a
        in a,(PA)
        push af
        ld a,DAC_ON
        out (PCTL),a
        call wait_dav_off
        ld a,DAC_OFF
        out (PCTL),a
        pop af
        ret

        at 070Fh
send:   push af
        call wait_rfd_on
        pop af
        out (PB),a
        ld a,DAV_ON
        out (PCTL),a
        call wait_dac_on
        ld a,DAV_OFF
        out (PCTL),a
        jp wait_dac_off

        at 0741h
receive2: ld a,RFD_ON
        out (PCTL),a
.dav:   in a,(PC)
        rra
        jr c,.there
        and 4
        jp nz,main
        jr .dav
.there: ld a,RFD_OFF
        out (PCTL),a
        in a,(PA)
        jr .first
        at 075Fh                ; N88-BASIC looks for this byte, 77h, to know that there are the fast transfers
.first: ld (hl),a
        inc hl
        ld a,DAC_ON
        out (PCTL),a
        call wait_dav_off
        in a,(PA)
        ld (hl),a
        inc hl
        ld a,DAC_OFF
        out (PCTL),a
        ret

        at 077Bh
send2:  call wait_rfd_on
        ld a,(hl)
        out (PB),a
        inc hl
        ld a,DAV_ON
        out (PCTL),a
        call wait_dac_on
        ld a,(hl)
        out (PB),a
        inc hl
        ld a,DAV_OFF
        out (PCTL),a
        jp wait_dac_off

        at 07B1h
send_pair: jp c,send2
        ld a,(hl)
        inc hl
        rst 18h
        ld a,(hl)
        inc hl
        jp send
        at 07BCh
receive_pair: jp c,receive2
        rst 10h
        ld (hl),a
        inc hl
        rst 10h
        ld (hl),a
        inc hl
        ret
        at 07C6h
written: ei                     ; the end of a write command and the time to switch the head off
        halt
        di
        push bc
        ld b,150
.more:  djnz .more
        pop bc
        ret

        at 07D6h
go:     call seek               ; to the track, when the drive is ready
        push af
        call ready
        jp c,main
        pop af
        ret

        at 07EEh
        db 0FEh,0EFh
        at 07F0h
gaptab: db 8,6,10,4,12,7,9,5,11,3,13,2,14,1,15,0

; ---- the table of the later units
        at 0800h
        jp receive
        jp send
        jp main
        jp read
        jp read
        jp write
        jp home
        jp format_track
        jp format
        jp fdcin
        jp fdcout
        jp result
        jp receive2
        jp send2
        jp no_mode
        jp get_mode
        jp no_mode
        jp no_mode
        jp ready

        at 08BAh                ; the commands in the later units
table:  dw initialize,c_write,c_read,c_send,copy,c_format,c_status,c_drives
        dw c_test,c_dump,c_precomp,c_send_memory,c_get_memory,c_run,c_load,c_save
        dw c_boot,c_write_fast,c_send_fast,c_results,c_sense,c_send_memory2,c_get_memory2,c_surface
        dw c_get_surface,c_verify,c_no_verify,nothing,nothing,nothing,nothing,c_set_mode
        dw c_get_mode,c_set_kind,c_get_kind,c_ready,c_format_track
COMMANDS equ ($ - table) // 2

; ---- what does not have to be somewhere
main_address: ld hl,main
        ret
nothing: ret

pause:  push bc
        ld b,0
.more:  djnz .more
        pop bc
        ret

motor_on: ld a,(motor)
        and a
        ret nz
        dec a
        ld (motor),a
        out (TC),a
spin_up: jr pause

specify: ld a,3
        rst 20h
        ld a,0DAh
        rst 20h
        ld a,19h
        jp fdcout

c_precomp2: out (PRECOMP),a
        ret

recalibrate: ld a,c
        cp 2
        ccf
        ret c
        push de
        call .once              ; one command may not be enough for 80 tracks
        call c,.once
        pop de
        ret
.once:  ld a,7
        call fdccmd
        ld a,c
        rst 20h
        ld d,0
        jp seek_end

recalibrate_error: call recalibrate
        scf
        ret

result2: call fdcin             ; ST1
        ld (hl),a
        inc hl
        or c
        ld c,a
        call fdcin             ; ST2
        ld (hl),a
        inc hl
        and 73h
        or c
        ld c,a
        ld b,4
.rest:  call fdcin
        ld (hl),a
        inc hl
        djnz .rest
        ld a,c
        and a
        pop hl
        pop bc
        ret z
        scf
        ret

gap_pointer: add a,a
        ld h,gaps >> 8
        ld l,a
        ret
next_gap2: ld a,e
        cp (gaptab + 9) & 255
        jr nz,.same
        ld de,gaptab
.same:  ld a,(de)
        out (PRECOMP),a
        ld (lastgap),a
        ld (hl),d
        dec hl
        ld (hl),e
        pop hl
        pop de
        ret

parameters2: xor a
        ld c,a
        inc a
        rst 20h
        ld a,16
        rst 20h
        ld a,14
        rst 20h
        ld a,0FFh
        jp fdcout

; the transfers wait for each byte. Bit 5 of the status goes off when the controller ends the command by itself
read2:  ld a,9
        ld (tries),a
.again: ld a,16
        cp e
        ret c
        push bc
        push de
        push hl
        ld a,46h
        call fdccmd
        call parameters         ; C = 0: BC is the number of bytes
        ld d,0                  ; what is different
        ld a,(reading)
        and a
        jr z,.compare
.byte:  in a,(FDCSTAT)
        rlca
        jr nc,.byte
        and 40h
        jr z,.end
        in a,(FDCDATA)
        ld (hl),a
        inc hl
        dec bc
        ld a,b
        or c
        jr nz,.byte
        jr .end
.compare: in a,(FDCSTAT)
        rlca
        jr nc,.compare
        and 40h
        jr z,.end
        in a,(FDCDATA)
        xor (hl)
        or d
        ld d,a
        inc hl
        dec bc
        ld a,b
        or c
        jr nz,.compare
.end:   in a,(TC)
        ei
        halt
        di
        ld a,d
        pop hl
        pop de
        pop bc
.check: push af
        call result
        jr c,.error
        pop af
        and a
        ret z
        scf                     ; not the same
        ret
.error: pop af
        call next_gap
        ld a,(tries)
        dec a
        ld (tries),a
        jr nz,.again
give_up: call home
        scf
        ret

write2: ld a,0FFh
        ld (b_drive),a
        ld a,9
        ld (tries),a
.again: ld a,16
        cp e
        ret c
        push bc
        push de
        push hl
        ld a,45h
        call fdccmd
        call parameters
.byte:  in a,(FDCSTAT)
        rlca
        jr nc,.byte
        and 40h
        jr z,.end
        ld a,(hl)
        out (FDCDATA),a
        inc hl
        dec bc
        ld a,b
        or c
        jr nz,.byte
.end:   in a,(TC)
        call written
        pop hl
        pop de
        pop bc
        call result
        jr nc,.good
        ld a,(results + 1)
        and 2
        scf
        ret nz                  ; write protected
        call next_gap
        ld a,(tries)
        dec a
        ld (tries),a
        jr nz,.again
        jr give_up
.good:  ld a,(verify)
        and a
        ret z
        jp compare

format_again: push bc
        push de
        ld a,4Dh
        call fdccmd
        call unit
        rst 20h
        ld a,1                  ; 16 sectors of 256 bytes
        rst 20h
        ld a,16
        rst 20h
        ld a,33h
        rst 20h
        ld a,0FFh
        rst 20h
        call head
        ld b,a
        call cylinder
        ld d,a
        ld e,1
.sector: ld a,d
        call .id
        ld a,b
        call .id
        ld a,e
        call .id
        ld a,1
        call .id
        inc e
        ld a,e
        cp 17
        jr c,.sector
        call written
        pop de
        pop bc
        call result
        ret nc
        ld a,(results + 1)
        and 2
        scf
        ret nz
        ld a,(tries)
        dec a
        ld (tries),a
        jr nz,format_again
        jp give_up
.id:    push af
.id2:   in a,(FDCSTAT)
        rlca
        jr nc,.id2
        and 40h
        jr z,.id3
        pop af
        out (FDCDATA),a
        ret
.id3:   pop af
        ret

c_read2: ld hl,buffer
        ld a,(tracks)
        and a
        jp z,read_status
        ld a,e
        ld (b_sector),a
        ld a,(b_drive)
        cp c
        jr nz,.read
        ld a,(b_track)
        cp d
        jp z,has_data
.read:  ld a,c
        ld (b_drive),a
        ld a,d
        ld (b_track),a
        ld b,16
        ld e,1
        call read
        jp nc,has_data
        ld a,0FFh
        ld (b_drive),a
        jp failed

copy2:  push af
        call get_bcde.rest
        pop af
        ld b,a
        ld hl,4000h
        call write
        jp from_carry
copy_error: call get_bcde.rest
        jp failed
get_bcde.rest: rst 10h
        ld c,a
        rst 10h
        ld d,a
        rst 10h
        ld e,a
        ret

c_send2: push af
        ld hl,buffer
        ld a,(tracks)
        and a
        jr z,.start
        ld a,(b_sector)
        dec a
        add a,h
        ld h,a
.start: ld a,(count)
        ld c,a
        pop af
        jp c_send_fast.sector

c_write3: ld c,80h
.pair:  push af
        call receive_pair
        pop af
        dec c
        jr nz,.pair
        djnz c_write3
        pop bc
        pop hl
        call write
        jp from_carry

c_load2: call get_hl
        jp read_status

ready:  push hl                 ; waits for the drive. Carry: it does not get ready
        ld hl,400h
.more:  call sense
        and 20h
        jr nz,.yes
        call pause
        dec hl
        ld a,h
        or l
        jr nz,.more
        pop hl
        scf
        ret
.yes:   pop hl
        and a
        ret

wait_dav_off: in a,(PC)
        rra
        ret nc
        and 4
        jr z,wait_dav_off
        jp main
wait_rfd_on: in a,(PC)
        bit 1,a
        ret nz
        bit 3,a
        jr z,wait_rfd_on
        jp main
wait_dac_on: in a,(PC)
        bit 2,a
        ret nz
        bit 3,a
        jr z,wait_dac_on
        jp main
wait_dac_off: in a,(PC)
        bit 2,a
        ret z
        bit 3,a
        jr z,wait_dac_off
        jp main

; ---- commands of the later units, which have 2HD drives. Ours have not
c_set_mode: rst 10h             ; 1Fh: drive, mode
        rst 10h
        jp status_ok
c_get_mode: rst 10h             ; 20h: drive
        ld c,a
        call get_mode
        jp send
c_set_kind: rst 10h             ; 21h
        jp status_ok
c_get_kind: xor a               ; 22h
        jp send
c_ready: rst 10h                ; 23h: drive. FFh: not ready
        ld c,a
        call ready
        sbc a,a
        jp send
c_format_track: rst 10h         ; 24h: drive, ?
        ld c,a
        rst 10h
        jp status_ok
get_mode: push bc
        push hl
        ld hl,modes
        ld b,0
        add hl,bc
        ld a,(hl)
        pop hl
        pop bc
        and a
        ret
no_mode: and a
        ret
