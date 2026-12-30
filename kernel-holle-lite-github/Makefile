# Kernel HOLLE Lite - portable 8 MiB Othila 64 microkernel
# Signature: Aggregat 4 - Chile
# License: Apache-2.0
#
# Tool discovery is environment/PATH based. Override any tool on the make
# command line, for example:
#   make HIPATIA64=/path/to/hipatia-64 HIPATIA_ASM=/path/to/hipatia-asm
#   make QEMU=/path/to/qemu-system-i386

SHELL := /bin/sh
.DELETE_ON_ERROR:

BUILD := build
PROFILE := profiles/silicon_gen9.qprf
ISO_DIR := $(BUILD)/iso

HIPATIA64 ?= hipatia-64
HIPATIA_ASM ?= hipatia-asm
CC ?= gcc
LD ?= ld
AS ?= as
OBJCOPY ?= objcopy
PYTHON ?= python3
QEMU ?= qemu-system-i386
GRUB_MKIMAGE ?= grub-mkimage
GRUB_PC_DIR ?= /usr/lib/grub/i386-pc
MKISOFS ?= mkisofs
MKE2FS ?= mke2fs

MODULE_SRCS := src/k0_somatic.oth src/k1_admin.oth src/k2_cognitive.oth src/k3_sensorial.oth
TEST_SRC := tests/test_kernel_lite.oth
MODULE_HISA := $(BUILD)/k0_somatic.hisa $(BUILD)/k1_admin.hisa \
               $(BUILD)/k2_cognitive_seeded.hisa $(BUILD)/k3_sensorial.hisa
MODULE_HIMG := $(BUILD)/k0_somatic.himg $(BUILD)/k1_admin.himg \
               $(BUILD)/k2_cognitive.himg $(BUILD)/k3_sensorial.himg
TEST_HISA := $(BUILD)/test_kernel_lite.hisa
TEST_HIMG := $(BUILD)/test_kernel_lite.himg

FREESTANDING_CFLAGS := -m32 -std=c11 -Os -ffreestanding -fno-builtin \
    -fno-stack-protector -fno-pic -fno-pie -fno-asynchronous-unwind-tables \
    -fno-unwind-tables -mno-sse -mno-mmx -mno-80387 -mno-fp-ret-in-387 \
    -Wall -Wextra -Ivm -Ikernel

QEMU_FLAGS := -m 8M -smp 1 -display none -no-reboot \
    -device isa-debug-exit,iobase=0xf4,iosize=0x04

.PHONY: all check trace elf iso usb test run run-iso run-usb clean

all: $(BUILD)/holle-kernel-lite.elf $(BUILD)/holle-kernel-lite.iso $(BUILD)/holle-kernel-lite-usb.img

$(BUILD):
	@mkdir -p $(BUILD)

# ---------------------------------------------------------------- check ---
check: | $(BUILD)
	@set -e; \
	for src in $(MODULE_SRCS) $(TEST_SRC); do \
	    echo "[check] $$src"; \
	    $(HIPATIA64) check $$src --profile $(PROFILE); \
	done

# ----------------------------------------------------- compile Othila 64 ---
$(BUILD)/k0_somatic.hisa: src/k0_somatic.oth $(PROFILE) | $(BUILD)
	$(HIPATIA64) check $< --profile $(PROFILE)
	$(HIPATIA64) compile $< --profile $(PROFILE) --emit-hisa $@ \
	    -o $(BUILD)/k0_somatic.direct.himg

$(BUILD)/k0_somatic.himg: $(BUILD)/k0_somatic.hisa
	$(HIPATIA_ASM) $< --profile $(PROFILE) --opt-level 1 -o $@

$(BUILD)/k1_admin.hisa: src/k1_admin.oth $(PROFILE) | $(BUILD)
	$(HIPATIA64) check $< --profile $(PROFILE)
	$(HIPATIA64) compile $< --profile $(PROFILE) --emit-hisa $@ \
	    -o $(BUILD)/k1_admin.direct.himg

