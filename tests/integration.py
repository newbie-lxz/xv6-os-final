#!/usr/bin/env python3
"""Run one group in a fresh QEMU snapshot of the integrated disk image."""

import argparse
import os
import re
import selectors
import signal
import subprocess
import time
from pathlib import Path


class Qemu:
    def __init__(self, cpus, superpages, logfile):
        self.qemu = subprocess.Popen(
            ["make", "--no-print-directory", "-s", "qemu-test",
             f"CPUS={cpus}", f"KERNEL_SUPERPAGES={superpages}"],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            start_new_session=True,
        )
        self.selector = selectors.DefaultSelector()
        self.selector.register(self.qemu.stdout, selectors.EVENT_READ)
        self.logfile = logfile
        self.remaining = b""

    def expect(self, delimiter, timeout):
        deadline = time.monotonic() + timeout
        while delimiter not in self.remaining:
            if not self.selector.select(max(0, deadline - time.monotonic())):
                raise RuntimeError(f"timeout waiting for {delimiter!r}")
            chunk = os.read(self.qemu.stdout.fileno(), 65536)
            if not chunk:
                raise RuntimeError("QEMU exited before the expected output")
            self.logfile.write(chunk)
            self.logfile.flush()
            self.remaining += chunk.replace(b"\r", b"")
            if b"panic:" in self.remaining:
                raise RuntimeError(self.remaining.decode(errors="replace"))
        result, self.remaining = self.remaining.split(delimiter, 1)
        return result.decode(errors="replace")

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


def run(group, cpus, superpages, path):
    with path.open("wb") as logfile:
        qemu = Qemu(cpus, superpages, logfile)
        try:
            boot = qemu.expect(b"\n$ ", 60)
            assert "xv6 kernel is booting" in boot and "init: starting sh" in boot, boot
            for hart in range(1, cpus):
                assert f"hart {hart} starting" in boot, boot
            print(f"PASS boot ({cpus} CPUs)", flush=True)
            if group == "smoke":
                qemu.execute("echo copy-data | copy", "^copy-data$")
                qemu.execute("sleep 2", forbidden=("usage:", "exec .* failed"))
                primes = (2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37)
                qemu.execute("primes", "^" + "\n".join(f"prime {n}" for n in primes) + "$")
                qemu.execute("sixfive sixfive.txt", "^5$", "^100$", "^18$", "^6$")
                qemu.execute("mkdir tryfind")
                qemu.execute("echo ok > tryfind/match")
                qemu.execute("find . match", "^./tryfind/match$")
                qemu.execute("find . match -exec cat", "^ok$")
                qemu.execute("sysinfo", "^freemem [1-9][0-9]+ bytes$", "^nproc [1-9][0-9]*$")
                qemu.execute("trace 32768 cat tryfind/match", r"^\d+: syscall open -> [0-9]+$", "^ok$")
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
                qemu.execute("pgtbltest", "^print_pgtbl: OK$", "^ugetpid_test: OK$",
                             "^pgaccess_test: OK$", f"^kernel 2 MiB mappings: {count}$",
                             "^pgtbltest: all tests succeeded$", timeout=70)
                if superpages:
                    qemu.execute("cowtest", "ALL COW TESTS PASSED", timeout=240)
            elif group == "locks":
                qemu.execute("kalloctest", *[f"^test{i} OK$" for i in range(1, 5)], timeout=300)
                qemu.execute("rwlktest", "^rwlktest: 4/4 CPUs succeeded$", timeout=180)
            elif group == "rw":
                qemu.execute("rwlktest", "^rwlktest: 4/4 CPUs succeeded$", timeout=180)
            elif group == "sched":
                qemu.execute("mlfqtest", "^mlfqtest: OK$", timeout=80)
            elif group == "fs":
                qemu.execute("bigfile", "^wrote 65803 blocks$", "^bigfile done; ok$", timeout=600)
            elif group == "regression":
                qemu.execute("usertests -q", "^ALL TESTS PASSED$", timeout=900)
        finally:
            qemu.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("group", choices=["smoke", "paging", "locks", "rw", "sched", "fs", "regression"])
    parser.add_argument("--cpus", type=int, choices=range(1, 9), default=4)
    parser.add_argument("--superpages", type=int, choices=(0, 1), default=1)
    parser.add_argument("--log", type=Path, required=True)
    args = parser.parse_args()
    run(args.group, args.cpus, args.superpages, args.log)


if __name__ == "__main__":
    main()
