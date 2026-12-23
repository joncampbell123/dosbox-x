# KBD8042: output buffer of the keyboard controller

`kbd8042.asm` (DOS, `nasm -f bin -o KBD8042.COM kbd8042.asm`) checks the one byte
output buffer behind ports 60h/64h: an answer of the controller is not overwritten
by a scan code or by the next answer, the waiting byte follows when port 60h is
read, IRQ 1 comes when it is enabled with a byte waiting, a keyboard reset
answers FAh, AAh and nothing else, and command D3h (write to the mouse output
buffer) takes one byte only (skipped without a mouse port). No key has to be
pressed. Prints PASS or FAIL for each check. It has not run on a real machine.
