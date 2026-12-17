"""Test metadata, on-disk compatibility and persistence across writable boots."""
import argparse
from contextlib import contextmanager
from pathlib import Path
import shutil
import subprocess
import tempfile

from integration import Qemu, disk_image, make_guest_command
from integrity_checks import Xv6Image, sha256_file

PANIC = b"panic: file system format mismatch"
PROOF = r"^-rw-r----- 1003 200 6 proof *$"


def build(args, security, *targets):
    print(f"=== SECURITY={security} {' '.join(map(str, targets))} ===", flush=True)
    subprocess.run(make_guest_command(args.cpus, args.superpages, args.sched, security,
                                      "metadata") + list(targets), check=True)


@contextmanager
def guest(args, label, security, image, *, writable=False, cpus=None):
    print(f"=== {label} ===", flush=True)
    with (args.log_dir / f"{label}.log").open("wb") as log:
        q = Qemu(cpus or args.cpus, args.superpages, log, args.sched, security, "metadata",
                 image, writable=writable)
        try:
            yield q
        finally:
            q.close()


def boot(q, security):
    text = q.expect(b"\n$ ", 60)
    if "init: starting sh" not in text or ("boot integrity: passed " in text) != bool(security):
        raise RuntimeError(text)


def reject(q):
    output = q.expect_halt(PANIC, 60)
    if "init: starting sh" in output or "boot integrity:" in output or "recovering tail" in output:
        raise RuntimeError(output)
    print("PASS incompatible disk format rejected during fsinit", flush=True)


def bigfile(q):
    q.execute("bigfile", r"^wrote 65803 blocks$", r"^bigfile recreate and truncate: OK$",
              r"^bigfile done; ok$", timeout=600)


def first_boot(q):
    boot(q, 1)
    q.execute("whoami", r"^uid=0 gid=0$")
    q.execute("metadatatest", r"^METADATA SYSCALLS PASSED$", forbidden=(r"FAIL",))
    q.execute("ls proof", r"^proof +2 \d+ 6$")
    q.execute("ls -l proof", r"^---------- 1001 100 6 proof *$")
    q.execute("ls -l meta-dir", r"^drwxr-xr-x 1001 100 \d+ \. *$")
    q.execute("runas 1001 100 whoami", r"^uid=1001 gid=100$")
    q.execute("runas 1001 100 chmod 640 proof", forbidden=(r"chmod:",))
    q.execute("ls -l proof", r"^-rw-r----- 1001 100 6 proof *$")
    q.execute("runas 1002 100 whoami", r"^uid=1002 gid=100$")
    q.execute("runas 1002 100 chmod 777 proof", r"^chmod: cannot change mode of proof$")
    q.execute("runas 1001 100 chown 1003 200 proof", r"^chown: cannot change owner of proof$")
    q.execute("chmod 888 proof", r"^chmod: invalid mode$")
    q.execute("chmod 0644 proof", r"^usage: chmod")
    for uid, gid in (("65535", "0"), ("0", "99999999999999"), ("1x", "0")):
        q.execute(f"chown {uid} {gid} proof", r"^chown: invalid UID or GID$")
    q.execute("ls -l proof", r"^-rw-r----- 1001 100 6 proof *$")
    q.execute(f"trace {1 << 48} chown 1003 200 proof", r"syscall chown -> 0$")
    q.execute(f"sandbox {1 << 47} - chmod 777 proof", r"^chmod: cannot change mode of proof$")
    # Two denials in metadatatest, two shell permission failures and one masked chmod.
    q.execute("secstat", "^access totals: file=4 process=0$",
              "^cumulative denials: sandbox=1 exec-integrity=0$")
    q.check_audit(5)
    q.execute("ls -l proof", PROOF)
    q.execute("ls -l proof-hard", r"^-rw-r----- 1003 200 6 proof-hard *$")
    q.execute("ls -l proof-link", r"^l--x-w--wx 1003 200 6 proof-link *$")
    q.execute("cat proof", r"^hello$")


def check_disk(path, security, *, persisted=False):
    with path.open("rb") as stream:
        disk = Xv6Image(stream)
        layout = (disk.magic, disk.inode_size, disk.bmapstart)
        expected = (0x10203042, 128, 125) if security else (0x10203041, 64, 112)
        if layout != expected:
            raise RuntimeError(f"layout {layout} != {expected}")
        print(f"PASS {path.name}: magic={disk.magic:#x} dinode={disk.inode_size} bitmap={disk.bmapstart}",
              flush=True)
        if not security:
            return
        root = disk.inode(1)
        if root.metadata != (0, 0, 0o755, bytes(58)):
            raise RuntimeError(f"unexpected root inode metadata {root.metadata}")
        names = {name: inum for _, inum, name in disk.root_entries(root, disk.file_blocks(root))}
        expected = {b"cat": (0, 0, 0o755), b"README": (0, 0, 0o644),
                    b"findtest.sh": (0, 0, 0o644), b"sixfive.txt": (0, 0, 0o644)}
        if persisted:
            expected.update({b"proof": (1003, 200, 0o640), b"proof-link": (1003, 200, 0o123),
                             b"meta-dir": (1001, 100, 0o755), b"reuse": (0, 0, 0o644)})
            if names[b"proof"] != names[b"proof-hard"]:
                raise RuntimeError("hard link metadata has a different inode")
        for name, (uid, gid, mode) in expected.items():
            inode = disk.inode(names[name])
            if inode.metadata != (uid, gid, mode, bytes(58)):
                raise RuntimeError(f"{name}: unexpected disk metadata {inode.metadata}")
            print(f"PASS disk /{name.decode()}: uid={uid} gid={gid} mode={mode:03o} reserved=0", flush=True)
        if persisted:
            inode = disk.inode(names[b"proof"])
            if disk.contents(inode, disk.file_blocks(inode)) != b"hello\n":
                raise RuntimeError("persisted contents differ")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cpus", type=int, default=4)
    parser.add_argument("--sched", default="mlfq")
    parser.add_argument("--superpages", type=int, default=1)
    parser.add_argument("--log-dir", type=Path, required=True)
    args = parser.parse_args()
    args.log_dir.mkdir(parents=True, exist_ok=True)
    legacy, enhanced = disk_image(0), disk_image(1)
    build(args, 0, "kernel/kernel", legacy)
    legacy_hash = sha256_file(legacy)
    ls_binary = Path("user/_ls")
    legacy_ls_hash = sha256_file(ls_binary)
    print(f"SHA256 before {legacy} {legacy_hash}", flush=True)
    check_disk(legacy, 0)
    with guest(args, "legacy-first", 0, legacy) as q:
        boot(q, 0)
        q.execute("ls README", r"^README +2 \d+ \d+$")

    build(args, 1, "kernel/kernel", enhanced)
    enhanced_hash = sha256_file(enhanced)
    if sha256_file(ls_binary) == legacy_ls_hash:
        raise RuntimeError("enhanced ls was not rebuilt")
    check_disk(enhanced, 1)
    with guest(args, "enhanced-rejects-legacy", 1, legacy) as q:
        reject(q)
    with tempfile.TemporaryDirectory(prefix="xv6-metadata-") as tmp:
        writable = Path(tmp) / "writable.img"
        shutil.copyfile(enhanced, writable)
        with guest(args, "metadata-first", 1, writable, writable=True) as q:
            first_boot(q)
        check_disk(writable, 1, persisted=True)
        with guest(args, "metadata-reboot", 1, writable, writable=True) as q:
            boot(q, 1)
            q.execute("whoami", r"^uid=0 gid=0$")
            q.execute("ls -l proof", PROOF)
            q.execute("ls -l proof-hard", r"^-rw-r----- 1003 200 6 proof-hard *$")
            q.execute("cat proof", r"^hello$")
        check_disk(writable, 1, persisted=True)

    # Match the existing filesystem grader's single-core setup for bigfile.
    with guest(args, "bigfile-enhanced", 1, enhanced, cpus=1) as q:
        boot(q, 1)
        bigfile(q)
    build(args, 0, "kernel/kernel", ls_binary)
    if sha256_file(ls_binary) != legacy_ls_hash:
        raise RuntimeError("legacy ls was not restored after switching SECURITY back to 0")
    print("PASS warm SECURITY switch rebuilt ls for each stat ABI", flush=True)
    with guest(args, "legacy-rejects-enhanced", 0, enhanced) as q:
        reject(q)
    with guest(args, "legacy-restored", 0, legacy) as q:
        boot(q, 0)
        q.execute("ls README", r"^README +2 \d+ \d+$")
    with guest(args, "bigfile-legacy", 0, legacy, cpus=1) as q:
        boot(q, 0)
        bigfile(q)
    if sha256_file(legacy) != legacy_hash or sha256_file(enhanced) != enhanced_hash:
        raise RuntimeError("a base image changed")
    print(f"SHA256 after  {legacy} {legacy_hash}", flush=True)
    print("ALL METADATA TESTS PASSED", flush=True)


if __name__ == "__main__":
    main()
