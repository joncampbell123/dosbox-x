# KBD8042: output buffer of the keyboard controller

`kbd8042.asm` (DOS, `nasm -f bin -o KBD8042.COM kbd8042.asm`) checks the one byte
output buffer behind ports 60h/64h: an answer of the controller is not overwritten
by a scan code or by the next answer, the waiting byte follows when port 60h is
read, IRQ 1 comes when it is enabled with a byte waiting, a keyboard reset
answers FAh, AAh and nothing else, and command D3h (write to the mouse output
buffer) takes one byte only (skipped without a mouse port). No key has to be
pressed. Prints PASS or FAIL for each check. It has not run on a real machine.

# PAUSEKEY: the end of the Pause key's wait

`pausekey.asm` (DOS, `nasm -f bin -o PAUSEKEY.COM pausekey.asm`) sends the end of the
Pause key's scan code to the BIOS and then one of 54 keys: each has to end the wait,
must not be entered itself, and the next key has to be. No key has to be pressed. Prints
the scan codes of the keys that fail and FAIL, or PASS, after about 20 seconds. Run it with
several layouts (`keyboardlayout=us`, `gr` and `fr` in `[dos]`): until 2026-12-30 the keys
that the layout translates did not end the wait. It has not run on a real machine.

# PC98FULL: the PC-98 key buffer with all 16 keys in use

`pc98full.asm` (MS-DOS on PC-98, `nasm -f bin -o PC98FULL.COM pc98full.asm`) puts 16 keys
into the buffer at 0050:0002 and reads them back with INT 18h, for each place where the buffer
can start, then reads and empties a full buffer with DOS. No key has to be pressed. Prints PASS
or FAIL; if it waits for a key, that is a failure too: until 2026-12-31 the keys of a full
buffer were lost. It has not run on a real machine.
