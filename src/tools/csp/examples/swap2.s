; swap2.s: examples/swap.s written with st18asm.py's shorthands; assembles to the same words.
.id 0123

        jmp start               ; 0 reset
        rti                     ; 1 unused
        rti                     ; 2 ADC sample tick (recording): nothing to do
        jmp tick                ; 3 playback sample tick
        jmp mail                ; 4 mailbox command (host wrote register 81h)
        rti                     ; 5 host read register 80h

start:  ptr E1, #808
        ldi A, #aaaa
        OPIN NOP(L,R)->D L=T R=[X0] Z=A Z->[E1]   ; ERAM 808h = AAAAh (no shorthand for stores through pointers)
w3:     jifnot BE3, w3
w5:     jifnot BE5, w5
        RINI r2=#030000         ; as Creative's programs before their idle loop (interrupt enable?)
        idle                    ; everything else runs in interrupts

tick:   ld A, E[800]            ; first DMA word of the frame (left)
        st A, E[805]            ; to the right DAC
        ld A, E[801]            ; second DMA word (right)
        st A, E[804]            ; to the left DAC
        rti

mail:   ld A, E[808]            ; the mailbox word
        st A, E[808]            ; back to the host
        rti
