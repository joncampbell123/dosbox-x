AM_CPPFLAGS = -I$(top_srcdir)/include -I$(top_srcdir)/src/aviwriter -I$(top_srcdir)/src/hardware/snd_pc98/sound -I$(top_srcdir)/src/hardware/snd_pc98/common -I$(top_srcdir)/src/hardware/snd_pc98/generic -I$(top_srcdir)/src/hardware/snd_pc98/sound/getsnd -I$(top_srcdir)/src/hardware/snd_pc98/x11 -I$(top_srcdir)/src/hardware/snd_pc98/cbus -I$(top_srcdir)/src

SUBDIRS = serialport parport reSID mame

EXTRA_DIST = opl.cpp opl.h adlib.h dbopl.h hardopl.h pci_devices.h voodoo_types.h voodoo_def.h voodoo_data.h \
             voodoo_interface.h voodoo_emu.h voodoo_vogl.h voodoo_opengl.h voodoo_vulkan.h voodoo_d3d.h voodoo_d3d11.h voodoo_metal.h voodoo_hw.h mic_input.h
EXTRA_DIST += pc98_c86ctl.h

noinst_LIBRARIES = libhardware.a

libhardware_a_SOURCES = adlib.cpp dma.cpp gameblaster.cpp hardware.cpp imfc.cpp iohandler.cpp joystick.cpp keyboard.cpp \
			memory.cpp mixer.cpp pcspeaker.cpp pci_bus.cpp pic.cpp sb16_csp.cpp sblaster.cpp tandy_sound.cpp timer.cpp \
			vga.cpp vga_attr.cpp vga_crtc.cpp vga_dac.cpp vga_draw.cpp vga_gfx.cpp vga_other.cpp \
			vga_memory.cpp vga_misc.cpp vga_seq.cpp vga_xga.cpp vga_s3.cpp vga_s3d.cpp vga_tseng.cpp vga_paradise.cpp \
			cmos.cpp cqm.c disney.cpp pas.cpp pasdrv.cpp gus.cpp mpu401.cpp ipx.cpp ipxserver.cpp ne2000.cpp rtl8139.cpp rtl8139.h dosnet.cpp dosnet.h pktdrv.cpp ndis.cpp odi.cpp hardopl.cpp dbopl.cpp innova.cpp cs4231.cpp emu8k.cpp wss.cpp audiopci.cpp emu10k1.cpp ac97.cpp hdaudio.cpp scsi.cpp aspi.cpp ahci.cpp apic.cpp hpet.cpp usb.cpp usb_ohci.cpp usb_uhci.cpp usb_ehci.cpp usb_xhci.cpp usb_tablet.cpp pc88.cpp pc88_dosbox.cpp dongle.cpp \
			voodoo.cpp voodoo_interface.cpp voodoo_emu.cpp ps1_sound.cpp sn76496.h ide.cpp floppy.cpp voodoo_vogl.cpp voodoo_opengl.cpp voodoo_vulkan.cpp voodoo_d3d.cpp voodoo_d3d11.cpp \
			nukedopl.cpp pc98.cpp vga_pc98_gdc.cpp vga_pc98_gdc_draw.cpp vga_pc98_dac.cpp vga_pc98_crtc.cpp vga_pc98_cg.cpp \
			vga_pc98_egc.cpp pc98_fm.cpp glide.cpp vga_ati.cpp vga_mach8.cpp pc98_artic.cpp mic_input.cpp mic_input_alsa.cpp mic_input_coreaudio.cpp mic_input_win32.cpp \
			snd_pc98/sound/opngenc.c snd_pc98/sound/opngeng.c snd_pc98/sound/pcm86c.c snd_pc98/sound/pcm86g.c \
			snd_pc98/sound/tms3631c.c snd_pc98/sound/tms3631g.c snd_pc98/sound/psggenc.c snd_pc98/sound/psggeng.c \
			snd_pc98/common/parts.c snd_pc98/generic/keydisp.c snd_pc98/sound/adpcmc.c snd_pc98/sound/adpcmg.c \
			snd_pc98/sound/rhythmc.c snd_pc98/sound/sound.c snd_pc98/sound/getsnd/getwave.c snd_pc98/sound/getsnd/getsmix.c \
			snd_pc98/sound/getsnd/getsnd.c snd_pc98/x11/dosio.c snd_pc98/sound/fmboard.c snd_pc98/sound/soundrom.c \
			snd_pc98/cbus/board86.c snd_pc98/cbus/pcm86io.c snd_pc98/sound/fmtimer.c snd_pc98/cbus/board26k.c 8255.cpp opl2board/opl2board.cpp opl3duoboard/opl3duoboard.cpp \
			RetroWaveLib/Board/OPL3.c \
			RetroWaveLib/Platform/Win32_SerialPort.c \
			RetroWaveLib/Platform/POSIX_SerialPort.c \
			RetroWaveLib/Platform/Linux_SPI.c \
			RetroWaveLib/Protocol/Serial.c \
			RetroWaveLib/RetroWave_DOSBoX.cpp \
			RetroWaveLib/RetroWave.c \
			esfmu/esfm.c \
			esfmu/esfm_registers.c

if C_METAL
libhardware_a_SOURCES += voodoo_metal.mm
endif
