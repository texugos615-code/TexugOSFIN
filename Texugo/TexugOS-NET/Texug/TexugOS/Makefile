CC := gcc
AS := as
LD := ld
OBJCOPY := objcopy
PYTHON := python3
XORRISO ?= xorriso
BUILD := build
RTL8192SE_FIRMWARE ?= $(wildcard $(BUILD)/rtl8192sefw.bin)
RTL8192SE_FIRMWARE_ARG = $(if $(strip $(RTL8192SE_FIRMWARE)),--rtl8192se-firmware "$(RTL8192SE_FIRMWARE)")
WINVM_EXE ?= $(wildcard $(BUILD)/DOOM.EXE)
WINVM_EXE_ARG = $(if $(strip $(WINVM_EXE)),--exe-file "$(WINVM_EXE)")
DOOM_WAD ?= $(wildcard DOOMWAD/DOOM1.WAD)
DOOM_WAD_ARG = $(if $(strip $(DOOM_WAD)),--iwad-file "$(DOOM_WAD)")
BIOS_DISK ?= 0
# TBS (menu de boot): segundos de espera antes de iniciar a entrada padrao.
# 0 = nao mostra o menu (Shift pressionado no boot o mostra).
TBS_TIMEOUT ?= 5
TBS_DEFAULT ?= 0

CFLAGS := -m32 -std=c11 -O2 -Wall -Wextra -Werror -ffreestanding \
	-fno-pie -fno-pic -fno-stack-protector -fno-builtin
CPPFLAGS := -I$(BUILD) -Ikernel -Imemory -Idrivers -Ifilesystem -Ishell -Idesktop \
	-Inetwork -Igames -Iwinvm
BIOS_DISK_CPPFLAGS = -DTEXUGOS_BIOS_DISK=$(BIOS_DISK)
ASFLAGS := --32
LDFLAGS := -m elf_i386 -nostdlib

.DEFAULT_GOAL := all

.PHONY: all clean hp-g42 iso test test-iso test-frame-allocator test-winvm test-winvm-cpu test-winvm-gui run run-iso FORCE

FORCE:

all: $(BUILD)/texugos.img

$(BUILD):
	mkdir -p $@

$(BUILD)/boot.o: boot/boot.S | $(BUILD)
	$(AS) $(ASFLAGS) -o $@ $<

$(BUILD)/boot.elf: $(BUILD)/boot.o boot/boot.ld
	$(LD) $(LDFLAGS) -T boot/boot.ld -o $@ $<

$(BUILD)/boot.bin: $(BUILD)/boot.elf
	$(OBJCOPY) -O binary $< $@
	@$(PYTHON) -c "import sys; d=open('$@','rb').read(); sys.exit(0 if len(d)==512 and not any(d[446:510]) else 'boot.bin: codigo/dados passam do byte 446 (tabela de particoes)')" \
		|| { rm -f $@; exit 1; }

$(BUILD)/tbs_cp437.S: boot/tbs.S tools/tbs_cp437.py | $(BUILD)
	$(PYTHON) tools/tbs_cp437.py $< $@

$(BUILD)/tbs.o: $(BUILD)/tbs_cp437.S FORCE | $(BUILD)
	$(AS) $(ASFLAGS) --defsym TBS_TIMEOUT=$(TBS_TIMEOUT) \
		--defsym TBS_DEFAULT=$(TBS_DEFAULT) -o $@ $<

$(BUILD)/tbs.elf: $(BUILD)/tbs.o boot/tbs.ld
	$(LD) $(LDFLAGS) -T boot/tbs.ld -o $@ $<

$(BUILD)/tbs.bin: $(BUILD)/tbs.elf
	$(OBJCOPY) -O binary $< $@
	@test `wc -c < $@` -le 16384 || \
		{ echo "tbs.bin excede 16384 bytes (32 setores)"; rm -f $@; exit 1; }

$(BUILD)/stage2.o: boot/stage2.S | $(BUILD)
	$(AS) $(ASFLAGS) -o $@ $<

$(BUILD)/kernel.o: kernel/kernel.c FORCE | $(BUILD)
	$(CC) $(CPPFLAGS) $(BIOS_DISK_CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/%.o: kernel/%.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/user_mode.o: CFLAGS += -Os

$(BUILD)/kernel.o: CFLAGS += -Os

$(BUILD)/paging.o: memory/paging.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/frame_allocator.o: memory/frame_allocator.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/heap.o: memory/heap.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/pic.o: drivers/pic.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/pit.o: drivers/pit.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/rtc.o: drivers/rtc.c drivers/rtc.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/rtc.o: CFLAGS += -Os

$(BUILD)/keyboard.o: drivers/keyboard.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/mouse.o: drivers/mouse.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/pci.o: drivers/pci.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/rtl8139.o: drivers/rtl8139.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/network_link.o: drivers/network_link.c network/link.h \
		drivers/rtl8192se.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/rtl8192se_firmware.o: drivers/rtl8192se_firmware.c \
		drivers/rtl8192se_firmware.h filesystem/fat32.h \
		$(BUILD)/rtl8192se_firmware_blob.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/rtl8192se_firmware_blob.h: FORCE tools/embed_binary.py \
		$(RTL8192SE_FIRMWARE) | $(BUILD)
	$(PYTHON) tools/embed_binary.py --output $@ \
		$(if $(strip $(RTL8192SE_FIRMWARE)),--input "$(RTL8192SE_FIRMWARE)")

$(BUILD)/rtl8192se.o: drivers/rtl8192se.c drivers/rtl8192se.h \
		drivers/rtl8192se_hw.h drivers/pci.h memory/paging.h \
		memory/frame_allocator.h network/secure_random.h \
		network/wpa2_ccmp_frame.h network/wpa2_handshake.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/rtl8192se_hw.o: drivers/rtl8192se_hw.c \
		drivers/rtl8192se_hw.h drivers/rtl8192se_firmware.h \
		drivers/rtl8192se_tables.c drivers/rtl8192se_tables.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/rtl8192se_tables.o: drivers/rtl8192se_tables.c \
		drivers/rtl8192se_tables.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/test_rtl8192se_firmware: tests/test_rtl8192se_firmware.c \
		drivers/rtl8192se_firmware.c drivers/rtl8192se_firmware.h \
		filesystem/fat32.h $(BUILD)/rtl8192se_firmware_blob.h | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror $(CPPFLAGS) \
		-o $@ tests/test_rtl8192se_firmware.c drivers/rtl8192se_firmware.c

$(BUILD)/test_wpa2_crypto: tests/test_wpa2_crypto.c \
		network/wpa2_crypto.c network/wpa2_crypto.h | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Inetwork \
		-o $@ tests/test_wpa2_crypto.c network/wpa2_crypto.c

$(BUILD)/test_wpa2_handshake: tests/test_wpa2_handshake.c \
		network/wpa2_handshake.c network/wpa2_handshake.h \
		network/wpa2_crypto.c network/wpa2_crypto.h | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Inetwork \
		-o $@ tests/test_wpa2_handshake.c network/wpa2_handshake.c \
		network/wpa2_crypto.c

$(BUILD)/test_wpa2_ccmp_frame: tests/test_wpa2_ccmp_frame.c \
		network/wpa2_ccmp_frame.c network/wpa2_ccmp_frame.h \
		network/wpa2_crypto.c network/wpa2_crypto.h | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Inetwork \
		-o $@ tests/test_wpa2_ccmp_frame.c network/wpa2_ccmp_frame.c \
		network/wpa2_crypto.c

$(BUILD)/test_secure_random: tests/test_secure_random.c \
		network/secure_random.c network/secure_random.h | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Inetwork \
		-o $@ tests/test_secure_random.c network/secure_random.c

$(BUILD)/test_tef: tests/test_tef.c kernel/tef.c kernel/tef.h | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -Ikernel \
		-o $@ tests/test_tef.c kernel/tef.c

$(BUILD)/test_rtl8192se_probe: tests/test_rtl8192se_probe.c \
		drivers/rtl8192se.c drivers/rtl8192se.h \
		drivers/rtl8192se_hw.c drivers/rtl8192se_hw.h \
		drivers/rtl8192se_tables.c drivers/rtl8192se_tables.h \
		drivers/rtl8192se_firmware.c drivers/rtl8192se_firmware.h \
		filesystem/fat32.h network/secure_random.c \
		network/wpa2_ccmp_frame.c network/wpa2_handshake.c \
		network/wpa2_crypto.c | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror $(CPPFLAGS) \
		-o $@ tests/test_rtl8192se_probe.c drivers/rtl8192se.c \
		drivers/rtl8192se_hw.c drivers/rtl8192se_tables.c \
		drivers/rtl8192se_firmware.c network/secure_random.c \
		network/wpa2_ccmp_frame.c network/wpa2_handshake.c \
		network/wpa2_crypto.c

$(BUILD)/network.o: network/network.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/network.o: CFLAGS += -Os

$(BUILD)/wpa2_crypto.o: network/wpa2_crypto.c network/wpa2_crypto.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/wpa2_handshake.o: network/wpa2_handshake.c \
		network/wpa2_handshake.h network/wpa2_crypto.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/wpa2_ccmp_frame.o: network/wpa2_ccmp_frame.c \
		network/wpa2_ccmp_frame.h network/wpa2_crypto.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/secure_random.o: network/secure_random.c \
		network/secure_random.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/mouse_cursor.h: assets/Mouse.png tools/mkcursor.py FORCE | $(BUILD)
	$(PYTHON) tools/mkcursor.py $< $@

$(BUILD)/video.o: drivers/video.c drivers/video.h \
		drivers/font_dejavu.h drivers/gfx_assets.h \
		$(BUILD)/mouse_cursor.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/ata.o: drivers/ata.c drivers/ata.h drivers/ahci.h \
		drivers/bios_disk.h kernel/console.h FORCE | $(BUILD)
	$(CC) $(CPPFLAGS) $(BIOS_DISK_CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/bios_disk.o: drivers/bios_disk.c drivers/bios_disk.h \
		drivers/pic.h kernel/console.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/bios_video.o: drivers/bios_video.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/ahci.o: drivers/ahci.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/fat32.o: filesystem/fat32.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/shell.o: shell/shell.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/shell.o: CFLAGS += -Os

$(BUILD)/desktop.o: desktop/desktop.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/desktop.o: CFLAGS += -Os

$(BUILD)/terminal.o: desktop/terminal.c desktop/terminal.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/desktop_apps.o: CFLAGS += -Os

$(BUILD)/desktop_apps.o: desktop/apps.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/video.o: CFLAGS += -Os

$(BUILD)/arena.o: games/arena.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/snake.o: games/snake.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/tetris.o: games/tetris.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/paint.o: games/paint.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/interrupt_stubs.o: kernel/interrupt_stubs.S | $(BUILD)
	$(AS) $(ASFLAGS) -o $@ $<

$(BUILD)/user_mode_asm.o: kernel/user_mode.S | $(BUILD)
	$(AS) $(ASFLAGS) -o $@ $<

$(BUILD)/tef.o: kernel/tef.c kernel/tef.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/hello_tef.o: examples/hello_tef.S | $(BUILD)
	$(AS) $(ASFLAGS) -o $@ $<

$(BUILD)/hello_tef.bin: $(BUILD)/hello_tef.o
	$(OBJCOPY) -O binary -j .text $< $@

$(BUILD)/HELLO.TEF: $(BUILD)/hello_tef.bin tools/mktef.py
	$(PYTHON) tools/mktef.py --name "Hello TexugOS" \
		--icon 3c7e5a5a7e3c1818 --binary $(BUILD)/hello_tef.bin \
		--output $@

$(BUILD)/arena_tef.o: examples/arena_tef.S | $(BUILD)
	$(AS) $(ASFLAGS) -o $@ $<

$(BUILD)/arena_tef.bin: $(BUILD)/arena_tef.o
	$(OBJCOPY) -O binary -j .text $< $@

$(BUILD)/ARENA.TEF: $(BUILD)/arena_tef.bin tools/mktef.py
	$(PYTHON) tools/mktef.py --name "Arena" --icon 7c7a5a5a7a3c1808 \
		--type graphical --binary $< --output $@

$(BUILD)/snake_tef.o: examples/snake_tef_main.c examples/tef_user.ld | $(BUILD)
	$(CC) -m32 -std=c11 -O2 -Wall -Wextra -Werror -ffreestanding \
		-fno-pie -fno-pic -fno-stack-protector -fno-builtin \
		-fno-builtin -c -o $@ examples/snake_tef_main.c

$(BUILD)/snake_tef.elf: $(BUILD)/snake_tef.o examples/tef_user.ld
	$(LD) $(LDFLAGS) -T examples/tef_user.ld -o $@ $(BUILD)/snake_tef.o

$(BUILD)/snake_tef.bin: $(BUILD)/snake_tef.elf
	$(OBJCOPY) -O binary $< $@

$(BUILD)/SNAKE.TEF: $(BUILD)/snake_tef.bin tools/mktef.py
	$(PYTHON) tools/mktef.py --name "Snake" --icon 18183c663c181818 \
		--type graphical --entry 0 --binary $< --output $@

$(BUILD)/tetris_tef.o: examples/tetris_tef.S | $(BUILD)
	$(AS) $(ASFLAGS) -o $@ $<

$(BUILD)/tetris_tef.bin: $(BUILD)/tetris_tef.o
	$(OBJCOPY) -O binary -j .text $< $@

$(BUILD)/TETRIS.TEF: $(BUILD)/tetris_tef.bin tools/mktef.py
	$(PYTHON) tools/mktef.py --name "Tetris" --icon 66667e5a5a181818 \
		--type graphical --binary $< --output $@

$(BUILD)/paint_tef.o: examples/paint_tef.S | $(BUILD)
	$(AS) $(ASFLAGS) -o $@ $<

$(BUILD)/paint_tef.bin: $(BUILD)/paint_tef.o
	$(OBJCOPY) -O binary -j .text $< $@

$(BUILD)/PAINT.TEF: $(BUILD)/paint_tef.bin tools/mktef.py
	$(PYTHON) tools/mktef.py --name "Paint" --icon 3c42818142bd7e3c \
		--type graphical --binary $< --output $@

$(BUILD)/terminal_tef.o: examples/terminal_tef_main.c \
		kernel/tef_syscalls.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(BUILD)/terminal_tef.elf: $(BUILD)/terminal_tef.o examples/tef_user.ld
	$(LD) $(LDFLAGS) -T examples/tef_user.ld -o $@ $<

$(BUILD)/terminal_tef.bin: $(BUILD)/terminal_tef.elf
	$(OBJCOPY) -O binary $< $@

$(BUILD)/TERMINAL.TEF: $(BUILD)/terminal_tef.bin tools/mktef.py
	$(PYTHON) tools/mktef.py --name "Terminal" --icon 7e7e3c183c7e7e7e \
		--binary $< --output $@

$(BUILD)/bios_disk_asm.o: drivers/bios_disk.S | $(BUILD)
	$(AS) $(ASFLAGS) -o $@ $<

$(BUILD)/context_switch.o: kernel/context_switch.S | $(BUILD)
	$(AS) $(ASFLAGS) -o $@ $<

# WinVM: maquina virtual para executaveis Windows (.exe PE32). O kernel nao
# linka libgcc, entao nada em winvm/ pode gerar chamadas a funcoes de runtime
# (por isso -fno-tree-loop-distribute-patterns e a divisao de 64 bits propria).
WINVM_OBJS := $(BUILD)/winvm.o $(BUILD)/winvm_cpu.o $(BUILD)/winvm_pe.o \
	$(BUILD)/winvm_api.o $(BUILD)/winvm_glue.o

$(WINVM_OBJS): $(BUILD)/%.o: winvm/%.c winvm/winvm.h winvm/winvm_internal.h \
		winvm/winvm_glue.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -fno-tree-loop-distribute-patterns -c -o $@ $<

test-winvm:
	$(PYTHON) tests/run_winvm_tests.py

$(BUILD)/test_winvm_cpu_prefix: tests/test_winvm_cpu_prefix.c \
		winvm/winvm_cpu.c winvm/winvm_api.c winvm/winvm_pe.c \
		winvm/winvm_internal.h winvm/winvm.h | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror \
		-fsanitize=address,undefined -g -o $@ \
		tests/test_winvm_cpu_prefix.c winvm/winvm_cpu.c winvm/winvm_api.c \
		winvm/winvm_pe.c

test-winvm-cpu: $(BUILD)/test_winvm_cpu_prefix
	./$(BUILD)/test_winvm_cpu_prefix

$(BUILD)/test_frame_allocator: tests/test_frame_allocator.c \
		memory/frame_allocator.c memory/frame_allocator.h memory/e820.h | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -no-pie \
		-Wl,--defsym=__kernel_end=0x100000 -Imemory \
		-o $@ tests/test_frame_allocator.c memory/frame_allocator.c

test-frame-allocator: $(BUILD)/test_frame_allocator
	./$(BUILD)/test_frame_allocator

$(BUILD)/test_winvm_gui_callback: tests/test_winvm_gui_callback.c \
		winvm/winvm.c winvm/winvm_cpu.c winvm/winvm_pe.c \
		winvm/winvm_api.c winvm/winvm.h winvm/winvm_internal.h | $(BUILD)
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror \
		-fsanitize=address,undefined -g -o $@ \
		tests/test_winvm_gui_callback.c winvm/winvm.c winvm/winvm_cpu.c \
		winvm/winvm_pe.c winvm/winvm_api.c

test-winvm-gui: $(BUILD)/test_winvm_gui_callback
	./$(BUILD)/test_winvm_gui_callback

$(BUILD)/payload.elf: $(BUILD)/stage2.o $(BUILD)/interrupt_stubs.o \
		$(BUILD)/context_switch.o $(BUILD)/user_mode_asm.o \
		$(BUILD)/bios_disk_asm.o \
		$(BUILD)/kernel.o $(BUILD)/console.o $(BUILD)/user_mode.o \
		$(BUILD)/interrupts.o $(BUILD)/threads.o $(BUILD)/paging.o \
		$(BUILD)/frame_allocator.o $(BUILD)/heap.o \
		$(BUILD)/pic.o $(BUILD)/pit.o $(BUILD)/rtc.o \
		$(BUILD)/keyboard.o $(BUILD)/mouse.o \
		$(BUILD)/pci.o $(BUILD)/rtl8139.o $(BUILD)/network_link.o \
		$(BUILD)/network.o $(BUILD)/wpa2_crypto.o \
		$(BUILD)/wpa2_handshake.o $(BUILD)/wpa2_ccmp_frame.o \
		$(BUILD)/secure_random.o \
		$(BUILD)/video.o $(BUILD)/desktop.o \
		$(BUILD)/desktop_apps.o $(BUILD)/terminal.o $(BUILD)/tef.o \
		$(BUILD)/arena.o $(BUILD)/snake.o \
		$(BUILD)/tetris.o $(BUILD)/paint.o $(BUILD)/ata.o \
		$(BUILD)/bios_disk.o $(BUILD)/bios_disk_asm.o $(BUILD)/ahci.o \
		$(BUILD)/bios_video.o $(BUILD)/fat32.o $(BUILD)/shell.o \
		$(WINVM_OBJS) \
		$(BUILD)/rtl8192se.o $(BUILD)/rtl8192se_hw.o \
		$(BUILD)/rtl8192se_tables.o \
		$(BUILD)/rtl8192se_firmware.o \
		boot/payload.ld
	$(LD) $(LDFLAGS) -T boot/payload.ld -o $@ $(filter %.o,$^)

$(BUILD)/payload.bin: $(BUILD)/payload.elf
	$(OBJCOPY) -O binary $< $@

$(BUILD)/texugos.img: $(BUILD)/boot.bin $(BUILD)/payload.bin $(BUILD)/tbs.bin \
		$(BUILD)/HELLO.TEF $(BUILD)/ARENA.TEF $(BUILD)/SNAKE.TEF \
		$(BUILD)/TETRIS.TEF $(BUILD)/PAINT.TEF $(BUILD)/TERMINAL.TEF \
		tools/mkimage.py $(RTL8192SE_FIRMWARE) $(WINVM_EXE) $(DOOM_WAD)
	$(PYTHON) tools/mkimage.py $(BUILD)/boot.bin $(BUILD)/payload.bin $@ \
		--tbs $(BUILD)/tbs.bin \
		$(if $(strip $(RTL8192SE_FIRMWARE)),--rtl8192se-firmware "$(RTL8192SE_FIRMWARE)") \
		$(WINVM_EXE_ARG) \
		$(DOOM_WAD_ARG) \
		--tef-file $(BUILD)/HELLO.TEF \
		--tef-file $(BUILD)/ARENA.TEF \
		--tef-file $(BUILD)/SNAKE.TEF \
		--tef-file $(BUILD)/TETRIS.TEF \
		--tef-file $(BUILD)/PAINT.TEF \
		--tef-file $(BUILD)/TERMINAL.TEF

$(BUILD)/texugos-hp-g42.img: BIOS_DISK := 1
$(BUILD)/texugos-hp-g42.img: $(BUILD)/boot.bin $(BUILD)/payload.bin $(BUILD)/tbs.bin \
		$(BUILD)/HELLO.TEF $(BUILD)/ARENA.TEF $(BUILD)/SNAKE.TEF \
		$(BUILD)/TETRIS.TEF $(BUILD)/PAINT.TEF $(BUILD)/TERMINAL.TEF \
		tools/mkimage.py $(RTL8192SE_FIRMWARE) $(WINVM_EXE) $(DOOM_WAD)
	$(PYTHON) tools/mkimage.py $(BUILD)/boot.bin $(BUILD)/payload.bin $@ \
		--tbs $(BUILD)/tbs.bin \
		$(if $(strip $(RTL8192SE_FIRMWARE)),--rtl8192se-firmware "$(RTL8192SE_FIRMWARE)") \
		$(WINVM_EXE_ARG) \
		$(DOOM_WAD_ARG) \
		--tef-file $(BUILD)/HELLO.TEF \
		--tef-file $(BUILD)/ARENA.TEF \
		--tef-file $(BUILD)/SNAKE.TEF \
		--tef-file $(BUILD)/TETRIS.TEF \
		--tef-file $(BUILD)/PAINT.TEF \
		--tef-file $(BUILD)/TERMINAL.TEF

hp-g42: BIOS_DISK := 1
hp-g42: $(BUILD)/texugos-hp-g42.img

$(BUILD)/texugos.iso: $(BUILD)/texugos.img
	cd $(BUILD) && $(XORRISO) -as mkisofs -o texugos.iso \
		-V TEXUGOS -b texugos.img -hard-disk-boot texugos.img

iso: $(BUILD)/texugos.iso

# Os testes iniciam direto no kernel (sem contagem regressiva do TBS).
test test-iso: TBS_TIMEOUT := 0

test: all $(BUILD)/test_rtl8192se_firmware $(BUILD)/test_wpa2_crypto \
		$(BUILD)/test_wpa2_handshake $(BUILD)/test_wpa2_ccmp_frame \
		$(BUILD)/test_secure_random $(BUILD)/test_rtl8192se_probe \
		$(BUILD)/test_tef $(BUILD)/test_frame_allocator
	$(BUILD)/test_rtl8192se_firmware
	$(BUILD)/test_wpa2_crypto
	$(BUILD)/test_wpa2_handshake
	$(BUILD)/test_wpa2_ccmp_frame
	$(BUILD)/test_secure_random
	$(BUILD)/test_rtl8192se_probe
	$(BUILD)/test_tef
	$(BUILD)/test_frame_allocator
	TEXUGOS_IMAGE=$(BUILD)/texugos.img $(PYTHON) -m unittest discover -s tests -v

test-iso: $(BUILD)/texugos.iso
	TEXUGOS_TEST_ISO=1 TEXUGOS_IMAGE=$(BUILD)/texugos.img \
		TEXUGOS_ISO=$(BUILD)/texugos.iso \
		$(PYTHON) -m unittest discover -s tests -p test_iso.py -v

run: all
	qemu-system-i386 -netdev user,id=net0 \
		-device rtl8139,netdev=net0 \
		-drive file=$(BUILD)/texugos.img,format=raw,if=ide -boot c

run-iso: $(BUILD)/texugos.iso
	qemu-system-i386 -netdev user,id=net0 \
		-device rtl8139,netdev=net0 \
		-drive file=$(BUILD)/texugos.img,format=raw,if=ide,index=0 \
		-cdrom $(BUILD)/texugos.iso -boot d

clean:
	rm -rf $(BUILD)