$(BUILD)/k1_admin.himg: $(BUILD)/k1_admin.hisa
	$(HIPATIA_ASM) $< --profile $(PROFILE) --opt-level 1 -o $@

$(BUILD)/k2_cognitive.hisa: src/k2_cognitive.oth $(PROFILE) | $(BUILD)
	$(HIPATIA64) check $< --profile $(PROFILE)
	$(HIPATIA64) compile $< --profile $(PROFILE) --emit-hisa $@ \
	    -o $(BUILD)/k2_cognitive.direct.himg

$(BUILD)/k2_cognitive_seeded.hisa: $(BUILD)/k2_cognitive.hisa tools/seed_k2.py
	$(PYTHON) tools/seed_k2.py $< $@

$(BUILD)/k2_cognitive.himg: $(BUILD)/k2_cognitive_seeded.hisa
	$(HIPATIA_ASM) $< --profile $(PROFILE) --opt-level 1 -o $@

$(BUILD)/k3_sensorial.hisa: src/k3_sensorial.oth $(PROFILE) | $(BUILD)
	$(HIPATIA64) check $< --profile $(PROFILE)
	$(HIPATIA64) compile $< --profile $(PROFILE) --emit-hisa $@ \
	    -o $(BUILD)/k3_sensorial.direct.himg

$(BUILD)/k3_sensorial.himg: $(BUILD)/k3_sensorial.hisa
	$(HIPATIA_ASM) $< --profile $(PROFILE) --opt-level 1 -o $@

$(BUILD)/test_kernel_lite.hisa: $(TEST_SRC) $(PROFILE) | $(BUILD)
	$(HIPATIA64) check $< --profile $(PROFILE)
	$(HIPATIA64) compile $< --profile $(PROFILE) --emit-hisa $@ \
	    -o $(BUILD)/test_kernel_lite.direct.himg

$(BUILD)/test_kernel_lite.himg: $(BUILD)/test_kernel_lite.hisa
	$(HIPATIA_ASM) $< --profile $(PROFILE) --opt-level 1 -o $@

# ---------------------------------------------------- compact VM + boot ---
$(BUILD)/holle_vm.o: vm/holle_vm.c vm/holle_vm.h vm/holle_abi.h | $(BUILD)
	$(CC) $(FREESTANDING_CFLAGS) -c $< -o $@

$(BUILD)/holle_kernel.o: runtime/holle_kernel.c vm/holle_vm.h vm/holle_abi.h \
                           kernel/mem_bicameral.h kernel/holle_bus.h \
                           kernel/engram_vault.h kernel/fault_box.h \
                           kernel/scheduler_mux.h kernel/shell_diag.h \
                           kernel/console.h | $(BUILD)
	$(CC) $(FREESTANDING_CFLAGS) -c $< -o $@

$(BUILD)/mem_bicameral.o: kernel/mem_bicameral.c kernel/mem_bicameral.h | $(BUILD)
	$(CC) $(FREESTANDING_CFLAGS) -c $< -o $@

$(BUILD)/holle_bus.o: kernel/holle_bus.c kernel/holle_bus.h vm/holle_abi.h \
                      kernel/mem_bicameral.h | $(BUILD)
	$(CC) $(FREESTANDING_CFLAGS) -c $< -o $@

$(BUILD)/engram_vault.o: kernel/engram_vault.c kernel/engram_vault.h \
                         kernel/mem_bicameral.h | $(BUILD)
	$(CC) $(FREESTANDING_CFLAGS) -c $< -o $@

$(BUILD)/fault_box.o: kernel/fault_box.c kernel/fault_box.h kernel/holle_bus.h \
                      kernel/console.h | $(BUILD)
	$(CC) $(FREESTANDING_CFLAGS) -c $< -o $@

$(BUILD)/scheduler_mux.o: kernel/scheduler_mux.c kernel/scheduler_mux.h \
                          kernel/console.h | $(BUILD)
	$(CC) $(FREESTANDING_CFLAGS) -c $< -o $@

$(BUILD)/shell_diag.o: kernel/shell_diag.c kernel/shell_diag.h kernel/console.h \
                       kernel/holle_bus.h kernel/engram_vault.h \
                       kernel/mem_bicameral.h kernel/fault_box.h \
                       kernel/scheduler_mux.h vm/holle_vm.h | $(BUILD)
	$(CC) $(FREESTANDING_CFLAGS) -c $< -o $@

$(BUILD)/boot_stub.o: boot/boot_stub.asm | $(BUILD)
	$(AS) --32 $< -o $@

$(BUILD)/idt_faults.o: boot/idt_faults.asm | $(BUILD)
	$(AS) --32 $< -o $@

$(BUILD)/images.o: runtime/images.S $(MODULE_HIMG) $(TEST_HIMG) | $(BUILD)
	$(AS) --32 $< -o $@

KERNEL_OBJS := $(BUILD)/boot_stub.o $(BUILD)/idt_faults.o $(BUILD)/holle_vm.o \
    $(BUILD)/holle_kernel.o $(BUILD)/mem_bicameral.o $(BUILD)/holle_bus.o \
    $(BUILD)/engram_vault.o $(BUILD)/fault_box.o $(BUILD)/scheduler_mux.o \
    $(BUILD)/shell_diag.o $(BUILD)/images.o

$(BUILD)/holle-kernel-lite.elf: $(KERNEL_OBJS) boot/linker.ld
	$(LD) -m elf_i386 --build-id=none -T boot/linker.ld -o $@ $(KERNEL_OBJS)
	@echo "[elf] $$(stat -c%s $@) bytes"

# -------------------------------------------------- ISO (El Torito GRUB) ---
$(BUILD)/eltorito.img: | $(BUILD)
	$(GRUB_MKIMAGE) -O i386-pc-eltorito -o $@ -p /boot/grub \
	    biosdisk iso9660 normal multiboot configfile

$(ISO_DIR)/boot/grub/grub.cfg: | $(BUILD)
	@mkdir -p $(ISO_DIR)/boot/grub
	@printf 'set timeout=0\nset default=0\nmenuentry "Kernel HOLLE Lite (8 MiB)" {\n  multiboot /boot/holle-kernel-lite.elf\n  boot\n}\n' > $@

$(BUILD)/holle-kernel-lite.iso: $(BUILD)/holle-kernel-lite.elf $(BUILD)/eltorito.img \
                                $(ISO_DIR)/boot/grub/grub.cfg
	@mkdir -p $(ISO_DIR)/boot/grub
	cp $(BUILD)/holle-kernel-lite.elf $(ISO_DIR)/boot/holle-kernel-lite.elf
	cp $(BUILD)/eltorito.img $(ISO_DIR)/boot/grub/eltorito.img
	$(MKISOFS) -quiet -R -J -b boot/grub/eltorito.img -no-emul-boot \
	    -boot-load-size 4 -boot-info-table -o $@ $(ISO_DIR)
	@echo "[iso] $$(stat -c%s $@) bytes"

# ------------------------------------------------ bootable raw USB image ---
USB_ROOT := $(BUILD)/usbroot
USB_PART := $(BUILD)/usb-part.img
USB_CORE := $(BUILD)/usb-core.img

$(USB_ROOT)/boot/holle-kernel-lite.elf: $(BUILD)/holle-kernel-lite.elf \
                                      $(ISO_DIR)/boot/grub/grub.cfg
	@mkdir -p $(USB_ROOT)/boot/grub
	cp $< $(USB_ROOT)/boot/holle-kernel-lite.elf
	cp $(ISO_DIR)/boot/grub/grub.cfg $(USB_ROOT)/boot/grub/grub.cfg

$(USB_PART): $(USB_ROOT)/boot/holle-kernel-lite.elf
	truncate -s 32M $@
	$(MKE2FS) -q -t ext2 -F -L HOLLE -d $(USB_ROOT) $@

$(USB_CORE): | $(BUILD)
	$(GRUB_MKIMAGE) -O i386-pc -o $@ -p '(hd0,msdos1)/boot/grub' \
	    biosdisk part_msdos ext2 normal multiboot configfile

$(BUILD)/holle-kernel-lite-usb.img: $(USB_CORE) $(USB_PART) tools/make_usb_image.py
	$(PYTHON) tools/make_usb_image.py --boot-image $(GRUB_PC_DIR)/boot_hybrid.img \
	    --core $(USB_CORE) --partition $(USB_PART) --output $@ --start-sector 2048
	@echo "[usb] $$(stat -c%s $@) bytes"

elf: $(BUILD)/holle-kernel-lite.elf
iso: $(BUILD)/holle-kernel-lite.iso
usb: $(BUILD)/holle-kernel-lite-usb.img

# --------------------------------------------------- trace + QEMU tests ---
trace: | $(BUILD)
	@set -e; \
	for src in $(MODULE_SRCS) $(TEST_SRC); do \
	    name=$$(basename $$src .oth); \
	    echo "[trace] $$src"; \
	    $(HIPATIA64) run $$src --profile $(PROFILE) --trace \
	        --max-steps 20000 > $(BUILD)/trace-$$name.txt; \
	    grep -q 'run OK:' $(BUILD)/trace-$$name.txt; \
	done

run: $(BUILD)/holle-kernel-lite.elf
	@set +e; \
	$(QEMU) $(QEMU_FLAGS) -kernel $< -serial file:$(BUILD)/serial-elf.log; \
	rc=$$?; \
	cat $(BUILD)/serial-elf.log; \
	test $$rc -eq 33; \
	grep -q 'HOLLE-LITE: ALL AUTOTESTS PASS' $(BUILD)/serial-elf.log; \
	grep -q '\[hwinfo\] status=PASS' $(BUILD)/serial-elf.log; \
	grep -q '\[bus\].*status=PASS' $(BUILD)/serial-elf.log; \
	grep -q '\[engram_test\].*status=PASS' $(BUILD)/serial-elf.log; \
	grep -q '\[hisa_run\] status=PASS' $(BUILD)/serial-elf.log; \
	grep -q '\[failover\].*status=PASS' $(BUILD)/serial-elf.log; \
	grep -q '\[fault_inject\] epoch=' $(BUILD)/serial-elf.log; \
	grep -q '\[wipe\] status=PASS' $(BUILD)/serial-elf.log; \
	grep -q '\[shell\] autotest commands=7/7 status=PASS' $(BUILD)/serial-elf.log

run-iso: $(BUILD)/holle-kernel-lite.iso
	@set +e; \
	$(QEMU) $(QEMU_FLAGS) -cdrom $< -boot d -serial file:$(BUILD)/serial-iso.log; \
	rc=$$?; \
	cat $(BUILD)/serial-iso.log; \
	test $$rc -eq 33; \
	grep -q 'HOLLE-LITE: ALL AUTOTESTS PASS' $(BUILD)/serial-iso.log; \
	grep -q '\[shell\] autotest commands=7/7 status=PASS' $(BUILD)/serial-iso.log

run-usb: $(BUILD)/holle-kernel-lite-usb.img
	@set +e; \
	$(QEMU) $(QEMU_FLAGS) -drive file=$<,format=raw,if=ide,index=0 \
	    -boot c -serial file:$(BUILD)/serial-usb.log; \
	rc=$$?; \
	cat $(BUILD)/serial-usb.log; \
	test $$rc -eq 33; \
	grep -q 'HOLLE-LITE: ALL AUTOTESTS PASS' $(BUILD)/serial-usb.log; \
	grep -q '\[shell\] autotest commands=7/7 status=PASS' $(BUILD)/serial-usb.log

test: check trace run run-iso run-usb

clean:
	rm -rf $(BUILD)
