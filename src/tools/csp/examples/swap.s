; swap.s: minimal SB16 CSP program for st18asm.py. Plays DMA audio with the left and right channels swapped and
; echoes every mailbox word (DSP 05h a b, then 03h reads back a). Assemble: st18asm.py -o SWAP.CSP swap.s
.id 0123

        B ALWAYS start          ; 0 reset
        BC ALWAYS NONE RTI      ; 1 unused
        BC ALWAYS NONE RTI      ; 2 ADC sample tick (recording): nothing to do
        B ALWAYS tick           ; 3 playback sample tick
        B ALWAYS mail           ; 4 mailbox command (host wrote register 81h)
        BC ALWAYS NONE RTI      ; 5 host read register 80h

start:  INI E1=#808 MODE=REAL SAT
        OPIM TRAB(L,R)->A L=T R=#aaaa
        OPIN NOP(L,R)->D L=T R=[X0] Z=A Z->[E1]   ; ERAM 808h = AAAAh: the DSP accepts the download
w3:     B NOT BE3 w3
w5:     B NOT BE5 w5
        RINI r2=#030000         ; as Creative's programs before their idle loop (interrupt enable?)
idle:   B ALWAYS idle           ; idle loop: everything else runs in interrupts

tick:   OPDI TRAA(L,R)->A L=E[800] R=[X0] Z=D     ; first DMA word of the frame (left)
        SVR A [805] mid=0 ->E                     ; to the right DAC
        OPDI TRAA(L,R)->A L=E[801] R=[X0] Z=D     ; second DMA word (right)
        SVR A [804] mid=0 ->E                     ; to the left DAC
        BC ALWAYS NONE RTI

mail:   OPDI TRAA(L,R)->A L=E[808] R=[X0] Z=D     ; the mailbox word
        SVR A [808] mid=0 ->E                     ; back to the host
        BC ALWAYS NONE RTI
