; TSCVGA: does the TSC keep its rate against the PIT while a program draws in video memory?
; Under core=kvm DOSBox-X runs the guest on an emulated core then, where the emulated time comes in bursts. With the TSC of
; the host there, Linux measured 0.4 to 2 GHz at its start instead of 4. 120 rounds draw in a 16-colour mode and compare
; the TSC with 8.6 ms of PIT channel 2. Prints the lowest, the average and the highest rate in MHz, how often the TSC went
; back, and PASS if at most 1 round is more than a factor of 1.5 away from the average. nasm -f bin
	org 100h
	cpu 586
ROUNDS	equ 120
	mov ax,12h
	int 10h
	in al,61h
	and al,0FDh			; gate of channel 2 on, speaker off
	or al,1
	out 61h,al
	mov di,rates
	mov cx,ROUNDS
.round:	push cx
	push di
	mov ax,0A000h
	mov es,ax
	mov bp,4
.draw:	xor di,di			; OR into video memory: a read and a write each
	mov cx,1500
.byte:	or byte [es:di],55h
	inc di
	loop .byte
	call tsc
	dec bp
	jnz .draw

	mov al,0B0h			; channel 2, mode 0, counts down from FFFFh
	out 43h,al
	mov al,0FFh
	out 42h,al
	out 42h,al
	mov bl,0F8h
	call edge
	mov [start],eax
	mov [start+4],edx
	mov bl,0D0h
	call edge
	sub eax,[start]
	sbb edx,[start+4]
	mov ecx,8582			; microseconds of 28h * 256 counts
	div ecx
	pop di
	pop cx
	push ds
	pop es
	stosd
	loop .round

	mov ax,3
	int 10h
	mov si,rates			; lowest, highest, average
	mov cx,ROUNDS
	mov ebx,0FFFFFFFFh
	xor edx,edx
	xor ebp,ebp
.stat:	lodsd
	add ebp,eax
	cmp eax,ebx
	jae .nl
	mov ebx,eax
.nl:	cmp eax,edx
	jbe .nh
	mov edx,eax
.nh:	loop .stat
	mov [low],ebx
	mov [high],edx
	mov eax,ebp
	xor edx,edx
	mov ebx,ROUNDS
	div ebx
	mov [avg],eax

	mov si,rates			; rounds that are far away from it
	mov cx,ROUNDS
	xor bp,bp
.far:	lodsd
	lea ebx,[eax*3]
	mov edx,[avg]
	shl edx,1
	cmp ebx,edx			; 1.5 * rate < average
	jb .bad
	lea ebx,[eax*2]
	lea edx,[edx+edx*2]
	shr edx,1
	cmp ebx,edx			; rate > 1.5 * average
	jbe .good
.bad:	inc bp
.good:	loop .far

	mov si,m_low
	mov eax,[low]
	call show
	mov si,m_avg
	mov eax,[avg]
	call show
	mov si,m_high
	mov eax,[high]
	call show
	mov si,m_far
	movzx eax,bp
	call show
	mov si,m_back
	movzx eax,word [backs]
	call show
	mov dx,m_pass
	mov al,0
	cmp bp,1
	ja .fail
	cmp word [backs],0
	je .end
.fail:	mov dx,m_fail
	mov al,1
.end:	push ax
	mov ah,9
	int 21h
	pop ax
	mov ah,4Ch
	int 21h

; wait until the high byte of the counter is BL or less: EDX:EAX = the TSC then
edge:	call tsc
	in al,42h
	in al,42h
	cmp al,bl
	ja edge
; EDX:EAX = the TSC, counts how often it went back
tsc:	rdtsc
	push eax
	push edx
	sub eax,[last]
	sbb edx,[last+4]
	jns .ok
	inc word [backs]
.ok:	pop edx
	pop eax
	mov [last],eax
	mov [last+4],edx
	ret

; print the text at SI and EAX
show:	push eax
	mov dx,si
	mov ah,9
	int 21h
	pop eax
	mov di,digits
	mov ebx,10
.digit:	xor edx,edx
	div ebx
	add dl,'0'
	dec di
	mov [di],dl
	test eax,eax
	jnz .digit
	mov dx,di
	mov ah,9
	int 21h
	ret

m_low	db 'TSC while drawing, MHz: lowest $'
m_avg	db ', average $'
m_high	db ', highest $'
m_far	db ', far off $'
m_back	db ', went back $'
m_pass	db 13,10,'PASS',13,10,'$'
m_fail	db 13,10,'FAIL',13,10,'$'
	times 10 db 0
digits	db '$'
backs	dw 0
last	dd 0,0
start	dd 0,0
low	dd 0
high	dd 0
avg	dd 0
rates:
