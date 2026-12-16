"""Paired measurements on fresh images from the current working tree."""
import hashlib
import json
import os
from pathlib import Path
import select
import shutil
import statistics
import subprocess
import tempfile
import time

from common import ROOT, copy_sources, new_logs

HERE = Path(__file__).resolve().parent
CASES = {"boot": "boot", "exec": "exec x40", "read": "read x5000", "deny": "deny x30000"}


def build(work, logs, mode):
    disk = "fs-sec.img" if mode else "fs.img"
    command = ["make", "CPUS=1", "SCHED=mlfq", "KERNEL_SUPERPAGES=1",
               f"SECURITY={mode}", "kernel/kernel", disk]
    with (logs / f"build-{mode}.log").open("w") as out:
        print(*command, file=out, flush=True)
        subprocess.run(command, cwd=work, stdout=out, stderr=subprocess.STDOUT, check=True)
    shutil.copyfile(work / "kernel/kernel", work / f"kernel-{mode}")
    return work / disk


def sample(work, mode, disk, log):
    shutil.copyfile(disk, work / "trial.img")
    command = ["qemu-system-riscv64", "-machine", "virt", "-bios", "none",
               "-kernel", f"kernel-{mode}", "-m", "128M", "-smp", "1", "-nographic",
               "-global", "virtio-mmio.force-legacy=false", "-drive",
               "file=trial.img,if=none,format=raw,id=x0", "-device",
               "virtio-blk-device,drive=x0,bus=virtio-mmio-bus.0"]
    output = bytearray()
    cursor = 0

    def expect(marker):
        nonlocal cursor
        deadline = time.monotonic() + 60
        while marker not in output[cursor:]:
            if not select.select([q.stdout], [], [], max(0, deadline - time.monotonic()))[0]:
                raise TimeoutError(f"{marker!r} missing, see {log}")
            data = os.read(q.stdout.fileno(), 8192)
            output.extend(data.replace(b"\r", b""))
            if not data or b"panic:" in output or b"S4 failed" in output:
                raise RuntimeError(f"guest failure, see {log}")
        cursor = output.index(marker, cursor) + len(marker)
        return time.monotonic()

    start = time.monotonic()
    with subprocess.Popen(command, cwd=work, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT) as q:
        try:
            ms = {"boot": 1000 * (expect(b"\n$ ") - start)}
            if b"init: starting sh" not in output or (b"boot integrity: passed 2" in output) != bool(mode):
                raise RuntimeError(f"unexpected boot, see {log}")
            q.stdin.write(b"s4bench\n")
            q.stdin.flush()
            for case in ("exec", "read", "deny"):
                start = expect(f"{case} start\n".encode())
                ms[case] = 1000 * (expect(f"{case} done\n".encode()) - start)
            if mode:
                expect(b"audit verified\n")
            expect(b"S4 passed\n")
            expect(b"$ ")
            return ms
        finally:
            q.kill()
            q.wait()
            log.write_bytes(output)


def summarize(rows):
    lines = ["Performance | 1 CPU | MLFQ | superpages on | 1 warmup + 7 runs per mode",
             "Batch (ms)     SECURITY=0 median [min,max]   SECURITY=1 median [min,max]   Change"]
    for key, label in CASES.items():
        cells, medians = [], []
        for mode in (0, 1):
            data = [r["ms"][key] for r in rows if r["round"] and r["security"] == mode]
            mid = statistics.median(data)
            medians.append(mid)
            cells.append(f"{mid:.3f} [{min(data):.2f},{max(data):.2f}]")
        delta = 100 * (medians[1] / medians[0] - 1)
        lines.append(f"{label:<15}{cells[0]:<30}{cells[1]:<30}{delta:+.1f}%")
    return "\n".join(lines) + "\n"


def measure(logs):
    print("Logs", logs, flush=True)
    rows = []
    with tempfile.TemporaryDirectory(prefix="xv6-s4-") as tmp:
        work = Path(tmp)
        copy_sources(ROOT, work, logs)
        shutil.copyfile(HERE / "s4bench.c", work / "user/s4bench.c")
        makefile = work / "Makefile"
        original = makefile.read_text()
        if original.count("\nUEXTRA =") != 1:
            raise RuntimeError("Check the temporary UPROGS insertion point")
        makefile.write_text(original.replace("\nUEXTRA =", "\nUPROGS += $U/_s4bench\nUEXTRA ="))
        disks = [build(work, logs, mode) for mode in (0, 1)]
        files = [makefile, work / "user/s4bench.c", work / "kernel-0", work / "kernel-1", *disks]
        with (logs / "sha256.txt").open("w") as out:
            for path in files + [Path(__file__).resolve()]:
                digest = hashlib.sha256()
                with path.open("rb") as src:
                    for chunk in iter(lambda: src.read(1024 * 1024), b""):
                        digest.update(chunk)
                print(digest.hexdigest(), path.name, file=out)
        for i in range(8):
            for mode in (i % 2, 1 - i % 2):
                print(f"round={i} SECURITY={mode}", flush=True)
                ms = sample(work, mode, disks[mode], logs / f"serial-{i}-{mode}.log")
                rows.append({"round": i, "security": mode, "ms": ms})
                (logs / "samples.json").write_text(json.dumps(rows, indent=2) + "\n")
    summary = summarize(rows)
    (logs / "summary.log").write_text(summary)
    print(summary, end="")


if __name__ == "__main__":
    measure(new_logs("performance-"))
