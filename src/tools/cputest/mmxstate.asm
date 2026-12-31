; MMXSTATE: the status word of the x87 FPU after a change to MMX state.
; First line: FLD1, a conversion with an MMX register, FLD1. MMX state means TOP is 0 and all registers are used, so the
; second FLD1 is a stack overflow (3A41), without it 3000. Second line: what FNCLEX leaves.
; Needs a CPU with SSE2. The same on core=kvm (Zen 4).
	org 100h
	bits 16
	mov eax, cr4
	or eax, 600h
	mov cr4, eax
	xorps xmm0, xmm0
	fninit
	fld1
	cvtpi2ps xmm0,mm1		; CVTPI2PS xmm, mm
	fld1
	call show
	fninit
	fld1
	cvtpi2ps xmm0,[buf]		; CVTPI2PS xmm, m64: no MMX state
	fld1
	call show
	fninit
	fld1
	cvtps2pi mm1,xmm0		; CVTPS2PI
	fld1
	call show
	fninit
	fld1
	cvtpi2pd xmm0,mm1		; CVTPI2PD xmm, mm
	fld1
	call show
	fninit
	fld1
	cvtpi2pd xmm0,[buf]		; CVTPI2PD xmm, m64: no MMX state
	fld1
	call show
	fninit
	fld1
	cvtpd2pi mm1,xmm0		; CVTPD2PI
	fld1
	call show
	fninit
	fld1
	cvttpd2pi mm1,xmm0		; CVTTPD2PI
	fld1
	call show
	call newline
	fninit
	pcmpeqb mm1, mm1
	fld1
	call show
	fninit
	pcmpeqb mm1, mm1
	fld1
	fnclex		; FNCLEX clears SF, not C1
	call show
	fninit
	pcmpeqb mm1, mm1
	fld1
	fldz
	fnclex
	call show
	fninit
	pcmpeqb mm1, mm1
	fld1
	fxam
	fnclex
	call show
	call newline
	mov ax, 4C00h
	int 21h

show:	fnstsw ax
	fninit
	mov bx, ax
	mov cx, 4
.h:	rol bx, 4
	mov al, bl
	and al, 15
	cmp al, 10
	sbb al, 69h
	das
	mov dl, al
	mov ah, 2
	int 21h
	loop .h
	mov dl, ' '
	mov ah, 2
	int 21h
	ret

newline: mov ah, 2
	mov dl, 13
	int 21h
	mov dl, 10
	int 21h
	ret

	align 8
buf:	dd 1, 2
