
# Build all integrated course labs into one kernel and disk image.
-include conf/lab.mk

KERNEL_SUPERPAGES ?= 1
SCHED ?= mlfq
SECURITY ?= 0
SHA256_SELFTEST ?= 0
MANIFEST_SELFTEST ?= 0
INTEGRITY_SELFTEST ?= 0
GRADE ?= integration
TEST_GROUPS ?= smoke mmap paging sched locks fs regression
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

ifeq ($(SECURITY),1)
OBJS += $K/audit.o $K/sha256.o $K/manifest.o $K/integrity.o $K/boot_integrity.o $K/exec_integrity.o
else ifneq ($(SECURITY),0)
$(error SECURITY must be 0 or 1)
endif

ifeq ($(SHA256_SELFTEST),1)
ifneq ($(SECURITY),1)
$(error SHA256_SELFTEST=1 requires SECURITY=1)
endif
OBJS += $K/sha256_test.o
else ifneq ($(SHA256_SELFTEST),0)
$(error SHA256_SELFTEST must be 0 or 1)
endif

ifeq ($(MANIFEST_SELFTEST),1)
ifneq ($(SECURITY),1)
$(error MANIFEST_SELFTEST=1 requires SECURITY=1)
endif
OBJS += $K/manifest_test.o
else ifneq ($(MANIFEST_SELFTEST),0)
$(error MANIFEST_SELFTEST must be 0 or 1)
endif

ifeq ($(INTEGRITY_SELFTEST),1)
ifneq ($(SECURITY),1)
$(error INTEGRITY_SELFTEST=1 requires SECURITY=1)
endif
OBJS += $K/integrity_test.o
else ifneq ($(INTEGRITY_SELFTEST),0)
$(error INTEGRITY_SELFTEST must be 0 or 1)
endif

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
	gcc $(XCFLAGS) -DSECURITY=0 -Werror -Wall -I. -o $@ $<

mkfs/mkfs-sec: mkfs/mkfs.c $K/fs.h $K/param.h $K/elf.h
	gcc $(XCFLAGS) -DSECURITY=1 -Werror -Wall -I. -o $@ $<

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
	$U/_killauthtest \
	$U/_memdump \
	$U/_mmaptest \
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

ifeq ($(SECURITY),1)
UPROGS += $U/_audittest $U/_verify $U/_whoami $U/_runas $U/_identitytest \
          $U/_chmod $U/_chown $U/_metadatatest $U/_accesstest \
          $U/_srun $U/_sandboxtest $U/_auditlog $U/_secstat $U/_auditcheck
FS_IMAGE := fs-sec.img
MKFS := mkfs/mkfs-sec
else
FS_IMAGE := fs.img
MKFS := mkfs/mkfs
endif

UEXTRA = user/findtest.sh user/sixfive.txt

$(FS_IMAGE): $(MKFS) README $(UEXTRA) $(UPROGS)
	$(MKFS) $@.tmp README $(UEXTRA) $(UPROGS)
	mv -f $@.tmp $@

.PHONY: newfs.img qemu qemu-fs qemu-gdb
newfs.img:
	@if test -f "$(FS_IMAGE)"; then mv -f "$(FS_IMAGE)" "$(FS_IMAGE).bk"; fi

