; REBOOT.COM for timelimit.py: restarts the PC after three seconds.
	org	100h
	mov	ax,40h
	mov	es,ax
	mov	bx,[es:6Ch]
wait3:	mov	ax,[es:6Ch]
	sub	ax,bx
	cmp	ax,55
	jb	wait3
	jmp	0FFFFh:0
