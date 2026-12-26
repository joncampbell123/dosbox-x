; ROM of the emulated PC-8801 (N88 mode, 0000h-7FFFh), for DOSBox-X.
;
; This is not NEC's and Microsoft's N88-BASIC and has no code of it. It starts the computer, loads the boot sector of
; the disk to C000h, and has the routines that games call without using BASIC, at their addresses ("at"). There is no
; BASIC interpreter: what is not here is FFh (RST 38h), which shows a message. See README.md.

; ports
TEXT    equ 30h         ; bit 0: 80 columns, 1: black and white
SYSTEM  equ 31h         ; bit 0: 200 lines, 1: RAM at 0000h, 2: N mode, 3: graphics on, 4: color
MISC    equ 32h
STROBE  equ 40h         ; in: bit 1 monitor, 3 there is no disk unit, 5 vertical blank. out: 3 CRTC, 5 beep, 7 sound
CRTC    equ 50h         ; 51h: command
DMATEXT equ 64h         ; 65h: count
DMAMODE equ 68h
WINDOW  equ 70h
EXTROM  equ 71h
LEVEL   equ 0E4h
MASK    equ 0E6h        ; bit 0 clock, 1 vertical blank, 2 RS-232C
D_IN    equ 0FCh        ; the disk unit, see disk.asm
D_OUT   equ 0FDh
D_LINES equ 0FEh
D_CTL   equ 0FFh

; work area of N88-BASIC
stack   equ 0E5F4h
c_window equ 0E6B0h     ; low byte: first line, high: last line of what scrolls
c_lines equ 0E6B2h
c_attr  equ 0E6B4h      ; attribute for new characters
c_esc   equ 0E6B6h
c_fkeys equ 0E6B8h      ; lines of the function keys
c_color equ 0E6B9h      ; 42h: color text
s_text  equ 0E6C0h      ; what is in the ports 30h, 40h, 31h, E4h
s_strobe equ 0E6C1h
s_system equ 0E6C2h
s_level equ 0E6C3h
textram equ 0E6C4h      ; address of the text RAM
c_shape equ 0E6A7h
c_show  equ 0E6A8h
trap    equ 0E669h      ; RST 38h goes here
s_mask  equ 0EF0Eh
d_two   equ 0EF15h      ; two bytes for each handshake
d_count equ 0EF4Ah
d_kind  equ 0EF5Dh      ; of the unit: 3 fast, 2 slow
d_drive equ 0EF5Fh
d_wanted equ 0EC85h
c_cursor equ 0EF86h     ; low byte: line, high: column, from 1
c_rows  equ 0EF88h
c_cols  equ 0EF89h
stubs   equ 0E7EAh
TVRAM   equ 0F3C8h
last_key equ 0EF02h
missing equ 0EF00h      ; the address that needs BASIC
hooks   equ 0ECBBh

        at 0000h
        di
        ld sp,0E1A0h
        jp 3B00h                ; programs look at the high byte
        at 0008h                ; the byte after RST 8 has to be at (HL), then as RST 10h
        ld a,(hl)
        ex (sp),hl
        cp (hl)
        inc hl
        ex (sp),hl
        jp nz,need_basic
        inc hl                  ; RST 10h: the next character that is not a space. Carry: a digit
        ld a,(hl)
        cp 3Ah
        ret nc
        jp digit
        at 0018h
        push af
        call 0ED42h
        pop af
        jp print
        at 0020h
        ld a,h
        sub d
        ret nz
        ld a,l
        sub e
        ret
        at 0038h
        jp trap

digit:  cp 20h
        jr z,.space
        cp 30h
        ccf
        ret
.space: inc hl
        ld a,(hl)
        cp 3Ah
        ret nc
        jr digit

        at 0393h
        jp need_basic

; ---- keyboard
        at 3583h                ; waits for a key: A
wait_key: call 35CEh
        jr z,wait_key
        ret
        at 35CEh                ; a new key: A. Z: none
        push hl
        push de
        push bc
        jp get_key
        at 35D9h
clear_keys: ld hl,0EFD9h
        ld b,1Fh
        xor a
.next:  ld (hl),a
        inc hl
        djnz .next
        ret

; ---- the disk
        at 369Ah
disk_sector: ld a,1             ; HL buffer
        ex de,hl                ; 369Ch: A sectors
        at 369Dh                ; DE buffer, A sectors, B track, C sector. Carry: write. Z: no data
        push bc
        push de
        push af
        ld (d_count),a
        ld a,(d_wanted)
        ld (d_drive),a
        pop af
        push af
        ld a,1
        jr c,.go
        inc a
.go:    call sector_command
        pop af
        push af
        jp disk_data

        at 36DBh
disk_there: in a,(STROBE)       ; Z: there is no disk unit
        and 8
        xor 8
        ret
        at 36E2h