-include kernel/*.d user/*.d

clean:
	rm -rf *.tex *.dvi *.idx *.aux *.log *.ind *.ilg *.dSYM *.zip *.pcap \
	*/*.o */*.d */*.asm */*.sym \
	$K/kernel $(FS_IMAGE) $(FS_IMAGE).tmp $K/_sched-mlfq $K/_sched-classes $U/_schedclasstest $U/_nettest $K/_net-0 $K/_net-1 \
	$K/_security-0 $K/_security-1 $U/_audittest $U/_verify $U/_whoami $U/_runas $U/_identitytest \
	$U/_chmod $U/_chown $U/_metadatatest $U/_accesstest $U/_srun $U/_sandboxtest $(MKFS) .gdbinit \
	$U/_auditlog $U/_secstat $U/_auditcheck \
	$K/_sha256-selftest-0 $K/_sha256-selftest-1 \
	$K/_manifest_entries.inc $K/_manifest-selftest-0 $K/_manifest-selftest-1 \
	$K/_integrity-selftest-0 $K/_integrity-selftest-1 \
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
DISK_IMAGE = $(FS_IMAGE)
QEMUOPTS += -drive file=$(DISK_IMAGE),if=none,format=raw,id=x0
QEMUOPTS += -device virtio-blk-device,drive=x0,bus=virtio-mmio-bus.0


ifeq ($(NET),1)
QEMUOPTS += -netdev user,id=labnet,restrict=on,hostfwd=udp:127.0.0.1:$(FWDPORT1)-:2000,hostfwd=udp:127.0.0.1:$(FWDPORT2)-:2001
QEMUOPTS += -device tulip,netdev=labnet,bus=pcie.0,addr=1,mac=52:54:00:12:34:56
endif

# Back up and rebuild the selected image before launching QEMU.
qemu: check-qemu-version $K/kernel newfs.img
	$(MAKE) --no-print-directory $(FS_IMAGE)
	$(QEMU) $(QEMUOPTS)

# Reuse the selected writable image across boots.
qemu-fs: check-qemu-version $K/kernel
	@test -f "$(FS_IMAGE)" || $(MAKE) --no-print-directory $(FS_IMAGE)
	$(QEMU) $(QEMUOPTS)

.gdbinit: .gdbinit.tmpl-riscv
	sed "s/:1234/:$(GDBPORT)/" < $^ > $@

qemu-gdb: $K/kernel .gdbinit
	@test -f "$(FS_IMAGE)" || $(MAKE) --no-print-directory $(FS_IMAGE)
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

.PHONY: grade-security grade-sha256 grade-manifest grade-integrity grade-boot-integrity grade-exec-integrity grade-identity grade-metadata grade-access
.PHONY: grade-sandbox grade-audit grade-killauth
grade-security:
	$(MAKE) --no-print-directory grade GRADE=integration SECURITY=1 TEST_GROUPS=security

grade-sha256:
	$(MAKE) --no-print-directory grade GRADE=integration SECURITY=1 TEST_GROUPS=sha256

grade-manifest:
	$(MAKE) --no-print-directory grade GRADE=integration SECURITY=1 TEST_GROUPS=manifest

grade-integrity:
	$(MAKE) --no-print-directory grade GRADE=integration SECURITY=1 TEST_GROUPS=integrity

grade-identity:
	python3 -B tests/identity_checks.py --cpus $(CPUS) --sched $(SCHED) \
	  --superpages $(KERNEL_SUPERPAGES) --log-dir test-results/identity

grade-access:
	$(MAKE) --no-print-directory grade GRADE=integration SECURITY=1 TEST_GROUPS=access

grade-sandbox:
	python3 -B tests/sandbox_checks.py --cpus $(CPUS) --sched $(SCHED) \
	  --superpages $(KERNEL_SUPERPAGES) --log-dir test-results/sandbox

grade-audit:
	python3 -B tests/audit_checks.py --cpus $(CPUS) --sched $(SCHED) \
	  --superpages $(KERNEL_SUPERPAGES) --log-dir test-results/audit

grade-killauth:
	python3 -B tests/kill_auth_checks.py --cpus $(CPUS) --sched $(SCHED) \
	  --superpages $(KERNEL_SUPERPAGES) --log-dir test-results/kill-auth

grade-metadata:
	python3 -B tests/metadata_checks.py --cpus $(CPUS) --sched $(SCHED) \
	  --superpages $(KERNEL_SUPERPAGES) --log-dir test-results/metadata

grade-exec-integrity:
	python3 -B tests/exec_integrity_checks.py --cpus $(CPUS) --sched $(SCHED) \
	  --superpages $(KERNEL_SUPERPAGES) --log-dir test-results/exec-integrity

grade-boot-integrity:
	python3 -B tests/boot_integrity_checks.py --cpus $(CPUS) --sched $(SCHED) \
	  --superpages $(KERNEL_SUPERPAGES) --log-dir test-results/boot-integrity

grade:
ifeq ($(GRADE),integration)
	@mkdir -p test-results
	@set -e; for group in $(TEST_GROUPS); do \
	  cpus=$(CPUS); case "$$group" in fs) cpus=1;; locks|rw) cpus=4;; esac; \
	  python3 tests/integration.py $$group --cpus $$cpus \
	    --security $(SECURITY) --sched $(SCHED) --superpages $(KERNEL_SUPERPAGES) --log test-results/$$group.log; \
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
$(sched_objects) $(FS_IMAGE): $(sched_config)

# Invalidate security-dependent code and the guest program list on switches.
security_config := $K/_security-$(SECURITY)
$(security_config):
	rm -f $K/_security-0 $K/_security-1
	touch $@
$(sched_objects): private CFLAGS += -DSECURITY=$(SECURITY)
user_objects := $(patsubst %.c,%.o,$(wildcard $U/*.c)) $U/usys.o
$(user_objects): private CFLAGS += -DSECURITY=$(SECURITY)
$(sched_objects) $(user_objects) $(FS_IMAGE): $(security_config)

# Toggling the boot self-test only changes main.o and the kernel link.
sha256_test_config := $K/_sha256-selftest-$(SHA256_SELFTEST)
$(sha256_test_config):
	rm -f $K/_sha256-selftest-0 $K/_sha256-selftest-1
	touch $@
$K/main.o: private CFLAGS += -DSHA256_SELFTEST=$(SHA256_SELFTEST)
$K/main.o: $(sha256_test_config)

manifest_test_config := $K/_manifest-selftest-$(MANIFEST_SELFTEST)
$(manifest_test_config):
	rm -f $K/_manifest-selftest-0 $K/_manifest-selftest-1
	touch $@
$K/main.o: private CFLAGS += -DMANIFEST_SELFTEST=$(MANIFEST_SELFTEST)
$K/main.o: $(manifest_test_config)

integrity_test_config := $K/_integrity-selftest-$(INTEGRITY_SELFTEST)
$(integrity_test_config):
	rm -f $K/_integrity-selftest-0 $K/_integrity-selftest-1
	touch $@
$K/proc.o: private CFLAGS += -DINTEGRITY_SELFTEST=$(INTEGRITY_SELFTEST)
$K/proc.o: $(integrity_test_config)

ifeq ($(SECURITY),1)
# These are the same user ELF prerequisites that mkfs consumes for the enhanced image.
$K/_manifest_entries.inc: tools/genmanifest.py conf/trusted.list $K/fs.h \
                         Makefile $(wildcard conf/lab.mk) $(sched_config) $(security_config) $(UPROGS)
	python3 -B tools/genmanifest.py --config conf/trusted.list --fs-header $K/fs.h --output $@ -- $(UPROGS)
$K/manifest.o: $K/_manifest_entries.inc

# A command-line UPROGS override must also validate membership on a warm build.
ifeq ($(origin UPROGS),command line)
.PHONY: check-overridden-uprogs
$K/_manifest_entries.inc: check-overridden-uprogs
endif
endif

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
$(sched_objects) $(ULIB) $(patsubst $U/_%,$U/%.o,$(UPROGS)) $(FS_IMAGE): $(net_config)

.PHONY: test-net
test-net:
	$(MAKE) NET=1 $K/kernel $(FS_IMAGE)
	python3 tests/netcheck.py --selftest
	NET_TEST_IMAGE=$(FS_IMAGE) python3 tests/netcheck.py

.PHONY: qemu-test
ifndef QEMU_TEST_IMAGE
qemu-test: $(FS_IMAGE)
endif
QEMU_TEST_IMAGE ?= $(FS_IMAGE)
qemu-test: check-qemu-version $K/kernel
ifeq ($(QEMU_TEST_WRITABLE),1)
qemu-test: private DISK_IMAGE = $(QEMU_TEST_IMAGE)
qemu-test:
	$(QEMU) $(QEMUOPTS)
else
# Some Linux sandboxes mount QEMU's snapshot directory read-only.
ifeq ($(shell test -w /var/tmp && echo yes),yes)
qemu-test: private DISK_IMAGE = $(QEMU_TEST_IMAGE)
qemu-test:
	$(QEMU) $(QEMUOPTS) -snapshot
else
qemu-test: private DISK_IMAGE = $$disk
qemu-test:
	@set -e; disk=$$(mktemp); trap 'rm -f "$$disk"' EXIT; \
	  cp --reflink=auto --sparse=always "$(QEMU_TEST_IMAGE)" "$$disk"; \
	  $(QEMU) $(QEMUOPTS)
endif
endif
