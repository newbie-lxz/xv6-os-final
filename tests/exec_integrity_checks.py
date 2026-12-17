"""Test normal and altered programs using one ordinary SECURITY=1 kernel."""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile

from integration import Qemu, disk_image, make_guest_command
from integrity_checks import patch_image, sha256_file


def check_events(q, count):
    q.qemu.stdin.write(b"\x10")
    q.qemu.stdin.flush()
    prefix = q.expect(b"audit: ", 5)
    summary = q.expect(b"\n", 5)
    if not re.fullmatch(fr"total={count} kept={count} overwritten=0 cpus=0x[0-9a-f]+ state=OK", summary):
        raise RuntimeError(summary)
    if count and f"audit exec: integrity-denied={count} (retained)" not in prefix:
        raise RuntimeError(prefix)
    print(f"PASS audit integrity-denied={count} state=OK")


def run(args, label, image):
    print(f"=== {label} ===", flush=True)
    with (args.log_dir / f"{label}.log").open("wb") as log:
        q = Qemu(args.cpus, args.superpages, log, args.sched, 1, "exec-integrity", image)
        try:
            boot = q.expect(b"\n$ ", 60)
            if "boot integrity: passed " not in boot or "init: starting sh" not in boot:
                raise RuntimeError(boot)

            def verify(path, status):
                q.execute("verify " + path, rf"^verify: {re.escape(path)} {status}$")
                print(f"verify: {path} {status}")

            def deny(path, reason):
                q.execute(path + " /sample", rf"^exec integrity: denied pid=\d+ reason={reason}$",
                          rf"^exec {re.escape(path)} failed$", forbidden=("^trusted-output$",))
                print(f"DENIED {path} {reason}")

            def setup(cmd):
                q.execute(cmd, forbidden=("failed", "cannot", "denied"))

            setup("echo trusted-output > sample")
            if label == "changed":
                verify("/cat", "digest-mismatch")
                check_events(q, 0)
                setup("mkdir sub")
                setup("ln cat sub/alias")
                setup("ln echo sub/cat")
                verify("sub/cat", "unlisted")
                q.execute("sub/cat unrelated", "^unrelated$")
                verify("sub/alias", "digest-mismatch")
                for path in ("cat", "/cat", "./cat", "//sub/../cat", "sub/alias"):
                    deny(path, "digest-mismatch")
                setup("cd sub")
                deny("../cat", "digest-mismatch")
                setup("cd /")
                check_events(q, 6)
                q.execute("echo still-running", "^still-running$")
            else:
                verify("/cat", "ok")
                q.execute("cat sample", "^trusted-output$")
                check_events(q, 0)
                if label == "normal":
                    verify("echo", "unlisted")
                    verify("absent", "missing-file")
                    verify("/", "not-regular-file")
                    setup("ln cat alias")
                    verify("alias", "ok")
                    q.execute("./alias sample", "^trusted-output$")
                    q.execute("trace 17592186044416 verify cat", r"syscall verify -> 0")
                    setup("ln -s cat sym")
                    verify("sym", "not-regular-file")
                    deny("sym", "not-regular-file")
                    setup("echo short > alias")
                    verify("cat", "size-mismatch")
                    deny("cat", "size-mismatch")
                    setup("rm cat")
                    setup("ln ls cat")
                    verify("cat", "conflicting-records")
                    deny("cat", "conflicting-records")
                    setup("rm cat")
                    setup("ln echo cat")
                    verify("cat", "size-mismatch")
                    deny("cat", "size-mismatch")
                    check_events(q, 4)
        finally:
            q.close()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--cpus", type=int, default=4)
    parser.add_argument("--superpages", type=int, default=1)
    parser.add_argument("--sched", default="mlfq")
    parser.add_argument("--log-dir", type=Path, required=True)
    args = parser.parse_args()
    args.log_dir.mkdir(exist_ok=True, parents=True)
    original = disk_image(1)
    files = [Path("kernel/kernel"), Path("kernel/_manifest_entries.inc"), original]
    subprocess.run(make_guest_command(args.cpus, args.superpages, args.sched, 1,
                                      "exec-integrity") + [files[0], original], check=True)
    before = [sha256_file(p) for p in files]
    with tempfile.TemporaryDirectory() as tmp:
        changed = Path(tmp) / "changed.img"
        patch_image(original, changed, "cat")
        digest = sha256_file(changed)
        for label, image in (("normal", original), ("changed", changed), ("restored", original)):
            run(args, label, image)
            if [sha256_file(p) for p in files] != before or sha256_file(changed) != digest:
                raise RuntimeError("kernel, manifest or image changed")
    print("ALL EXEC INTEGRITY TESTS PASSED")


if __name__ == "__main__":
    main()
