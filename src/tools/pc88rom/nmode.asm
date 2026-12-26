; ROM of the emulated PC-8801 in N mode (0000h-5FFFh), for DOSBox-X. There is no N-BASIC, only the way to the message
; of main.asm. See README.md.

SYSTEM  equ 31h
RAM     equ 0F0D0h

        at 0000h
        di
        ld sp,0E5F4h
        jr go
        at 0038h
go:     ld hl,code
        ld de,RAM
        ld bc,end - code
        ldir
        jp RAM
code:   ld a,19h                ; N88 mode
        out (SYSTEM),a
        jp 1BF0h
end:
