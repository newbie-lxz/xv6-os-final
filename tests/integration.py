#!/usr/bin/env python3
"""Run integrated QEMU tests with a private disk snapshot by default."""

import argparse
import os
import re
import selectors
import signal
import subprocess
import tempfile
import time
from pathlib import Path
from integrity_checks import HEADING as INTEGRITY_HEADING, check_kernel_integrity, patch_image, sha256_file
from manifest_checks import HEADING as MANIFEST_HEADING, check_generator_errors, check_kernel_manifest


def disk_image(security):
    return Path("fs-sec.img" if security else "fs.img")


def make_guest_command(cpus, superpages, sched, security, group):
    return [
        "make", "--no-print-directory", "-s",
        f"CPUS={cpus}", f"SCHED={sched}", f"SECURITY={security}", f"KERNEL_SUPERPAGES={superpages}",
        f"SHA256_SELFTEST={int(group == 'sha256')}",
        f"MANIFEST_SELFTEST={int(group == 'manifest')}",
        f"INTEGRITY_SELFTEST={int(group == 'integrity')}",
    ]


class Qemu:
    def __init__(self, cpus, superpages, logfile, sched, security, group, image=None, *, writable=False):
        target = ["qemu-test"]
        if image is not None:
            target.append(f"QEMU_TEST_IMAGE={image}")
        if writable:
            if image is None:
                raise ValueError("a writable test requires a private image")
            target.append("QEMU_TEST_WRITABLE=1")
        self.qemu = subprocess.Popen(
            make_guest_command(cpus, superpages, sched, security, group) + target,
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            start_new_session=True,
        )
        self.selector = selectors.DefaultSelector()
        self.selector.register(self.qemu.stdout, selectors.EVENT_READ)
        self.logfile = logfile
        self.remaining = b""

    def read_serial(self):
        chunk = os.read(self.qemu.stdout.fileno(), 65536)
        if not chunk:
            raise RuntimeError("QEMU exited before the expected output")
        self.logfile.write(chunk)
        self.logfile.flush()
        self.remaining += chunk.replace(b"\r", b"")

    def expect(self, delimiter, timeout, *, expected_panic=None):
        deadline = time.monotonic() + timeout
        while delimiter not in self.remaining:
            if not self.selector.select(max(0, deadline - time.monotonic())):
                raise RuntimeError(f"timeout waiting for {delimiter!r}")
            self.read_serial()
            before, marker, rest = self.remaining.partition(b"panic:")
            if marker:
                message, newline, _ = rest.partition(b"\n")
                line = marker + message
                if (expected_panic is None or not expected_panic.startswith(line)
                        or (newline and line != expected_panic)
                        or (before and not before.endswith(b"\n"))):
                    raise RuntimeError(self.remaining.decode(errors="replace"))
        result, self.remaining = self.remaining.split(delimiter, 1)
        return result.decode(errors="replace")

    def expect_halt(self, panic_line, timeout):
        output = self.expect(panic_line + b"\n", timeout, expected_panic=panic_line)
        # The panic line is mandatory. Briefly observe the console and require
        # QEMU to remain running until the test deliberately closes it.
        deadline = time.monotonic() + 0.25
        while self.selector.select(max(0, deadline - time.monotonic())):
            self.read_serial()
            if time.monotonic() >= deadline:
                break
        if self.qemu.poll() is not None:
            raise RuntimeError("QEMU exited after the panic instead of halting")
        return output + (panic_line + b"\n" + self.remaining).decode(errors="replace")

    def execute(self, command, *patterns, timeout=25, forbidden=()):
        start = time.monotonic()
        self.qemu.stdin.write(command.encode() + b"\n")
        self.qemu.stdin.flush()
        output = self.expect(b"\n$ ", timeout)
        for pattern in patterns:
            if not re.search(pattern, output, re.MULTILINE):
                raise RuntimeError(f"{command!r} missing /{pattern}/\n{output[-3000:]}")
        for pattern in forbidden:
            if re.search(pattern, output, re.MULTILINE):
                raise RuntimeError(f"{command!r} contained /{pattern}/\n{output[-3000:]}")
        print(f"PASS {command} ({time.monotonic() - start:.1f}s)", flush=True)
        return output

    def check_audit(self, total, mask=None):
        self.qemu.stdin.write(b"\x10")  # xv6 console Ctrl-P
        self.qemu.stdin.flush()
        self.expect(b"audit: ", 5)
        line = self.expect(b"\n", 5)
        kept = min(total, 128)
        expected = f"total={total} kept={kept} overwritten={total-kept}"
        match = re.fullmatch(expected + r" cpus=0x([0-9a-f]+) state=OK", line)
        if not match or (mask is not None and int(match[1], 16) != mask):
            raise RuntimeError(f"audit expected {expected}, CPU mask {mask}, got {line}")
        print(f"PASS audit: {line}", flush=True)

    def close(self):
        try:
            if self.qemu.poll() is None:
                self.qemu.stdin.write(b"\x01x")
                self.qemu.stdin.flush()
                self.qemu.wait(timeout=3)
        except (BrokenPipeError, subprocess.TimeoutExpired):
            if self.qemu.poll() is None:
                os.killpg(self.qemu.pid, signal.SIGKILL)
            self.qemu.wait()
        finally:
            self.selector.close()


def run(group, cpus, superpages, path, sched, security=0, image=None, changed_cat=False):
    with path.open("wb") as logfile:
        qemu = Qemu(cpus, superpages, logfile, sched, security, group, image)
        try:
            boot = qemu.expect(b"\n$ ", 60)
            assert "xv6 kernel is booting" in boot and "init: starting sh" in boot, boot
            for hart in range(1, cpus):
                assert f"hart {hart} starting" in boot, boot
            print(f"PASS boot ({cpus} CPUs)", flush=True)
            if ("security: sandbox audit enabled" in boot) != bool(security):
                raise RuntimeError("unexpected security configuration")
            if (security and "boot integrity: passed " not in boot
                    or not security and "boot integrity: " in boot):
                raise RuntimeError("unexpected boot integrity configuration")
            if group == "integrity":
                check_kernel_integrity(boot, changed_cat)
            elif INTEGRITY_HEADING in boot:
                raise RuntimeError("unexpected inode integrity self test on normal boot")
            if group == "sha256":
                names = (
                    "Empty input", "abc", "Multi-block", "Padding boundary", "Binary input",
                    "Incremental hashing", "Independent contexts", "Million a",
                )
                _, heading, rest = boot.partition("SHA-256 Self Test\n")
                expected = [f"[PASS] {name}" for name in names] + ["ALL SHA256 TESTS PASSED"]
                result = rest.splitlines()[:len(expected)]
                if not heading or result != expected:
                    raise RuntimeError(f"missing or incomplete SHA-256 self test\n{boot}")
                print(heading + "\n".join(result), flush=True)
            elif "SHA-256 Self Test" in boot:
                raise RuntimeError("unexpected SHA-256 self test on normal boot")
            if group == "manifest":
                check_kernel_manifest(boot)
                check_generator_errors()
                print("ALL MANIFEST TESTS PASSED", flush=True)
            elif MANIFEST_HEADING in boot:
                raise RuntimeError("unexpected manifest self test on normal boot")
            elif group == "access":
                qemu.execute("metadatatest", "^METADATA SYSCALLS PASSED$", forbidden=("FAIL",))
                output = qemu.execute("accesstest", "^ACCESS MATRIX PASSED$",
                                      forbidden=("FAIL",), timeout=60)
                print(output.strip(), flush=True)
                qemu.execute("chown 1001 100 cat", forbidden=("cannot",))
                qemu.execute("chmod 750 cat", forbidden=("cannot",))
                qemu.execute("runas 1002 100 cat sample", "^hello$")
                qemu.execute("runas 1003 200 cat sample", "^exec: permission denied$",
                             "^runas: exec cat failed$", forbidden=("^hello$",))
                qemu.execute("runas 1003 200 verify cat", "^verify: cat permission-denied$")
                qemu.execute("chmod 644 cat", forbidden=("cannot",))
                qemu.execute("cat sample", "^exec: permission denied$", "^exec cat failed$")
                qemu.execute("chmod 755 cat", forbidden=("cannot",))
                qemu.execute("verify cat", "^verify: cat ok$")
                qemu.execute("cat sample", "^hello$")
                # 2 metadata, 43 matrix, 8 directory/link/device, 2 exec and 1 verify.
                qemu.execute("secstat", "^access totals: file=56 process=0$",
                             "^cumulative denials: sandbox=0 exec-integrity=0$")
                qemu.check_audit(56)
                print("ALL ACCESS TESTS PASSED", flush=True)
            elif group == "security":
                qemu.check_audit(0, 0)
                # Neither an ordinary error nor an explicit exception is a denial.
                qemu.execute("cat absent", "cannot open")
                qemu.execute("echo visible > sample")
                qemu.execute("sandbox 32768 sample cat sample", "^visible$")
                qemu.check_audit(0, 0)
                qemu.execute("sandbox 32768 - cat sample", "cannot open", forbidden=("^visible$",))
                qemu.check_audit(1)
                # Fill and wrap the ring. At most four workers keep every
                # worker represented in the most recent 128 events.
                total = 1
                for _ in range(128 // (32 * cpus) + 1):
                    qemu.execute("audittest", f"^audittest: {cpus} workers, {32*cpus} denied opens$")
                    total += 32 * cpus
                    qemu.check_audit(total, (1 << cpus) - 1 if cpus <= 4 else None)
            elif group == "smoke":
                qemu.execute("echo copy-data | copy", "^copy-data$")
                qemu.execute("sleep 2", forbidden=("usage:", "exec .* failed"))
                primes = (2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37)
                qemu.execute("primes", "^" + "\n".join(f"prime {n}" for n in primes) + "$")
                qemu.execute("sixfive sixfive.txt", "^5$", "^100$", "^18$", "^6$")
                qemu.execute("mkdir tryfind")
                qemu.execute("echo ok > tryfind/match")
                qemu.execute("find . match", "^./tryfind/match$")
                qemu.execute("find . match -exec cat", "^ok$")
                # Exceed both the old recursive stack limit and NOFILE.
                deep = "tryfind"
                for _ in range(17):
                    deep += "/d"
                    qemu.execute(f"mkdir {deep}", forbidden=("failed",))
                qemu.execute(f"echo nested > {deep}/needle")
                qemu.execute("find tryfind needle", f"^{deep}/needle$", forbidden=("usertrap", "cannot read"))
                qemu.execute("find tryfind needle -exec cat", "^nested$", forbidden=("usertrap", "cannot read"))
                qemu.execute("sysinfo", "^freemem [1-9][0-9]+ bytes$", "^nproc [1-9][0-9]*$")
                qemu.execute("trace 32768 cat tryfind/match", r"^\d+: syscall open -> [0-9]+$", "^ok$")
                # On SMP the child can log its open before the parent logs fork.
                trace = qemu.execute("trace 32770 find tryfind match -exec cat", "^ok$")
                child = re.search(r"^\d+: syscall fork -> ([1-9]\d*)$", trace, re.MULTILINE)
                if not child or not re.search(rf"^{child[1]}: syscall open -> \d+$", trace, re.MULTILINE):
                    raise RuntimeError(f"missing inherited trace after fork/exec\n{trace}")
                qemu.execute("sandbox 32768 - cat tryfind/match", "cannot open", forbidden=("^ok$",))
                qemu.execute("sandbox 32768 tryfind/match cat tryfind/match", "^ok$")
                qemu.execute("ostest", "^ostest: OK$")
                qemu.execute("bttest", r"^backtrace:\n0x[0-9a-f]+")
                qemu.execute("alarmtest", "test0 passed", "test1 passed", "test2 passed", "test3 passed", timeout=120)
                qemu.execute("symlinktest", "^test symlinks: ok$", "^test concurrent symlinks: ok$", timeout=90)
                qemu.execute("ln -s match tryfind/rel")
                qemu.execute("cat tryfind/rel", "^ok$")
            elif group == "paging":
                count = "[1-9][0-9]*" if superpages else "0"
                kernel = ()
                if superpages:
                    kernel = (r"^ \.\. \.\.0x0000000080200000: .*pa 0x0000000080200000 flags 0x[4c]?7$",
                              r"^ \.\. \.\. \.\.0x0000000080000000: .*pa 0x0000000080000000 flags 0x4?b$")
                qemu.execute("pgtbltest", *kernel, r"^va 0x3FFFFFF000 .*pa 0x800[0-9A-F]+ ",
                             "^print_pgtbl: OK$", "^ugetpid_test: OK$",
                             "^pgaccess_test: OK$", f"^kernel 2 MiB mappings: {count}$",
                             "^pgtbltest: all tests succeeded$", timeout=70)
                if superpages:
                    qemu.execute("cowtest", "ALL COW TESTS PASSED", timeout=240)
            elif group in ("locks", "rw"):
                if group == "locks":
                    qemu.execute("kalloctest", *[f"^test{i} OK$" for i in range(1, 5)], timeout=300)
                qemu.execute("rwlktest --solo", "^rwlktest: incomplete group rejected$", timeout=10)
                qemu.execute("rwlktest", "^rwlktest: 4/4 CPUs succeeded$", timeout=180)
            elif group == "sched":
                command = "schedclasstest" if sched == "classes" else "mlfqtest"
                qemu.execute(command, f"^{command}: OK$", timeout=80)
            elif group == "fs":
                qemu.execute("bigfile", "^wrote 65803 blocks$", "^bigfile recreate and truncate: OK$",
                             "^bigfile done; ok$", timeout=600)
            elif group == "regression":
                qemu.execute("usertests -q", "^ALL TESTS PASSED$", timeout=900)
            elif group == "usertests":
                qemu.execute("usertests", "^ALL TESTS PASSED$", timeout=3600)
        finally:
            qemu.close()


def run_integrity_suite(cpus, superpages, log, sched, security):
    group = "integrity"
    kernel = Path("kernel/kernel")
    manifest = Path("kernel/_manifest_entries.inc")
    original = disk_image(security)
    subprocess.run(make_guest_command(cpus, superpages, sched, security, group)
                   + [kernel, original], check=True)
    checksums = {path: sha256_file(path) for path in (kernel, manifest, original)}
    for path, digest in checksums.items():
        print(f"SHA256 before {path} {digest}", flush=True)

    print("=== Normal image ===", flush=True)
    run(group, cpus, superpages, log, sched, security, image=original)
    with tempfile.TemporaryDirectory(prefix="xv6-integrity-") as directory:
        changed = Path(directory) / "changed.img"
        print("=== Equal-length /cat modification ===", flush=True)
        patch_image(original, changed, "cat")
        changed_digest = sha256_file(changed)
        print(f"SHA256 modified image {changed_digest}", flush=True)
        run(group, cpus, superpages, log.with_name(log.stem + "-changed.log"),
            sched, security, image=changed, changed_cat=True)
        if sha256_file(changed) != changed_digest:
            raise RuntimeError("QEMU wrote to the modified image fixture")
        if any(sha256_file(path) != checksums[path] for path in (kernel, manifest)):
            raise RuntimeError("kernel or manifest changed during the modified-image test")

    print("=== Original image restored ===", flush=True)
    run(group, cpus, superpages, log.with_name(log.stem + "-restored.log"),
        sched, security, image=original)
    for path, digest in checksums.items():
        after = sha256_file(path)
        print(f"SHA256 after  {path} {after}", flush=True)
        if after != digest:
            raise RuntimeError(f"{path} changed during the integrity test")
    print("ALL INTEGRITY TESTS PASSED", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("group", choices=[
        "access", "integrity", "manifest", "sha256", "security", "smoke", "paging", "locks", "rw", "sched", "fs", "regression", "usertests",
    ])
    parser.add_argument("--cpus", type=int, choices=range(1, 9), default=4)
    parser.add_argument("--superpages", type=int, choices=(0, 1), default=1)
    parser.add_argument("--security", type=int, choices=(0, 1), default=0)
    parser.add_argument("--sched", choices=("mlfq", "classes"), default="mlfq")
    parser.add_argument("--log", type=Path, required=True)
    args = parser.parse_args()
    if args.group in ("access", "integrity", "manifest", "sha256", "security") and not args.security:
        parser.error(f"{args.group} tests require --security 1")
    args.log.parent.mkdir(parents=True, exist_ok=True)
    if args.group == "integrity":
        run_integrity_suite(args.cpus, args.superpages, args.log, args.sched, args.security)
    else:
        run(args.group, args.cpus, args.superpages, args.log, args.sched, args.security)


if __name__ == "__main__":
    main()
