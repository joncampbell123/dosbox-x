; ACPI test for DOS (acpi=1.0 or 1.0b): checks the tables, the PM1 registers, the PM timer and the SCI.
; nasm -f bin -o ACPITEST.COM acpitest.asm
;   ACPITEST      run the checks, and write the tables to DSDT.AML and FACP.AML (for iasl -d)
;   ACPITEST W    enable ACPI, then wait up to 10 seconds for the power button
;   ACPITEST O    power off with S5
;   ACPITEST S    set registers and the global lock, run for 15 seconds, check them (load a save state meanwhile)
; Real mode only (no EMM386): the tables are read through a 4GB segment.
	cpu 386
	org 100h

	mov ax,cs
	mov ds,ax
	mov es,ax
	cld
	call unreal
	mov al,[82h]
	and al,0DFh
	mov [mode],al

; RSD PTR: E0000-FFFFF on 16 bytes
	mov esi,0E0000h
.f:	a32 cmp dword [fs:esi],'RSD '
	jne .n
	a32 cmp dword [fs:esi+4],'PTR '
	je .got
.n:	add esi,16
	cmp esi,100000h
	jb .f
	mov dx,m_norsd
	jmp die
.got:	mov ecx,20
	call sum
	mov dx,m_rsdp
	call result
	a32 mov esi,[fs:esi+16]
	mov [rsdt],esi
	a32 mov ecx,[fs:esi+4]
	call sum
	mov dx,m_rsdt
	call result
	a32 mov ebx,[fs:esi+36]		; first table: FACP
	a32 cmp dword [fs:ebx],'FACP'
	je .fok
	mov dx,m_nofacp
	jmp die
.fok:	mov esi,ebx
	mov [facp],esi
	a32 mov ecx,[fs:esi+4]
	call sum
	mov dx,m_facp
	call result
	a32 mov eax,[fs:ebx+56]
	mov [evt],ax
	a32 mov eax,[fs:ebx+64]
	mov [cnt],ax
	a32 mov eax,[fs:ebx+76]
	mov [tmr],ax
	a32 mov eax,[fs:ebx+48]
	mov [smip],ax
	a32 mov al,[fs:ebx+52]
	mov [enab],al
	a32 mov al,[fs:ebx+53]
	mov [disb],al
	a32 mov ax,[fs:ebx+46]
	mov [irq],al
	a32 mov esi,[fs:ebx+40]
	mov [dsdt],esi
	a32 mov ecx,[fs:esi+4]
	call sum
	mov dx,m_dsdt
	call result

; INT 15h E820h: the tables must be in ACPI memory (type 3 or 4)
	xor ebx,ebx
.e:	mov di,buf
	mov ecx,20
	mov edx,'PAMS'
	mov eax,0E820h
	int 15h
	mov al,1
	jc .edone
	mov eax,[rsdt]
	sub eax,[buf]
	jb .en
	cmp eax,[buf+8]
	jae .en
	cmp dword [buf+4],0
	jne .en
	mov al,[buf+16]
	sub al,3
	cmp al,1
	seta al
	jmp .edone
.en:	or ebx,ebx
	jnz .e
	mov al,1
.edone:	mov dx,m_e820
	call result

	call hook
	cmp byte [mode],'O'
	je poweroff
	cmp byte [mode],'W'
	je button
	cmp byte [mode],'S'
	je state
	cmp byte [mode],'B'
	je standby

	mov esi,[facp]
	mov dx,f_facp
	call dump
	mov esi,[dsdt]
	mov dx,f_dsdt
	call dump

; SCI_EN follows the SMI commands
	mov dx,[cnt]
	in ax,dx
	and al,1
	mov dx,m_sci0
	call result
	call acpi_on
	mov dx,[cnt]
	in ax,dx
	and al,1
	xor al,1
	mov dx,m_sci1
	call result

; byte, word and dword access to the enable register
	mov dx,[evt]
	add dx,2
	mov ax,0120h
	out dx,ax
	xor bl,bl
	in al,dx
	cmp al,20h
	setne bl
	inc dx
	in al,dx
	cmp al,01h
	setne al
	or bl,al
	mov al,04h
	out dx,al
	dec dx
	in ax,dx
	cmp ax,0420h
	setne al
	or bl,al
	sub dx,2
	in eax,dx
	shr eax,16
	cmp ax,0420h
	setne al
	or al,bl
	mov dx,m_width
	call result
	mov dx,[evt]
	add dx,2
	xor ax,ax
	out dx,ax

; GPE0 block: Windows 98 needs one. The enable register keeps its value and nothing is signalled
	mov esi,[facp]
	call gpeinfo
	mov dx,m_gpe
	call result

; the timer stays in 24 bits and TMR_STS comes about every 2.34 seconds (43 BIOS ticks)
	mov dx,[evt]
	mov ax,1
	out dx,ax
	mov byte [hits],0
	add dx,2
	mov ax,1			; TMR_EN
	out dx,ax
	call waithit
	mov [t0],eax
	call waithit
	sub eax,[t0]
	sub eax,41
	cmp eax,4
	seta al
	mov dx,m_tmr
	call result
	mov dx,[tmr]
	in eax,dx
	shr eax,24
	mov dx,m_tmr24
	call result

; the SCI is released once the status is cleared: one interrupt for each event
	mov al,[hits]
	sub al,2
	mov dx,m_once
	call result
	mov al,0Ah			; slave PIC IRR
	out 0A0h,al
	in al,0A0h
	mov cl,[irq]
	and cl,7
	shr al,cl
	and al,1
	mov dx,m_low
	call result
	mov dx,[evt]
	add dx,2
	xor ax,ax
	out dx,ax
	call acpi_off
	call unhook
	mov ax,4C00h
	int 21h

button:	call acpi_on
	mov dx,[evt]
	mov ax,0100h
	out dx,ax
	add dx,2
	mov ax,0100h			; PWRBTN_EN
	out dx,ax
	mov dx,m_press
	mov ah,9
	int 21h
	call ticks
	mov ebx,eax
.w:	cmp byte [hits],0
	jne .hit
	call ticks
	sub eax,ebx
	cmp eax,182
	jb .w
.hit:	mov al,[hits]
	dec al
	mov dx,m_btn
	call result
	mov ax,[last]
	and ah,1
	xor ah,1
	mov al,ah
	mov dx,m_sts
	call result
	call acpi_off
	call unhook
	mov ax,4C00h
	int 21h

; Every value differs from the one after a reset. A state saved while this runs is loaded into another DOSBox-X,
; the program goes on there and finds everything as it was.
state:	call acpi_on
	mov dx,[cnt]
	mov ax,(3 << 10) | 2		; SLP_TYP without SLP_EN, BM_RLD
	out dx,ax
	mov esi,[facp]
	a32 mov edx,[fs:esi+80]		; GPE0_BLK
	add dx,2
	mov [gpe],dx
	mov ax,5AA5h
	out dx,ax
	a32 mov esi,[fs:esi+36]		; FACS
	mov [facs],esi
	a32 mov dword [fs:esi+16],2	; global lock: owned
	mov dx,[evt]
	mov ax,1
	out dx,ax
	add dx,2
	mov ax,0101h			; PWRBTN_EN, TMR_EN
	out dx,ax
	mov dx,m_save
	mov ah,9
	int 21h
	call waithit
	mov [t0],eax
	mov byte [hits],0
.w:	call ticks
	sub eax,[t0]
	cmp eax,43*6+21			; six more TMR_STS, and half of the time to the next
	jb .w
	mov al,[hits]
	sub al,6
	mov dx,m_shits
	call result
	mov dx,[cnt]
	in ax,dx
	and ax,1C03h
	cmp ax,(3 << 10) | 3
	setne al
	mov dx,m_scnt
	call result
	mov dx,[evt]
	add dx,2
	in ax,dx
	cmp ax,0101h
	setne al
	mov dx,m_sen
	call result
	mov dx,[gpe]
	in ax,dx
	cmp ax,5AA5h
	setne al
	mov dx,m_sgpe
	call result
	call unreal
	mov esi,[facs]
	a32 cmp dword [fs:esi],'FACS'
	setne bl
	a32 cmp dword [fs:esi+16],2
	setne al
	or al,bl
	a32 mov dword [fs:esi+16],0
	mov dx,m_slock
	call result
	mov dx,[gpe]
	xor ax,ax
	out dx,ax
	mov dx,[evt]
	add dx,2
	out dx,ax
	call acpi_off
	call unhook
	mov ax,4C00h
	int 21h

poweroff:
	call acpi_on
	mov dx,m_off
	mov ah,9
	int 21h
	mov dx,[cnt]
	in ax,dx
	and ax,0E3FFh
	or ax,(5 << 10) | 2000h		; SLP_TYP of _S5 in the DSDT, SLP_EN
	out dx,ax
	mov cx,100
.w:	hlt
	loop .w
	mov dx,m_still
	jmp die

; S1 with the interrupts off, as an operating system does it: wake by the power button or the keyboard
standby:
	call acpi_on
	mov dx,m_stby
	mov ah,9
	int 21h
	cli
	mov dx,[evt]
	mov eax,0100FFFFh		; clear the status, PWRBTN_EN
	out dx,eax
	mov esi,[facp]
	a32 mov dx,[fs:esi+80]		; GPE0: clear the status, enable the keyboard event (_PRW in the DSDT)
	mov eax,0008FFFFh
	out dx,eax
	mov [gpe],dx
	mov dx,[cnt]
	in ax,dx
	and ax,0C3FFh
	or ax,(1 << 10) | 2000h		; SLP_TYP of _S1, SLP_EN
	out dx,ax
	mov dx,[evt]
	in ax,dx
	mov [last],ax			; must not have WAK_STS yet
.w:	in ax,dx
	test ah,80h
	jz .w
	mov bx,ax
	out dx,ax			; clear
	in ax,dx
	mov cx,ax
	mov dx,[gpe]
	in ax,dx
	mov si,ax
	out dx,ax
	xor eax,eax
	in ax,dx
	or cx,ax			; all clear now
	xor eax,eax
	out dx,eax			; events off
	sti
	push cx
	push si
	push bx
	mov al,[last+1]
	and al,80h
	mov dx,m_slept
	call result
	pop bx
	pop si
	mov dx,m_wbtn
	test bh,1
	jnz .src
	mov dx,m_wkey
	test si,8
	jnz .src
	mov dx,m_wnone
.src:	mov ah,9
	int 21h
	pop cx
	mov al,cl
	or al,ch
	mov dx,m_wclr
	call result
	call acpi_off
	call unhook
	mov ax,4C00h
	int 21h

die:	mov ah,9
	int 21h
	mov ax,4C01h
	int 21h

; wait for the next SCI; returns the BIOS tick count
waithit:
	mov bl,[hits]
.w:	cmp bl,[hits]
	je .w
ticks:	push es
	xor ax,ax
	mov es,ax
	mov eax,[es:46Ch]
	pop es
	ret

acpi_on:
	mov dx,[smip]
	mov al,[enab]
	out dx,al
	ret
acpi_off:
	mov dx,[smip]
	mov al,[disb]
	out dx,al
	ret

; SCI handler: remember and clear the status
sci:	push ax
	push dx
	push ds
	push cs
	pop ds
	mov dx,[evt]
	in ax,dx
	mov [last],ax
	out dx,ax
	inc byte [hits]
	mov al,20h
	out 0A0h,al
	out 20h,al
	pop ds
	pop dx
	pop ax
	iret

hook:	mov al,[irq]
	add al,70h-8
	mov [vec],al
	mov ah,35h
	int 21h
	mov [old],bx
	mov [old+2],es
	push cs
	pop es
	mov dx,sci
	mov ah,25h
	mov al,[vec]
	int 21h
	mov cl,[irq]
	and cl,7
	mov ah,1
	shl ah,cl
	not ah
	in al,0A1h
	mov [mask],al
	and al,ah
	out 0A1h,al
	ret
unhook:	mov al,[mask]
	out 0A1h,al
	push ds
	mov al,[vec]
	mov ah,25h
	lds dx,[old]
	int 21h
	pop ds
	ret

; al = sum of ecx bytes at fs:esi
sum:	push esi
	xor al,al
.l:	a32 add al,[fs:esi]
	inc esi
	dec ecx
	jnz .l
	pop esi
	ret

; print the text at dx and OK if al = 0, FAIL if not
result:	push ax
	mov ah,9
	int 21h
	pop ax
	mov dx,m_ok
	or al,al
	jz .p
	mov dx,m_fail
.p:	mov ah,9
	int 21h
	ret

; write the table at fs:esi to the file dx
; al = 0 if the FACP has a GPE0 block with a working enable register and a clear status
gpeinfo:
	a32 mov dx,[fs:esi+80]		; GPE0_BLK
	a32 mov bl,[fs:esi+92]		; GPE0_BLK_LEN
	mov al,1
	cmp bl,2
	jb .done
	xor bh,bh
	shr bx,1			; the second half is the enable register
	in al,dx
	mov cl,al
	add dx,bx
	mov al,5Ah
	out dx,al
	in al,dx
	xor al,5Ah
	or cl,al
	xor al,al
	out dx,al
	mov al,cl
.done:	ret

dump:	mov ah,3Ch
	xor cx,cx
	int 21h
	jc .x
	mov bx,ax
	a32 mov ecx,[fs:esi+4]
	cmp ecx,8000h
	ja .c
	mov di,buf
	push cx
.l:	a32 mov al,[fs:esi]
	inc esi
	stosb
	loop .l
	pop cx
	mov dx,buf
	mov ah,40h
	int 21h
.c:	mov ah,3Eh
	int 21h
.x:	ret

; fs = segment 0 with a 4GB limit
unreal:	xor eax,eax
	mov ax,cs
	shl eax,4
	add eax,gdt
	mov [gdtr+2],eax
	cli
	lgdt [gdtr]
	mov eax,cr0
	or al,1
	mov cr0,eax
	jmp $+2
	mov bx,8
	mov fs,bx
	and al,0FEh
	mov cr0,eax
	jmp $+2
	xor bx,bx
	mov fs,bx
	sti
	mov ax,2401h			; A20 on
	int 15h
	ret

gdt:	dq 0
	db 0FFh,0FFh,0,0,0,92h,0CFh,0
gdtr:	dw 15
	dd 0

m_norsd	db 'No RSD PTR: ACPI is off',13,10,'$'
m_nofacp db 'No FACP',13,10,'$'
m_rsdp	db 'RSD PTR checksum: $'
m_rsdt	db 'RSDT checksum: $'
m_facp	db 'FACP checksum: $'
m_dsdt	db 'DSDT checksum: $'
m_e820	db 'Tables in ACPI memory (E820h): $'
m_sci0	db 'SCI_EN off at start: $'
m_sci1	db 'SCI_EN after ACPI_ENABLE: $'
m_width	db 'PM1 enable by byte/word/dword: $'
m_gpe	db 'GPE0 block: $'
m_tmr	db 'TMR_STS interval: $'
m_tmr24	db 'PM timer in 24 bits: $'
m_once	db 'One SCI for each event: $'
m_low	db 'SCI released: $'
m_press	db 'Waiting for the power button',13,10,'$'
m_btn	db 'Power button, one SCI: $'
m_sts	db 'PWRBTN_STS: $'
m_off	db 'Powering off',13,10,'$'
m_still	db 'Power off: FAIL',13,10,'$'
m_save	db 'Registers set, load a save state within 15 seconds',13,10,'$'
m_shits	db 'SCI from the PM timer: $'
m_scnt	db 'PM1 control: $'
m_sen	db 'PM1 enable: $'
m_sgpe	db 'GPE0 enable: $'
m_slock	db 'Global lock in the FACS: $'
m_stby	db 'Standby (S1), wake with a key or the power button',13,10,'$'
m_slept	db 'Slept until the wake event: $'
m_wbtn	db 'Woken by the power button: OK',13,10,'$'
m_wkey	db 'Woken by the keyboard: OK',13,10,'$'
m_wnone	db 'Woken by an unknown event: FAIL',13,10,'$'
m_wclr	db 'Wake status cleared: $'
m_ok	db 'OK',13,10,'$'
m_fail	db 'FAIL',13,10,'$'
f_facp	db 'FACP.AML',0
f_dsdt	db 'DSDT.AML',0

	section .bss
mode	resb 1
rsdt	resd 1
facp	resd 1
dsdt	resd 1
t0	resd 1
facs	resd 1
evt	resw 1
cnt	resw 1
tmr	resw 1
gpe	resw 1
smip	resw 1
last	resw 1
old	resw 2
enab	resb 1
disb	resb 1
irq	resb 1
vec	resb 1
mask	resb 1
hits	resb 1
buf	resb 8000h
