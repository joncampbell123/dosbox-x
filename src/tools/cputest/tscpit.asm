; TSCPIT: does the TSC run at the same rate during the first milliseconds of polling the PIT as later?
; Linux measures its CPU speed that way in 5 ms. Under core=kvm the TSC is the host's and the emulated time is not, and
; with cycles=max it saw 18 GHz instead of 4 in most starts. Counts of the TSC for 256 counts of PIT channel 2 (215 us):
; the median of 24 steps right after a second without port I/O, and the average of 16 turns of the counter (0.9 s).
; Prints both in MHz and PASS if they are less than a factor of 2 apart. nasm -f bin
	org 100h
	cpu 586
	in al,61h
	and al,0FDh			; gate of channel 2 on, speaker off
	or al,1
	out 61h,al
	xor ax,ax
	mov es,ax
	mov edx,[es:46Ch]		; let the cycles of a guest without exits settle: about 1 s
	add edx,18
.idle:	cmp [es:46Ch],edx
	jb .idle
	push ds
	pop es
	mov al,0B0h			; channel 2, mode 0, counts down from FFFFh and goes on
	out 43h,al
	mov al,0FFh
	out 42h,al
	out 42h,al

	mov bl,0FEh
	mov di,steps
	mov cx,25
.step:	call edge
	stosd
	dec bl
	loop .step
	mov si,steps
	mov cx,24
.diff:	mov eax,[si+4]
	sub eax,[si]
	mov [si],eax
	add si,4
	loop .diff

	mov bl,0FEh
	call edge2
	mov [start],eax
	mov [start+4],edx
	mov cx,16
.turn:	mov bl,80h
	call edge2
	mov bl,0FEh
	call edge2
	loop .turn
	sub eax,[start]
	sbb edx,[start+4]
	mov ecx,4096			; 16 turns of 256 steps
	div ecx
	mov [r_long],eax

	mov dx,23			; sort the steps, 24 of them
.pass:	mov si,steps
	mov cx,23
.cmp:	mov eax,[si]
	cmp eax,[si+4]
	jbe .next
	xchg eax,[si+4]
	mov [si],eax
.next:	add si,4
	loop .cmp
	dec dx
	jnz .pass
	mov eax,[steps+12*4]
	mov [r_short],eax

	mov dx,m_short
	mov eax,[r_short]
	call show
	mov dx,m_long
	mov eax,[r_long]
	call show
	mov eax,[r_short]
	mov ebx,[r_long]
	lea ecx,[ebx*2]
	cmp eax,ecx
	ja .fail
	lea ecx,[eax*2]
	cmp ebx,ecx
	ja .fail
	mov dx,m_pass
	mov al,0
	jmp .end
.fail:	mov dx,m_fail
	mov al,1
.end:	push ax
	mov ah,9
	int 21h
	pop ax
	mov ah,4Ch
	int 21h

; wait until the high byte of the counter is BL: EDX:EAX = the TSC then
edge:	in al,42h
	in al,42h
	cmp al,bl
	jne edge
	rdtsc
	ret
; the same, but BL or up to 7 less, if the host was away at the exact one
edge2:	in al,42h
	in al,42h
	mov ah,bl
	sub ah,al
	cmp ah,7
	ja edge2
	rdtsc
	ret

show:	push eax
	mov ah,9
	int 21h
	pop eax
	xor edx,edx
	mov ecx,215			; us
	div ecx
	mov bx,10
	xor cx,cx
.d:	xor dx,dx
	div bx
	push dx
	inc cx
	test ax,ax
	jnz .d
.p:	pop dx
	add dl,'0'
	mov ah,2
	int 21h
	loop .p
	ret

m_short	db 'first milliseconds: $'
m_long	db 13,10,'0.9 s: $'
m_pass	db 13,10,'PASS',13,10,'$'
m_fail	db 13,10,'FAIL',13,10,'$'
	align 4
r_short	dd 0
r_long	dd 0
start	dd 0,0
steps:
