# -----------------------------------------------------------------------
# Project Information
# -----------------------------------------------------------------------

PROJECT_IDX	= 5

# -----------------------------------------------------------------------
# Host Linux Variables
# -----------------------------------------------------------------------

SHELL       = /bin/sh
DISK        ?=
SD_PART     ?= $(if $(DISK),$(DISK)3,/dev/disk/by-partuuid/b34b1297-03)
TTYUSB1     ?= $(firstword $(wildcard /dev/serial/by-id/usb-Xilinx_TUL_*-if01-port0) /dev/ttyUSB1)
DIR_OSLAB   = $(HOME)/OSLab-RISC-V
DIR_QEMU    = $(DIR_OSLAB)/qemu
DIR_UBOOT   = $(DIR_OSLAB)/u-boot

# -----------------------------------------------------------------------
# Build and Debug Tools
# -----------------------------------------------------------------------

HOST_CC         = gcc
CROSS_PREFIX    = riscv64-unknown-linux-gnu-
CC              = $(CROSS_PREFIX)gcc
AR              = $(CROSS_PREFIX)ar
OBJDUMP         = $(CROSS_PREFIX)objdump
GDB             = $(CROSS_PREFIX)gdb
QEMU            = $(DIR_QEMU)/riscv64-softmmu/qemu-system-riscv64
UBOOT           = $(DIR_UBOOT)/u-boot
MINICOM         = minicom

# -----------------------------------------------------------------------
# Build/Debug Flags and Variables
# -----------------------------------------------------------------------

CFLAGS          = -O2 -std=gnu11 -fno-builtin -nostdlib -nostdinc -Wall -mcmodel=medany -ggdb3 -fno-pie

# -----------------------------------------------------------------------
# 任务5：细粒度锁开关（两份内核镜像）
#   make                                 → 大内核锁版（默认）image
#   make FINE_LOCK=1                     → 细粒度锁版 image
#   切换开关会自动重新链接内核，用户程序不受此开关影响。
# -----------------------------------------------------------------------
FINE_LOCK       ?= 0
ifeq ($(FINE_LOCK),1)
KERNEL_LOCK_MODE = fine
KERNEL_LOCK_CFLAGS = -DFINE_GRAIN_LOCK
else
KERNEL_LOCK_MODE = big
endif

BOOT_INCLUDE    = -I$(DIR_ARCH)/include
BOOT_CFLAGS     = $(CFLAGS) $(BOOT_INCLUDE) -no-pie -Wl,--build-id=none -Wl,--defsym=TEXT_START=$(BOOTLOADER_ENTRYPOINT) -T riscv.lds

KERNEL_INCLUDE  = -I$(DIR_ARCH)/include -Iinclude -Idrivers
KERNEL_CFLAGS   = $(CFLAGS) $(KERNEL_LOCK_CFLAGS) $(KERNEL_INCLUDE) -no-pie -Wl,--build-id=none -Wl,--defsym=TEXT_START=$(KERNEL_ENTRYPOINT) -T riscv.lds

USER_INCLUDE    = -I$(DIR_TINYLIBC)/include
USER_CFLAGS     = $(CFLAGS) $(USER_INCLUDE)
USER_LDFLAGS    = -L$(DIR_BUILD) -ltinyc -no-pie -Wl,--build-id=none

QEMU_LOG_FILE   = $(DIR_OSLAB)/oslab-log.txt
QEMU_OPTS       = -nographic -machine virt -m 256M -kernel $(UBOOT) -bios none \
                     -drive if=none,format=raw,id=image,file=${ELF_IMAGE} \
                     -device virtio-blk-device,drive=image \
                     -monitor telnet::45454,server,nowait -serial mon:stdio \
                     -D $(QEMU_LOG_FILE) -d oslab
QEMU_DEBUG_OPT  = -s -S
QEMU_SMP_OPT	= -smp 2
QEMU_NET_OPT    = -netdev tap,id=mytap,ifname=tap0,script=$(DIR_QEMU)/etc/qemu-ifup,downscript=$(DIR_QEMU)/etc/qemu-ifdown \
                    -device e1000,netdev=mytap

# -----------------------------------------------------------------------
# UCAS-OS Entrypoints and Variables
# -----------------------------------------------------------------------

DIR_ARCH        = ./arch/riscv
DIR_BUILD       = ./build
DIR_DRIVERS     = ./drivers
DIR_INIT        = ./init
DIR_KERNEL      = ./kernel
DIR_LIBS        = ./libs
DIR_TINYLIBC    = ./tiny_libc
DIR_TEST        = ./test
DIR_TEST_PROJ   = $(DIR_TEST)/test_project$(PROJECT_IDX)

HEADERS_ARCH   := $(wildcard $(DIR_ARCH)/include/*.h $(DIR_ARCH)/include/asm/*.h)
HEADERS_KERNEL := $(HEADERS_ARCH) $(wildcard include/*.h include/os/*.h include/sys/*.h $(DIR_DRIVERS)/*.h)
HEADERS_USER   := $(wildcard $(DIR_TINYLIBC)/include/*.h)

BOOTLOADER_ENTRYPOINT   = 0x50200000
KERNEL_ENTRYPOINT       = 0xffffffc050202000
# P4 C-core：所有用户程序统一链接到 0x10000（虚拟地址空间由页表隔离）
USER_ENTRYPOINT         = 0x10000

# -----------------------------------------------------------------------
# UCAS-OS Kernel Source Files
# -----------------------------------------------------------------------

SRC_BOOT    = $(wildcard $(DIR_ARCH)/boot/*.S)
SRC_ARCH    = $(wildcard $(DIR_ARCH)/kernel/*.S)
SRC_BIOS    = $(wildcard $(DIR_ARCH)/bios/*.c)
SRC_DRIVER  = $(wildcard $(DIR_DRIVERS)/*.c)
SRC_INIT    = $(wildcard $(DIR_INIT)/*.c)
SRC_KERNEL  = $(wildcard $(DIR_KERNEL)/*/*.c)
SRC_LIBS    = $(wildcard $(DIR_LIBS)/*.c)
SRC_START   = $(wildcard $(DIR_ARCH)/kernel/*.c)

SRC_MAIN    = $(SRC_ARCH) $(SRC_START) $(SRC_INIT) $(SRC_BIOS) $(SRC_DRIVER) $(SRC_KERNEL) $(SRC_LIBS) 

ELF_BOOT    = $(DIR_BUILD)/bootblock
ELF_MAIN    = $(DIR_BUILD)/main
ELF_IMAGE   = $(DIR_BUILD)/image

# -----------------------------------------------------------------------
# UCAS-OS User Source Files
# -----------------------------------------------------------------------

SRC_CRT0    = $(wildcard $(DIR_ARCH)/crt0/*.S)
OBJ_CRT0    = $(DIR_BUILD)/$(notdir $(SRC_CRT0:.S=.o))

SRC_LIBC    = $(wildcard ./tiny_libc/*.c)
OBJ_LIBC    = $(patsubst %.c, %.o, $(foreach file, $(SRC_LIBC), $(DIR_BUILD)/$(notdir $(file))))
LIB_TINYC   = $(DIR_BUILD)/libtinyc.a

# shell 在 test/ 下；各 Project 的测试程序从 DIR_TEST_PROJ 选取。
# 所有 app 统一链接到 USER_ENTRYPOINT（0x10000），各自有独立页表，不再需要窗口。
SRC_SHELL   = $(DIR_TEST)/shell.c
SRC_USER    = $(sort $(SRC_SHELL) $(wildcard $(DIR_TEST_PROJ)/*.c))
ELF_USER    = $(patsubst %.c, %, $(foreach file, $(SRC_USER), $(DIR_BUILD)/$(notdir $(file))))

# -----------------------------------------------------------------------
# Host Linux Tools Source Files
# -----------------------------------------------------------------------

SRC_CREATEIMAGE = ./tools/createimage.c
ELF_CREATEIMAGE = $(DIR_BUILD)/$(notdir $(SRC_CREATEIMAGE:.c=))

# -----------------------------------------------------------------------
# Top-level Rules
# -----------------------------------------------------------------------

all: dirs elf image asm # floppy

dirs:
	@mkdir -p $(DIR_BUILD)

clean:
	rm -rf $(DIR_BUILD)

# SD 卡只接收 bootblock、内核和应用的数据。QEMU 专用填充留在 build/image。
floppy: sd-image
	@set -eu; \
	  part=$$(readlink -e "$(SD_PART)") || { echo '未找到课程 SD 卡第三分区，请检查 USB 接管' >&2; exit 1; }; \
	  parent=$$(lsblk -dn -o PKNAME "$$part"); \
	  usage=$$(lsblk -dn -o FSTYPE,MOUNTPOINT "$$part"); \
	  if [ ! -b "$$part" ] || [ "$$(cat /sys/class/block/$${part##*/}/partition 2>/dev/null)" != 3 ] || \
	     [ -z "$$parent" ] || [ "$$(lsblk -dn -o TRAN "/dev/$$parent")" != usb ] || \
	     [ -n "$$(printf '%s' "$$usage" | tr -d '[:space:]')" ]; then \
	    echo "烧录需要未挂载且无文件系统的 USB 第三分区，当前目标 $$part" >&2; exit 1; \
	  fi; \
	  sectors=$$(cat "/sys/class/block/$${part##*/}/size"); \
	  [ "$$sectors" -ge 131072 ] || { echo '第三分区不足 64 MiB，无法容纳 P4 交换区' >&2; exit 1; }; \
	  payload='$(DIR_BUILD)/p4-sd.img'; \
	  bytes=$$(stat -c %s "$$payload"); \
	  echo "烧录 $$payload 到 $$part"; \
	  sudo dd if="$$payload" of="$$part" bs=512 oflag=direct conv=notrunc,fsync status=progress; \
	  sudo blockdev --flushbufs "$$part"; \
	  sudo cmp -n "$$bytes" "$$payload" "$$part"; \
	  echo 'SD 镜像回读一致'

asm: $(ELF_BOOT) $(ELF_MAIN) $(ELF_USER)
	for elffile in $^; do $(OBJDUMP) -d $$elffile > $(notdir $$elffile).txt; done

gdb:
	$(GDB) $(ELF_MAIN) -ex "target remote:1234"

run:
	$(QEMU) $(QEMU_OPTS)

run-smp:
	$(QEMU) $(QEMU_OPTS) $(QEMU_SMP_OPT)

run-net:
	sudo $(QEMU) $(QEMU_OPTS) $(QEMU_NET_OPT) $(QEMU_SMP_OPT)

debug:
	$(QEMU) $(QEMU_OPTS) $(QEMU_DEBUG_OPT)

debug-smp:
	$(QEMU) $(QEMU_OPTS) $(QEMU_SMP_OPT) $(QEMU_DEBUG_OPT)

debug-net:
	sudo $(QEMU) $(QEMU_OPTS) $(QEMU_NET_OPT) $(QEMU_SMP_OPT) $(QEMU_DEBUG_OPT)

viewlog:
	@if [ ! -e $(QEMU_LOG_FILE) ]; then touch $(QEMU_LOG_FILE); fi
	@tail -f $(QEMU_LOG_FILE)

minicom:
	sudo $(MINICOM) -D $(TTYUSB1) -b 115200

.PHONY: all dirs clean floppy asm gdb run debug viewlog minicom run-net debug-net

# -----------------------------------------------------------------------
# UCAS-OS Rules
# -----------------------------------------------------------------------

$(ELF_BOOT): $(SRC_BOOT) riscv.lds $(HEADERS_ARCH) Makefile | dirs
	$(CC) $(BOOT_CFLAGS) -o $@ $(SRC_BOOT) -e main

# 旧构建目录可能没有标记。仅成功链接后记录本次锁配置。
KERNEL_LOCK_STAMP := $(DIR_BUILD)/.kernel-lock-$(KERNEL_LOCK_MODE)
ifeq ($(wildcard $(KERNEL_LOCK_STAMP)),)
.PHONY: force-kernel-lock
$(ELF_MAIN): force-kernel-lock
endif

$(ELF_MAIN): $(SRC_MAIN) riscv.lds $(HEADERS_KERNEL) Makefile | dirs
	@rm -f $(DIR_BUILD)/.kernel-lock-big $(DIR_BUILD)/.kernel-lock-fine
	$(CC) $(KERNEL_CFLAGS) -o $@ $(SRC_MAIN) -e _boot
	@touch $(KERNEL_LOCK_STAMP)

$(OBJ_CRT0): $(SRC_CRT0) $(HEADERS_ARCH) Makefile | dirs
	$(CC) $(USER_CFLAGS) -I$(DIR_ARCH)/include -c $< -o $@

$(LIB_TINYC): $(OBJ_LIBC)
	$(AR) rcs $@ $^

$(DIR_BUILD)/%.o: $(DIR_TINYLIBC)/%.c $(HEADERS_USER) Makefile | dirs
	$(CC) $(USER_CFLAGS) -c $< -o $@

$(DIR_BUILD)/%: $(DIR_TEST_PROJ)/%.c $(OBJ_CRT0) $(LIB_TINYC) riscv.lds $(HEADERS_USER) Makefile
	$(CC) $(USER_CFLAGS) -o $@ $(OBJ_CRT0) $< $(USER_LDFLAGS) -Wl,--defsym=TEXT_START=$(USER_ENTRYPOINT) -T riscv.lds

$(DIR_BUILD)/%: $(DIR_TEST)/%.c $(OBJ_CRT0) $(LIB_TINYC) riscv.lds $(HEADERS_USER) Makefile
	$(CC) $(USER_CFLAGS) -o $@ $(OBJ_CRT0) $< $(USER_LDFLAGS) -Wl,--defsym=TEXT_START=$(USER_ENTRYPOINT) -T riscv.lds

elf: $(ELF_BOOT) $(ELF_MAIN) $(LIB_TINYC) $(ELF_USER)

.PHONY: elf

# -----------------------------------------------------------------------
# Host Linux Rules
# -----------------------------------------------------------------------

$(ELF_CREATEIMAGE): $(SRC_CREATEIMAGE) | dirs
	$(HOST_CC) $(SRC_CREATEIMAGE) -o $@ -ggdb -Wall

# p4-sd.img 用于烧录。QEMU 的 image 额外补零来模拟 SD 上的交换区。
sd-image: $(ELF_CREATEIMAGE) $(ELF_BOOT) $(ELF_MAIN) $(ELF_USER)
	cd $(DIR_BUILD) && ./createimage --extended $(filter-out createimage, $(^F))
	cd $(DIR_BUILD) && cat kernel.img apps.img > p4-sd.img
	@bytes=$$(stat -c %s "$(DIR_BUILD)/p4-sd.img"); \
	  [ "$$bytes" -gt 0 ] && [ "$$((bytes % 512))" -eq 0 ] && [ "$$bytes" -le 33554432 ] || \
	  { echo 'P4 载荷须对齐扇区且在 32 MiB 交换区起点前结束' >&2; exit 1; }

image: sd-image
	cd $(DIR_BUILD) && cp p4-sd.img image && truncate -s 64M image

.PHONY: sd-image image