disk_start: push bc             ; A = number of drives
        push de
        push af
        call disk_there
        jr z,.end
        ld a,91h
        out (D_CTL),a
        xor a
        ld (0ECB4h),a
        inc a
        ld (0EF14h),a
        call start_drives
.end:   pop bc
        push af
        jp disk_end

        at 3700h
count_drives: ld a,0
        call disk_command
        ld a,10
        ld (0EF14h),a
        ld a,7
        call disk_command
        call disk_get
        and 0F0h
        ld c,0
.next:  add a,a
        jr nc,.none
        inc c
.none:  jr nz,.next
        ld a,c
        ret
        at 3722h
sector_command: call disk_command ; A command, then the parameters
        ld a,(d_count)
        call disk_put
        ld a,(d_drive)
        call disk_put
        at 3731h
        ld a,b
        call disk_put
        ld a,c
        jp disk_put
        at 373Ah
get_sectors: ld a,3             ; B sectors to (DE)
        call disk_command
        ld a,(d_kind)
        cp 2
        jr nz,.fast
.sector: ld c,0
.byte:  call disk_get
        ld (de),a
        inc de
        dec c
        jr nz,.byte
        djnz .sector
        ret
.fast:  ld c,80h
.two:   call disk_get
        ld (de),a
        inc de
        ld a,l
        ld (de),a
        inc de
        dec c
        jr nz,.two
        djnz .fast
        ret
        at 3766h
put_sectors: ld a,(d_kind)
        cp 2
        jr nz,.fast
.sector: ld c,0
.byte:  ld a,(de)
        inc de
        call disk_put
        dec c
        jr nz,.byte
        djnz .sector
        ret
.fast:  ld c,80h
.two:   ld a,(de)
        inc de
        push af
        ld a,(de)
        inc de
        ld l,a
        pop af
        call disk_put
        dec c
        jr nz,.two
        djnz .fast
        ret
        at 3790h
disk_status: ld a,6             ; after an error it returns to the caller of the disk routine, with carry
        call disk_command
        call disk_get
        and 41h
        cp 1
        ret nz
        pop af
        at 379Eh
        pop af
        pop de
        pop bc
        ld a,(0ECB4h)           ; errors
        inc a
        ld (0ECB4h),a
        scf
        ret

        at 37C9h
disk_command: call command_kind
        push af
        ld a,0Fh                ; ATN on
        out (D_CTL),a
        pop af
        at 37D2h
disk_put: push af               ; sends A, and L if there are two bytes for each handshake
.rfd:   in a,(D_LINES)
        and 2
        jr z,.rfd
        ld a,0Eh                ; ATN off
        out (D_CTL),a
        pop af
        push af
        out (D_OUT),a
        ld a,9                  ; DAV
        out (D_CTL),a
.dac:   in a,(D_LINES)
        and 4
        jr z,.dac
        ld a,(d_two)
        or a
        jr z,.one
        ld a,l
        out (D_OUT),a
.one:   ld a,8
        out (D_CTL),a
.end:   in a,(D_LINES)
        and 4
        jr nz,.end
        pop af
        ret

        at 3847h
disk_get: push af               ; the second byte goes to L, the flags stay
        ld a,0Bh                ; RFD
        out (D_CTL),a
.dav:   in a,(D_LINES)
        rra
        jr nc,.dav
        ld a,0Ah
        out (D_CTL),a
        pop af
        in a,(D_IN)
        push af
        ld a,0Dh                ; DAC
        out (D_CTL),a
.end:   in a,(D_LINES)
        rra
        jr c,.end
        ld a,(d_two)
        or a
        jr z,.one
        in a,(D_IN)
        ld l,a
.one:   ld a,0Ch
        out (D_CTL),a
        pop af
        ret

command_kind: push hl           ; the transfers have fast versions, 11h and 12h
        ld hl,d_two
        ld (hl),0
        call 0EDFFh
        push bc
        ld b,a
        ld a,(d_kind)
        cp 2
        ld a,b
        jr z,.same
        ld b,11h
        cp 1
        jr z,.fast
        inc b
        cp 3
        jr nz,.same
.fast:  ld a,b
        ld (hl),a
.same:  pop bc
        pop hl
        ret

start_drives: call count_drives
        push hl
        ld hl,0EF14h
        ld (hl),4
        pop hl
        push af
        ld a,17h                ; the disks have two sides
        call disk_command
        ld a,0Fh
        call disk_put
        pop af
        and a
        ret

disk_data: jr c,.put
        jr z,.done
        call disk_status
        and 40h
        jr z,disk_failed
        ld a,(d_count)
        ld b,a
        call get_sectors
        jr .done
.put:   ld a,(d_count)
        ld b,a
        call put_sectors
.done:  call disk_status
disk_end: pop af
        pop hl
        pop bc
        or a
        ret
disk_failed: pop af
        pop de
        pop bc
        scf
        ret


; ---- printing
        at 39C2h
        jp switches

        at 3B00h
        jp start

        at 3DCBh
        push hl                 ; A drive: which kind of unit it has
        push de
        ld hl,0EF64h
        ld e,a
        ld d,0
        add hl,de
        pop de
        ld a,(hl)
        pop hl
        ld (d_kind),a
        ret

        at 3E0Dh
print:  push bc
        push de
        push hl
        push af
        call cursor_off
        cp 20h
        jr c,.control
        call put_char
        call cursor_right
.end:   pop af
        pop hl
        pop de
        pop bc
        ret
.control: ld hl,.end
        push hl
        ld hl,controls
        ld e,a
        ld d,0
        add hl,de
        add hl,de
        ld a,(hl)
        inc hl
        ld h,(hl)
        ld l,a
        jp (hl)

        at 3EC0h
beep:   and a                   ; A not 0: on
        jr z,.off
        ld a,20h
.off:   ld e,a
        ld a,(s_strobe)
        and 0DFh
        or e
        ld (s_strobe),a
        out (STROBE),a
        ret

        at 3F79h
        xor a                   ; the column of the printer
        ld (0EF90h),a
        ret

        at 4021h
clear_last_line: ld a,(c_rows)
        push hl
        ld l,a
        call line_address
        call clear_line
        pop hl
        ret

        at 4047h
read_clock: jp clock

        at 428Bh
cursor_off: push af
        ld a,80h
        jr set_cursor
        at 4290h
cursor_on: push af
        ld a,(c_shape)
        and 1
        or 80h
set_cursor: ld (c_show),a
        pop af
        ret

        at 429Dh
cell_address: push de           ; HL = address of the character at line L, column H
        push hl
        call line_address
        pop hl
        ld l,h
        ld h,0
        dec l
        ld a,(c_cols)
        cp 41
        jr nc,.wide
        add hl,hl
.wide:  add hl,de
        pop de
        ret

        at 42E9h
clear_line: push hl             ; the line at DE, which is the next one afterwards
        push bc
        ex de,hl
        ld b,80
.char:  ld (hl),20h
        inc hl
        djnz .char
        ld b,20
        ld a,(c_attr)
.pair:  ld (hl),80h
        inc hl
        ld (hl),a
        inc hl
        djnz .pair
        ex de,hl
        pop bc
        pop hl
        ret

        at 431Eh
line_address: push hl           ; DE = address of line L, 1-25
        ld h,0
        dec l
        ld d,h
        ld e,l
        add hl,hl               ; x 120 = 128 - 8
        add hl,hl
        add hl,hl
        push hl
        add hl,hl
        add hl,hl
        add hl,hl
        add hl,hl
        pop de
        or a
        sbc hl,de
        ld de,(textram)
        jr line_address2
        at 433Fh
vsync:  in a,(STROBE)           ; waits until the picture is done
        and 20h
        jr nz,vsync
.wait:  in a,(STROBE)
        and 20h
        jr z,.wait
        ret
line_address2: add hl,de
        ex de,hl
        pop hl
        ret

        at 4350h
put_attr: ld (hl),b             ; B character, C attribute, to (HL)
        push hl
        push de
        push bc
        push af
        jp put_attr2

        at 4491h
        ld hl,(c_cursor)
        at 4494h
move_cursor: push af            ; HL line and column
        ld (c_cursor),hl
        push hl
        call cell_address
        pop hl
        pop af
        ret

        at 44A4h
window_in: push af              ; HL: address in the RAM below 8400h -> in the window
        ld a,h
        cp 84h
        jr nc,.end
        out (WINDOW),a
        ld h,80h
.end:   pop af
        ret
        at 44D5h
window_out: push af             ; and back
        ld a,h
        cp 84h
        jr nc,.end
        in a,(WINDOW)
        add a,h
        and 7Fh
        ld h,a
.end:   pop af
        ret

        at 5E40h
right:  ld a,(c_cols)
        cp h
        ret z
        inc h
        jr move_cursor_
        at 5E49h
home:   ld hl,(c_window)
        ld h,1
move_cursor_: jp move_cursor

        at 5F0Eh
clear_window: ld hl,(c_window)  ; the lines L to H. The cursor goes to the first
.next:  push hl
        call line_address
        call clear_line
        pop hl
        ld a,l
        inc l
        cp h
        jr c,.next
        jp clear_window2

        at 6F6Bh
width:  call set_width          ; B columns, C lines
        ei
        ret
set_width: push hl
        ld a,c
        ld (c_rows),a
        cp 20
        ld hl,crtc20
        jr z,.table
        ld hl,crtc25
.table: ld a,b
        ld (c_cols),a
        cp 41
        di
        call set_crtc
        ld hl,1901h
        ld (c_window),hl
        ld (c_lines),hl
        call clear_window
        call set_window
        pop hl
        jp width_end

        at 6FD1h
set_crtc: push de               ; HL table: count, 4 parameters. Carry: 40 columns
        ld a,(s_text)
        jr c,.narrow
        or 1
        jr .text
.narrow: and 0FEh
.text:  and 0FDh
        ld e,a
        ld a,(c_color)
        and 2
        xor 2
        or e
        ld (s_text),a
        out (TEXT),a
        call vsync
        xor a
        out (CRTC + 1),a
        ld a,0A0h
        out (DMAMODE),a
        ld de,(textram)
        ld a,e
        out (DMATEXT),a
        ld a,d
        out (DMATEXT),a
        ld a,(hl)
        inc hl
        out (DMATEXT + 1),a
        ld a,(hl)
        inc hl
        out (DMATEXT + 1),a
        ld e,4
.next:  ld a,(hl)
        inc hl
        out (CRTC),a
        dec e
        jr nz,.next
        ld a,(c_color)
        and 40h
        or 13h
        out (CRTC),a
        ld a,43h
        out (CRTC + 1),a
        ld a,0E4h
        out (DMAMODE),a
        ld a,20h
        out (CRTC + 1),a
        pop de
        ret

        at 6EC6h
        jp color
        at 6EDEh
        jp screen
        at 7071h
        jp console
        at 714Eh
        jp locate
        at 71C6h
        jp clear_screen
        at 71D9h                ; sets the clock
        ret

; ---- what programs look at: the version of the ROM, "4" and later is a mkIISR
        at 79D5h
        db "1.9"

; ---- the rest, without fixed addresses
        at 181Ah
        jp width_statement

        at 1BF0h                ; from nmode.asm: the program has turned the ROM of N-BASIC on
        ld hl,0
        push hl
        jp need_basic

        at 1C00h
start:  ld a,0A9h               ; V2: the text RAM is at F000h, the interrupts of the sound chip are off
        out (MISC),a
        ld a,80h                ; the background
        out (54h),a
        ld a,0C0h
        out (54h),a
        ld a,0FFh
        out (EXTROM),a
        ld hl,0E600h            ; the work area
        ld de,0E601h
        ld bc,1000h - 601h
        ld (hl),0
        ldir
        ld sp,stack
        ld hl,hooks
        ld b,113                ; each is three bytes that programs replace with a jump
.hook:  ld (hl),0C9h
        inc hl
        inc hl
        inc hl
        djnz .hook
        ld hl,trap
        ld (hl),0C3h
        inc hl
        ld (hl),need_basic & 255
        inc hl
        ld (hl),need_basic >> 8
        ld hl,stub_code
        ld de,stubs
        ld bc,stub_end - stub_code
        ldir
        ld hl,values
.value: ld e,(hl)
        inc hl
        ld d,(hl)
        inc hl
        ld a,d
        or e
        jr z,.done
        ld c,(hl)
        inc hl
        ld b,0
        ldir
        jr .value
.done:  ld hl,0F300h            ; the interrupt vectors
        ex de,hl
        ld hl,vectors
        ld bc,32
        ldir
        ld a,(s_strobe)
        out (STROBE),a
        ld a,(s_system)
        out (SYSTEM),a
        ld a,0F0h
        out (53h),a
        ld bc,5019h
        call set_width
        ld a,0F3h
        ld i,a
        im 2
        ld a,(s_level)
        out (LEVEL),a
        ld a,(s_mask)
        out (MASK),a
        ei
        ld hl,m_title
        call say
        call disk_start
        or a
        jr z,.no_disk
        ld bc,1
        ld hl,0C000h
        or 1
        call disk_sector
        jr c,.no_disk
        ld a,(0C000h)           ; a disk without a program has FFh here
        inc a
        jr z,.no_system
        ld hl,ended             ; for a return
        ld (stack),hl
        call clear_window
        call home
        ld a,1
        ld bc,1
        ld de,0C100h
        ld hl,100h
        push hl
        pop af                  ; 1, all flags 0: programs use them
        ld hl,0C000h
        jp (hl)
.no_disk: ld hl,m_no_disk
        jr .message
.no_system: ld hl,m_no_system
.message: call say
.stop:  halt
        jr .stop

say:    ld a,(hl)
        inc hl
        or a
        ret z
        call print
        jr say

; a program came to a place that is not in this ROM
need_basic: di
        pop hl                  ; behind the RST 38h
        dec hl
        ld (missing),hl
        call text_screen
        ld hl,m_basic
        call say
        ld hl,m_set
        call say
        ld hl,m_address
        call say
        ld a,(missing + 1)
        call hex
        ld a,(missing)
        call hex
.stop:  di
        halt
        jr .stop

; the boot sector returned: BASIC would go on, often with a program that the disk has loaded
ended:  di
        ld sp,stack
        call text_screen
        ld hl,m_ended
        call say
        ld hl,m_set
        call say
        jr need_basic.stop

text_screen: pop ix
        ld a,0FFh               ; no extension ROM over this one
        out (EXTROM),a
        ld sp,stack
        ld a,(s_system)
        and 0F9h
        out (SYSTEM),a
        xor a
        ld (c_attr),a
        ld hl,TVRAM
        ld (textram),hl
        ld bc,5019h
        call set_width
        jp (ix)

hex:    push af
        rrca
        rrca
        rrca
        rrca
        call .digit
        pop af
.digit: and 15
        add a,90h               ; 0-9 A-F
        daa
        adc a,40h
        daa
        jp print

m_title: db "PC-8801 of DOSBox-X",13,10,0
m_no_disk: db "There is no disk in drive 1, or it cannot be read.",13,10,0
m_no_system: db "The disk in drive 1 does not start. Try another disk of the program.",13,10,0
m_ended: db "The disk goes on in the BASIC of a PC-8801, which is not built in, or it is not",13,10
        db "the disk that starts the program.",13,10,0
m_basic: db "This program needs the BASIC of a PC-8801, which is not built in.",13,10,0
m_set:  db "Set ",34,"pc-88 rom",34," in the [pc98] section of the configuration to a file with the",13,10
        db "ROMs of a PC-8801.",13,10,0
m_address: db "Address ",0

; address, number of bytes, bytes
values: dw textram
        db 2
        dw TVRAM
        dw s_text
        db 4,23h,1,19h,0FFh
        dw s_mask
        db 1,2
        dw 0EF10h
        db 1,1
        dw 0EF14h
        db 1,4
        dw d_kind
        db 1,3
        dw 0EF60h
        db 5,0,0,1,80h,3
        dw c_cursor
        db 4,1,1,25,80
        dw c_window
        db 9,1,24,1,25,0,20h,0,0,0FFh
        dw c_shape
        db 2,1,81h
        dw 0

vectors: dw stub_serial,stub_vsync,stub_clock,stub_other,stub_other,stub_other,stub_other,stub_other
        dw stub_other,stub_other,stub_other,stub_other,stub_other,stub_other,stub_other,stub_other

; copied to the RAM: the interrupts can come when there is no ROM at 0000h
stub_code:
stub_serial equ stubs
        push hl
        ld hl,3167h
STUB_ALL equ stubs + ($ - stub_code)
        push af
        ld a,(s_system)
        push af
        and 0F9h
        out (SYSTEM),a
        ld (s_system),a
        call 3391h
        di
        pop af
        out (SYSTEM),a
        ld (s_system),a
        pop af
        pop hl
        ei
        ret
stub_vsync equ stubs + ($ - stub_code)
        push hl
        ld hl,3080h
        jr $ + STUB_ALL - (stubs + ($ - stub_code))
stub_clock equ stubs + ($ - stub_code)
        push hl
        ld hl,4143h
        jr $ + STUB_ALL - (stubs + ($ - stub_code))
stub_other equ stubs + ($ - stub_code)
        push hl
        ld hl,3079h
        jr $ + STUB_ALL - (stubs + ($ - stub_code))
stub_end:

irq_other:
irq_clock:
        jr irq_level
irq_vsync: ld a,(c_show)        ; the cursor
        bit 7,a
        jr z,irq_level
        out (CRTC + 1),a
        and 7Fh
        ld (c_show),a
        ld hl,(c_cursor)
        ld a,h
        dec a
        out (CRTC),a
        ld a,l
        dec a
        out (CRTC),a
irq_level: ld a,(s_level)
        out (LEVEL),a
        ret

; ---- BASIC statements that programs call with the text of the parameters at HL. They return with HL at its end
number: ld a,(hl)               ; DE = the number at HL. Carry: there is none
        cp 20h
        inc hl
        jr z,number
        dec hl
        ld de,0
        cp 0Fh                  ; as BASIC keeps numbers: 0Fh and a byte
        jr z,.byte
        cp 1Ch                  ; and a word
        jr z,.word
        cp 11h                  ; 0 to 9
        ret c
        cp 1Bh
        jr nc,.text
        sub 11h
        ld e,a
        inc hl
        ret
.word:  inc hl
        ld e,(hl)
        inc hl
        ld d,(hl)
        inc hl
        or a
        ret
.byte:  inc hl
        ld e,(hl)
        inc hl
        or a
        ret
.text:  sub 30h
        ret c
        cp 10
        ccf
        ret c
.digit: push hl
        ld h,d
        ld l,e
        add hl,hl
        add hl,hl
        add hl,de
        add hl,hl
        ld e,a
        ld d,0
        add hl,de
        ex de,hl
        pop hl
        inc hl
        ld a,(hl)
        sub 30h
        jr c,.end
        cp 10
        jr c,.digit
.end:   xor a
        ret
comma:  ld a,(hl)               ; Z: it is there and skipped
        cp ','
        ret nz
        inc hl
        ret

width_statement: call number    ; WIDTH columns, lines
        ld b,e
        ld a,(c_rows)
        ld c,a
        call comma
        jr nz,.set
        call number
        jr c,.set
        ld c,e
.set:   jp width

console: ld bc,(c_lines)        ; CONSOLE first line, lines, function keys, color
        call number
        jr c,.lines
        ld a,b
        sub c
        ld b,a
        ld c,e
        inc c
        add a,c
        ld b,a
.lines: call comma
        jr nz,.set
        call number
        jr c,.keys
        ld a,e
        add a,c
        dec a
        ld b,a
.keys:  call comma
        jr nz,.set
        call number
        jr c,.color
        ld a,e
        cp 1
        ccf
        sbc a,a
        ld (c_fkeys),a
.color: call comma
        jr nz,.set
        call number
        jr c,.set
        ld a,e
        cp 1
        ccf
        sbc a,a
        ld (c_color),a
        and 0E8h                ; white
        ld (c_attr),a
        push bc
        ld bc,(c_rows)
        call width
        pop bc
.set:   ld (c_lines),bc
        push hl
        call set_window
        pop hl
        xor a
        ld b,a
        ld c,a
        ret

set_window: ld hl,(c_lines)     ; what scrolls: not the line of the function keys
        ld a,(c_fkeys)
        ld b,a
        ld a,(c_rows)
        add a,b
        cp h
        jr nc,.set
        ld h,a
.set:   ld (c_window),hl
        jp home

locate: ld bc,(c_cursor)        ; LOCATE column, line, cursor
        call number
        jr c,.line
        ld a,(c_cols)
        dec a
        cp e
        jr c,.first
        ld a,e
.first: inc a
        ld b,a
.line:  call comma
        jr nz,.set
        call number
        jr c,.shown
        ld a,(c_rows)
        dec a
        cp e
        jr c,.second
        ld a,e
.second: inc a
        ld c,a
.shown: call comma
        jr nz,.set
        call number
.set:   push hl
        ld h,b
        ld l,c
        call move_cursor
        pop hl
        ret

width_end: xor a
        ld b,a
        ld c,a
        ld de,0FF80h            ; behind the text
        ret
clear_window2: ld hl,(textram)  ; an empty line is behind the screen, which programs with more lines show
        ld de,25 * 120
        add hl,de
        ex de,hl
        call clear_line
        call home
        xor a
        ret

color:  call number             ; COLOR text, background, ...
        jr c,.back
        ld a,(c_color)
        or a
        jr z,.back              ; black and white: these are not colors
        ld a,e
        and 7
        rrca
        rrca
        rrca
        or 8
        ld (c_attr),a
.back:  call comma
        jr nz,.end
        call number
        jr c,.end
        ld a,e
        and 7
        rlca
        rlca
        rlca
        rlca
        out (52h),a
.end:   ld a,(hl)
        or a
        ret z
        cp ':'
        ret z
        inc hl
        jr .end

screen: call number             ; SCREEN mode, 1 = not shown
        jr c,.shown
        ld a,(s_system)
        and 0EEh
        ld b,a
        ld a,e
        and 3
        jr z,.color
        dec a
        jr nz,.set              ; 2: 400 lines
        inc b                   ; 1: black and white
        jr .set
.color: ld a,b
        or 11h
        ld b,a
.set:   ld a,b
        ld (s_system),a
        out (SYSTEM),a
.shown: call comma
        jr nz,color.end
        call number
        jr c,color.end
        ld a,(s_system)
        or 8
        bit 0,e
        jr z,.on
        and 0F7h
.on:    ld (s_system),a
        out (SYSTEM),a
        jr color.end

get_key: ld hl,key_table
        ld bc,0Ah * 256         ; B: rows after this one, C: port
.row:   in a,(c)
        ld d,a
        ld e,8
.bit:   rr d
        jr nc,.down
.next:  inc hl
        dec e
        jr nz,.bit
        inc c
        djnz .row
        xor a
        ld (last_key),a
.end:   pop bc
        pop de
        pop hl
        ret
.down:  ld a,(hl)
        or a
        jr z,.next
        ld b,a
        ld a,(last_key)
        cp b
        jr z,.end               ; it is still down
        ld a,b
        ld (last_key),a
        in a,(0Ah)
        rla
        in a,(8)
        jr c,.no_caps           ; CAPS works as SHIFT for letters
        ld c,a
        ld a,b
        cp 61h
        jr c,.caps
        sub 20h
        ld b,a
.caps:  ld a,c
.no_caps: and 40h
        ld a,b
        jr nz,.got
        cp 40h
        jr nc,.letter
        cp 2Ch
        jr c,.got
        xor 10h
        jr .got
.letter: and 0DFh
.got:   or a
        jr .end
key_table: db "01234567","89*+=,.",13,"@abcdefg","hijklmno","pqrstuvw","xyz[",5Ch,"]^-","01234567","89:;,./_"
        db 0Ch,1Eh,1Ch,8,0,0,0,0,3,0,0,0,0,0,20h,1Bh

clear_screen: push hl           ; CLS B: 1 text, 2 graphics
        bit 0,b
        jr z,.graphics
        push bc
        call clear_window
        call home
        pop bc
.graphics: bit 1,b
        jr z,.end
        ld a,(s_system)
        and 8                   ; not while programs have them off
        jr z,.end
        di                      ; the stack can be behind the graphics
        ld c,5Ch
.plane: out (c),a
        ld hl,0C000h
        ld de,3E80h
.byte:  ld (hl),0
        inc hl
        dec de
        ld a,d
        or e
        jr nz,.byte
        inc c
        ld a,c
        cp 5Fh
        jr nz,.plane
        out (5Fh),a
        ei
.end:   pop hl
        ret

switches: push bc               ; carry: the switch is at V1
        ld b,a
        in a,(SYSTEM)
        and 0C0h
        cp 80h
        ld a,b
        pop bc
        scf
        ret z
        ccf
        ret

multiply: push hl               ; HL = DE * HL, DE = HL
        ld b,d
        ld c,e
        ex de,hl
        ld hl,0
        ld a,16
.bit:   add hl,hl
        ex de,hl
        add hl,hl
        ex de,hl
        jr nc,.none
        add hl,bc
.none:  dec a
        jr nz,.bit
        pop de
integer: ld (0EC41h),hl         ; the result as BASIC has it: an integer
        ld a,2
        ld (0EABDh),a
        ret

divide: push hl                 ; HL = DE / HL, DE = HL
        ld a,h
        or l
        jp z,need_basic         ; "Division by zero"
        ld a,h
        xor d
        push af
        call absolute
        ld b,h
        ld c,l
        ex de,hl
        call absolute
        ex de,hl                ; DE / BC
        ld hl,0
        ld a,16
.bit:   ex de,hl
        add hl,hl
        ex de,hl
        adc hl,hl
        or a
        sbc hl,bc
        inc e
        jr nc,.next
        dec e
        add hl,bc
.next:  dec a
        jr nz,.bit
        ex de,hl
        pop af
        call m,negate
        pop de
        jr integer
absolute: bit 7,h
        ret z
negate: ld a,l
        cpl
        ld l,a
        ld a,h
        cpl
        ld h,a
        inc hl
        ret

        at 235Ah
        jp multiply
        at 23ABh
        jp divide

        at 3079h                ; the interrupts. Handlers of programs go on here, too
        jp irq_other
        at 3080h
        jp irq_vsync
        at 3167h
        jp irq_other
        at 4143h
        jp irq_clock

        at 3391h
        jp (hl)

        at 2400h
crtc25: db 0B7h,8Bh,0CEh,98h,67h,0DEh
crtc20: db 5Fh,89h,0CEh,93h,69h,0BEh

controls: dw nothing,nothing,nothing,nothing,nothing,nothing,nothing,bell
        dw back,tab,down,home,clear,return,nothing,nothing
        dw nothing,nothing,nothing,nothing,nothing,nothing,nothing,nothing
        dw nothing,nothing,nothing,nothing,cursor_right,back,up,down_only
nothing: ret
bell:   ld a,1
        call beep
        ld bc,0
.wait:  dec bc
        ld a,b
        or c
        jr nz,.wait
        jp beep
back:   ld hl,(c_cursor)
        dec h
        jr nz,.set
        ld a,(c_window)
        cp l
        ret z
        dec l
        ld a,(c_cols)
        ld h,a
.set:   jp move_cursor
up:     ld hl,(c_cursor)
        ld a,(c_window)
        cp l
        ret z
        dec l
        jp move_cursor
tab:    ld a,20h
        call put_char
        call cursor_right
        ld a,(c_cursor + 1)
        dec a
        and 7
        jr nz,tab
        ret
clear:  call clear_window
        jp home
return: ld hl,(c_cursor)
        ld h,1
        jp move_cursor
cursor_right: ld hl,(c_cursor)
        ld a,(c_cols)
        cp h
        jr z,.next
        inc h
        jp move_cursor
.next:  ld h,1
        ld (c_cursor),hl
down:   ld hl,(c_cursor)
        ld h,1                  ; "line feed" goes to the start of the line, too
        jr down_line
down_only: ld hl,(c_cursor)
        ld a,(c_window + 1)
        cp l
        ret z
down_line: ld a,(c_window + 1)
        cp l
        jr z,.scroll
        jr c,.scroll
        inc l
.set:   jp move_cursor
.scroll: push hl
        ld hl,(c_window)
        ld a,h
        sub l
        jr z,.last
        push af
        call line_address       ; DE = first line, HL = second
        ld hl,120
        add hl,de
        pop af
.line:  ld bc,120
        ldir
        dec a
        jr nz,.line
.clear: call clear_line
        pop hl
        jr .set
.last:  call line_address
        jr .clear

put_char: ld b,a                ; A at the cursor
        ld hl,(c_cursor)
        call cell_address
        ld a,(c_attr)
        ld c,a
        jp put_attr

; A line has 80 characters and 20 pairs: the column where an attribute begins, and the attribute
put_attr2: ld a,c
        ld (0EF8Ch),a
        ex de,hl
        ld hl,(textram)
        ex de,hl
        or a
        sbc hl,de               ; offset -> line and column
        ld bc,120
        ld a,0FFh
.line:  inc a
        or a
        sbc hl,bc
        jr nc,.line
        add hl,bc
        ld b,l                  ; B column
        push bc
        ld l,a
        inc l
        call line_address
        ld hl,80
        add hl,de               ; the first pair
        pop bc
        push hl
        ld c,20
        inc hl
        ld d,(hl)               ; D attribute at the column
        inc hl
        dec c
.find:  ld a,(hl)
        and 7Fh
        jr z,.found             ; 80h: not used
        cp b
        jr z,.take
        jr nc,.found
.take:  inc hl
        ld d,(hl)
        inc hl
        dec c
        jr nz,.find
.found: pop hl
        ld a,(0EF8Ch)
        cp d
        jr z,.end
        call set_attr
.end:   pop af
        pop bc
        pop de
        pop hl
        ret

; the line's pairs at HL become 80 attributes, one or two of them (40 columns) change, and become pairs again
line_buffer equ 0F100h
set_attr: ld c,a
        push hl
        push bc
        ld de,line_buffer
        inc hl
        ld c,(hl)               ; the attribute now
        inc hl
        ld b,19
        ld a,(hl)
        and 7Fh
        jr nz,.start
        ld a,80
.start: push af
        xor a                   ; column
.expand: ex af,af'
        pop af
        push af
        push bc
        ld b,a
        ex af,af'
        cp b
        pop bc
        jr nz,.same
        inc hl
        ld c,(hl)
        inc hl
        ex af,af'
        pop af
        dec b
        ld a,80
        jr z,.last
        ld a,(hl)
        and 7Fh
        jr nz,.last
        ld a,80
.last:  push af
        ex af,af'
.same:  ex af,af'
        ld a,c
        ld (de),a
        inc de
        ex af,af'
        inc a
        cp 80
        jr c,.expand
        pop af
        pop bc
        ld h,line_buffer >> 8
        ld l,b
        ld (hl),c
        ld a,(c_cols)
        cp 41
        jr nc,.wide
        inc l
        ld (hl),c
.wide:  pop hl
        ex de,hl                ; DE pairs
        ld hl,line_buffer
        ld a,80h
        ld (de),a
        inc de
        ld a,(hl)
        ld (de),a
        inc de
        ld c,a
        ld b,19
.pack:  inc l
        ld a,l
        cp 80
        jr z,.fill
        ld a,(hl)
        cp c
        jr z,.pack
        ld c,a
        ld a,l
        ld (de),a
        inc de
        ld a,c
        ld (de),a
        inc de
        djnz .pack
        ret
.fill:  ld a,80h
        ld (de),a
        inc de
        ld a,c
        ld (de),a
        inc de
        djnz .fill
        ret

; the clock: seconds, minutes, hours, day, month (binary) and year (BCD) at F00Dh
clock:  ld a,3
        call .command
        ld a,1
        call .command
        ld hl,0F00Dh
        ld d,5
.byte:  ld b,8
.bit:   in a,(STROBE)
        rla
        rla
        rla
        rla                     ; bit 4
        rr c
        ld a,(s_strobe)
        or 4
        out (STROBE),a
        and 0FBh
        out (STROBE),a
        djnz .bit
        ld (hl),c
        inc hl
        dec d
        jr nz,.byte
        ld a,3
        call .command
        ld hl,0F011h
        ld a,(hl)
        rrca
        rrca
        rrca
        rrca
        and 15
        ld (hl),a
        ret
.command: out (10h),a
        ld a,(s_strobe)
        or 2
        out (STROBE),a
        and 0FDh
        out (STROBE),a
        ret
