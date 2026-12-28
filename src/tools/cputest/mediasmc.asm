; Stores of MMX and SSE registers that change the instructions right after them: the
; new ones have to run (all CPUs from the Pentium do that). Every line is the sum of 40
; rounds, the instruction gets another immediate each time. Needs a CPU with SSE.
	org 100h
	cpu katmai
	bits 16
	mov	eax,cr4
	or	eax,600h
	mov	cr4,eax
%macro T 2+			; label of the instruction to change, the store
	xor	ebx,ebx
	mov	cx,40
%%l:	mov	ax,cx
	imul	ax,ax,77
	shl	eax,16
	mov	ax,0c381h	; 81 C3 iw: add bx,iw
	mov	[val],eax
	mov	dword [val+4],90909090h
	mov	dword [val+8],90909090h
	mov	dword [val+12],90909090h
	movq	mm0,[val]
	movups	xmm0,[val]
	mov	edx,eax
	%2
	align	16,nop
%1:	add	bx,1234h
	times 12 nop
	dec	cx
	jnz	near %%l
	emms
	call	hex
%endmacro
	T a1,movq [a1],mm0
	T a2,movntq [a2],mm0
	T a3,movd [a3],mm0
	T a4,movups [a4],xmm0
	T a5,movaps [a5],xmm0
	T a6,movntps [a6],xmm0
	T a7,movlps [a7],xmm0
	T a8,movss [a8],xmm0
	T a9,mov [a9],edx
	int	20h
hex:	mov	cx,4
.n:	rol	bx,4
	mov	al,bl
	and	al,15
	add	al,'0'
	cmp	al,'9'
	jbe	.o
	add	al,7
.o:	mov	dl,al
	mov	ah,2
	int	21h
	loop	.n
	mov	dl,13
	int	21h
	mov	dl,10
	int	21h
	ret
	align	16
val:	times 16 db 0
