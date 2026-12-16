
# Build all integrated course labs into one kernel and disk image.
-include conf/lab.mk

KERNEL_SUPERPAGES ?= 1
SCHED ?= mlfq
GRADE ?= integration
K=kernel
U=user

OBJS = \
  $K/entry.o \
  $K/kalloc.o \
  $K/string.o \
  $K/main.o \
  $K/vm.o \
  $K/proc.o \
  $K/swtch.o \
  $K/trampoline.o \
  $K/trap.o \
  $K/syscall.o \
  $K/sysproc.o \
  $K/bio.o \
  $K/fs.o \
  $K/log.o \
  $K/sleeplock.o \
  $K/file.o \
  $K/pipe.o \
  $K/exec.o \
  $K/sysfile.o \
  $K/kernelvec.o \
  $K/plic.o \
  $K/virtio_disk.o

ifeq ($(SCHED),classes)
OBJS += $K/schedclass.o
SCHED_FLAGS = -DSCHED_CLASSES
else ifneq ($(SCHED),mlfq)
$(error SCHED must be mlfq or classes)
endif

# Leave the existing scheduler and default image unchanged.
NET ?= 0
ifeq ($(NET),1)
XCFLAGS += -DLAB_NET
OBJS += $K/tulip.o $K/net.o
else ifneq ($(NET),0)
$(error NET must be 0 or 1)
endif

OBJS_KCSAN = \
  $K/rwtest.o \
  $K/start.o \
  $K/console.o \
  $K/printf.o \
  $K/uart.o \
  $K/spinlock.o

ifdef KCSAN
OBJS_KCSAN += \
	$K/kcsan.o
endif





# riscv64-unknown-elf- or riscv64-linux-gnu-
# perhaps in /opt/riscv/bin
#TOOLPREFIX = 

# Try to infer the correct TOOLPREFIX if not set
ifndef TOOLPREFIX
TOOLPREFIX := $(shell if riscv64-unknown-elf-objdump -i 2>&1 | grep 'elf64-big' >/dev/null 2>&1; \
	then echo 'riscv64-unknown-elf-'; \
	elif riscv64-elf-objdump -i 2>&1 | grep 'elf64-big' >/dev/null 2>&1; \
	then echo 'riscv64-elf-'; \
	elif riscv64-linux-gnu-objdump -i 2>&1 | grep 'elf64-big' >/dev/null 2>&1; \
	then echo 'riscv64-linux-gnu-'; \
	elif riscv64-unknown-linux-gnu-objdump -i 2>&1 | grep 'elf64-big' >/dev/null 2>&1; \
	then echo 'riscv64-unknown-linux-gnu-'; \
	else echo "***" 1>&2; \
	echo "*** Error: Couldn't find a riscv64 version of GCC/binutils." 1>&2; \
	echo "*** To turn off this error, run 'gmake TOOLPREFIX= ...'." 1>&2; \
	echo "***" 1>&2; exit 1; fi)
endif

QEMU = qemu-system-riscv64
MIN_QEMU_VERSION = 7.2

CC = $(TOOLPREFIX)gcc
AS = $(TOOLPREFIX)gas
LD = $(TOOLPREFIX)ld
OBJCOPY = $(TOOLPREFIX)objcopy
OBJDUMP = $(TOOLPREFIX)objdump

CFLAGS = -Wall -Werror -O -fno-omit-frame-pointer -ggdb -gdwarf-2
# GCC 15 may default to RVA23 extensions outside the emulated baseline.
CFLAGS += -march=rv64gc
ASFLAGS += -march=rv64gc

XCFLAGS += -DKERNEL_SUPERPAGES=$(KERNEL_SUPERPAGES)

CFLAGS += $(XCFLAGS)
CFLAGS += -MD
CFLAGS += -mcmodel=medany
CFLAGS += -ffreestanding
CFLAGS += -fno-common -nostdlib
CFLAGS += -fno-builtin-strncpy -fno-builtin-strncmp -fno-builtin-strlen -fno-builtin-memset
CFLAGS += -fno-builtin-memmove -fno-builtin-memcmp -fno-builtin-log -fno-builtin-bzero
CFLAGS += -fno-builtin-strchr -fno-builtin-exit -fno-builtin-malloc -fno-builtin-putc
CFLAGS += -fno-builtin-free
CFLAGS += -fno-builtin-memcpy -Wno-main
CFLAGS += -fno-builtin-printf -fno-builtin-fprintf -fno-builtin-vprintf
CFLAGS += -I.
CFLAGS += $(shell $(CC) -fno-stack-protector -E -x c /dev/null >/dev/null 2>&1 && echo -fno-stack-protector)


ifdef KCSAN
CFLAGS += -DKCSAN
KCSANFLAG = -fsanitize=thread -fno-inline
endif

# Disable PIE when possible (for Ubuntu 16.10 toolchain)
ifneq ($(shell $(CC) -dumpspecs 2>/dev/null | grep -e '[^f]no-pie'),)
CFLAGS += -fno-pie -no-pie
endif
ifneq ($(shell $(CC) -dumpspecs 2>/dev/null | grep -e '[^f]nopie'),)
CFLAGS += -fno-pie -nopie
endif

LDFLAGS = -z max-page-size=4096

$K/kernel: $(OBJS) $(OBJS_KCSAN) $K/kernel.ld
	$(LD) $(LDFLAGS) -T $K/kernel.ld -o $K/kernel $(OBJS) $(OBJS_KCSAN)
	$(OBJDUMP) -S $K/kernel > $K/kernel.asm
	$(OBJDUMP) -t $K/kernel | sed '1,/SYMBOL TABLE/d; s/ .* / /; /^$$/d' > $K/kernel.sym
$(OBJS): EXTRAFLAG := $(KCSANFLAG)

$K/%.o: $K/%.c
	$(CC) $(CFLAGS) $(EXTRAFLAG) -c -o $@ $<

$K/%.o: $K/%.S
	$(CC) $(ASFLAGS) -g -c -o $@ $<

tags: $(OBJS)
	etags kernel/*.S kernel/*.c

ULIB = $U/ulib.o $U/usys.o $U/printf.o $U/umalloc.o


_%: %.o $(ULIB) $U/user.ld
	$(LD) $(LDFLAGS) -T $U/user.ld -o $@ $< $(ULIB)
	$(OBJDUMP) -S $@ > $*.asm
	$(OBJDUMP) -t $@ | sed '1,/SYMBOL TABLE/d; s/ .* / /; /^$$/d' > $*.sym

$U/usys.S : $U/usys.pl
	perl $U/usys.pl > $U/usys.S

$U/usys.o : $U/usys.S
	$(CC) $(CFLAGS) -c -o $U/usys.o $U/usys.S

$U/_forktest: $U/forktest.o $(ULIB)
	# forktest has less library code linked in - needs to be small
	# in order to be able to max out the proc table.
	$(LD) $(LDFLAGS) -N -e main -Ttext 0 -o $U/_forktest $U/forktest.o $U/ulib.o $U/usys.o
	$(OBJDUMP) -S $U/_forktest > $U/forktest.asm

mkfs/mkfs: mkfs/mkfs.c $K/fs.h $K/param.h
	gcc $(XCFLAGS) -Werror -Wall -I. -o mkfs/mkfs mkfs/mkfs.c

# Prevent deletion of intermediate files, e.g. cat.o, after first build, so
# that disk image changes after first build are persistent until clean.  More
# details:
# http://www.gnu.org/software/make/manual/html_node/Chained-Rules.html
.PRECIOUS: %.o

UPROGS=\
	$U/_cat\
	$U/_echo\
	$U/_forktest\
	$U/_grep\
	$U/_init\
	$U/_kill\
	$U/_ln\
	$U/_ls\
	$U/_mkdir\
	$U/_rm\
	$U/_sh\
	$U/_stressfs\
	$U/_usertests\
	$U/_grind\
	$U/_wc\
	$U/_zombie\
	$U/_logstress\
	$U/_forphan\
	$U/_dorphan\

UPROGS += \
	$U/_alarmtest \
	$U/_bigfile \
	$U/_bttest \
	$U/_call \
	$U/_copy \
	$U/_cowtest \
	$U/_find \
	$U/_kalloctest \
	$U/_memdump \
	$U/_mlfqtest \
	$U/_ostest \
	$U/_pgtbltest \
	$U/_primes \
	$U/_rwlktest \
	$U/_sandbox \
	$U/_sixfive \
	$U/_sleep \
	$U/_symlinktest \
	$U/_sysinfo \
	$U/_trace

ifeq ($(SCHED),classes)
UPROGS += $U/_schedclasstest
endif

ifeq ($(NET),1)
UPROGS += $U/_nettest
endif

UEXTRA = user/findtest.sh user/sixfive.txt

fs.img: mkfs/mkfs README $(UEXTRA) $(UPROGS)
	mkfs/mkfs $@.tmp README $(UEXTRA) $(UPROGS)
	mv -f $@.tmp $@

newfs.img: 
	-mv -f fs.img fs.img.bk

-include kernel/*.d user/*.d

clean:
	rm -rf *.tex *.dvi *.idx *.aux *.log *.ind *.ilg *.dSYM *.zip *.pcap \
	*/*.o */*.d */*.asm */*.sym \
	$K/kernel fs.img fs.img.tmp $K/_sched-mlfq $K/_sched-classes $U/_schedclasstest $U/_nettest $K/_net-0 $K/_net-1 \
	mkfs/mkfs .gdbinit \
        $U/usys.S \
	$(UPROGS)

# try to generate a unique GDB port
GDBPORT = $(shell expr `id -u` % 5000 + 25000)
# QEMU's gdb stub command line changed in 0.11
QEMUGDB = $(shell if $(QEMU) -help | grep -q '^-gdb'; \
	then echo "-gdb tcp::$(GDBPORT)"; \
	else echo "-s -p $(GDBPORT)"; fi)
ifndef CPUS
CPUS := 4
endif

FWDPORT1 = $(shell expr `id -u` % 5000 + 25999)
FWDPORT2 = $(shell expr `id -u` % 5000 + 30999)

QEMUOPTS = -machine virt -bios none -kernel $K/kernel -m 128M -smp $(CPUS) -nographic
QEMUOPTS += -global virtio-mmio.force-legacy=false
QEMUOPTS += -drive file=fs.img,if=none,format=raw,id=x0
QEMUOPTS += -device virtio-blk-device,drive=x0,bus=virtio-mmio-bus.0


ifeq ($(NET),1)
QEMUOPTS += -netdev user,id=labnet,restrict=on,hostfwd=udp:127.0.0.1:$(FWDPORT1)-:2000,hostfwd=udp:127.0.0.1:$(FWDPORT2)-:2001
QEMUOPTS += -device tulip,netdev=labnet,bus=pcie.0,addr=1,mac=52:54:00:12:34:56
endif

# makes a new fs.img
qemu: check-qemu-version newfs.img $K/kernel fs.img
	$(QEMU) $(QEMUOPTS)

# runs with existing fs.img, if present
qemu-fs: check-qemu-version $K/kernel fs.img
	$(QEMU) $(QEMUOPTS)

.gdbinit: .gdbinit.tmpl-riscv
	sed "s/:1234/:$(GDBPORT)/" < $^ > $@

qemu-gdb: $K/kernel .gdbinit fs.img
	@echo "*** Now run 'gdb' in another window." 1>&2
	$(QEMU) $(QEMUOPTS) -S $(QEMUGDB)


##
##  FOR testing lab grading script
##

ifneq ($(V),@)
GRADEFLAGS += -v
endif

print-gdbport:
	@echo $(GDBPORT)

grade:
ifeq ($(GRADE),integration)
	@mkdir -p test-results
	@set -e; for group in smoke paging sched locks fs regression; do \
	  cpus=$(CPUS); [ "$$group" != fs ] || cpus=1; \
	  python3 tests/integration.py $$group --cpus $$cpus \
	    --superpages $(KERNEL_SUPERPAGES) --log test-results/$$group.log; \
	done
else
	./grade-lab-$(GRADE) $(GRADEFLAGS)
endif

##
## FOR submissions
##

submit-check:
	@if ! test -d .git; then \
		echo No .git directory, is this a git repository?; \
		false; \
	fi
	@if test "$$(git symbolic-ref HEAD)" != refs/heads/final-integration; then \
		git branch; \
		read -p "You are not on the final-integration branch.  Hand-in the current branch? [y/N] " r; \
		test "$$r" = y; \
	fi
	@if ! git diff-files --quiet || ! git diff-index --quiet --cached HEAD; then \
		git status -s; \
		echo; \
		echo "You have uncomitted changes.  Please commit or stash them."; \
		false; \
	fi
	@if test -n "`git status -s`"; then \
		git status -s; \
		read -p "Untracked files will not be handed in.  Continue? [y/N] " r; \
		test "$$r" = y; \
	fi

zipball: clean submit-check
	git archive --verbose --format zip --output lab.zip HEAD

.PHONY: zipball clean grade submit-check check-qemu-version

QEMU_VERSION := $(shell $(QEMU) --version | head -n 1 | sed -E 's/^QEMU emulator version ([0-9]+\.[0-9]+)\..*/\1/')
check-qemu-version:
	@if [ "$(shell echo "$(QEMU_VERSION) >= $(MIN_QEMU_VERSION)" | bc)" -eq 0 ]; then \
		echo "ERROR: Need qemu version >= $(MIN_QEMU_VERSION)"; \
		exit 1; \
	fi

# Changing scheduler changes struct proc and the programs in the image.
sched_config := $K/_sched-$(SCHED)
$(sched_config):
	rm -f $K/_sched-mlfq $K/_sched-classes
	touch $@
sched_objects := $(patsubst %.c,%.o,$(wildcard $K/*.c))
$(sched_objects): private CFLAGS += $(SCHED_FLAGS)
$(sched_objects) fs.img: $(sched_config)

# Rebuild the mapper and its guest check when the configuration changes.
superpage_config := .kernel-superpages-$(KERNEL_SUPERPAGES)
$(superpage_config):
	rm -f .kernel-superpages-0 .kernel-superpages-1
	touch $@
$K/vm.o $U/pgtbltest.o: $(superpage_config)

# Rebuild all C objects and assembly syscall stubs on network mode changes.
net_config := $K/_net-$(NET)
$(net_config):
	rm -f $K/_net-0 $K/_net-1
	touch $@
$(sched_objects) $(ULIB) $(patsubst $U/_%,$U/%.o,$(UPROGS)) fs.img: $(net_config)

.PHONY: test-net
test-net:
	$(MAKE) NET=1 $K/kernel fs.img
	python3 tests/netcheck.py --selftest
	python3 tests/netcheck.py

.PHONY: qemu-test
qemu-test: check-qemu-version $K/kernel fs.img
	$(QEMU) $(QEMUOPTS) -snapshot
