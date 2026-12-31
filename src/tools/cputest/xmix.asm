; XMIX: x87 and MMX use the same registers. 40 rounds with other numbers go from x87 to MMX and back, with and
; without EMMS, and print a checksum of all results, status words and FNSAVE images. Needs a CPU with MMX.
; The same on core=kvm (Zen 4).
org 100h
cpu 686
	push cs
	pop es
	cld
	xor bp,bp
main:
	mov di,buf
	mov cx,200
	xor ax,ax
	rep stosw
	mov di,buf
	fninit
	fild word [n]
	fld1
	fldpi
	movq mm0,[d1]		; x87 to MMX, tag all valid
	paddd mm0,[d2]
	movq mm3,mm0
	movq [di],mm3
	fnsave [di+8]		; exponents FFFF
	frstor [di+8]
	fstp tword [di+120]	; ST0 = NaN from MMX
	fnstsw [di+130]
	emms
	fld1			; MMX to x87
	fild word [n]
	fadd st0,st1
	fst qword [di+132]
	fstp tword [di+140]
	fistp word [di+150]
	fnstenv [di+152]
	movq mm1,[d2]
	movd [di+180],mm1
	pxor mm7,mm1
	fnstcw [di+184]
	fxch st3
	fstp tword [di+186]
	fnstsw [di+196]
	fnsave [di+200]
	fninit
	fldpi
	fmul dword [f]
	fstp qword [di+310]
	emms
	mov si,buf
	mov cx,320
	call sum
	call prt
	add word [n],777
	add dword [d1],12345677h
	inc bp
	cmp bp,40
	jb main
	mov ax,4c00h
	int 21h
sum:	xor eax,eax
	xor ebx,ebx
.l:	lodsb
	rol ebx,5
	xor bl,al
	add ebx,9e3779b9h
	loop .l
	ret
prt:	mov cx,8
.p:	rol ebx,4
	mov al,bl
	and al,15
	add al,'0'
	cmp al,'9'
	jbe .o
	add al,7
.o:	mov dl,al
	mov ah,2
	int 21h
	loop .p
	mov dl,13
	int 21h
	mov dl,10
	int 21h
	ret
align 8
d1 dq 1122334455667788h
d2 dq 0102030405060708h
f dd 1.5
n dw 5
buf:
