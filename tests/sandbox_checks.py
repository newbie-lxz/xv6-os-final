"""Exercise the three srun policies and legacy sandbox in QEMU."""

import argparse
from pathlib import Path
import subprocess

from integration import Qemu, disk_image, make_guest_command


def boot(args, security, serial):
    image = disk_image(security)
    print(f"=== SECURITY={security} {image} ===", flush=True)
    subprocess.run(make_guest_command(args.cpus, args.superpages, args.sched, security, "sandbox")
                   + ["kernel/kernel", image], check=True)
    return Qemu(args.cpus, args.superpages, serial, args.sched, security, "sandbox", image)


def enhanced(q):
    startup = q.expect(b"\n$ ", 60)
    if "boot integrity: passed " not in startup or "init: starting sh" not in startup:
        raise RuntimeError(startup)
    q.execute("echo original > sbox-data")
    q.execute("ln -s sbox-data sbox-ref", forbidden=(r"^ln:",))
    q.execute("cat sbox-data", r"^original$")
    q.execute("srun nope echo UNEXPECTED", r"^usage: srun", forbidden=(r"^UNEXPECTED$",))
    q.check_audit(0)

    q.execute("srun nofork sandboxtest nofork", r"^fork denied$", r"^SANDBOX CASE PASSED nofork$")
    q.execute("cat sbox-nofork", r"^ok$")
    q.check_audit(1)

    q.execute("srun readonly cat sbox-ref", r"^original$")
    q.execute("srun readonly cat sbox-data | cat", r"^original$")
    q.execute("srun readonly sandboxtest readonly", r"^readonly mutations denied$",
              r"^console write allowed$", r"^pipe round trip allowed$",
              r"^child write-open denied after fork and exec$", r"^SANDBOX CASE PASSED readonly$")
    q.check_audit(15)  # Six opens, seven mutators, one open after fork and exec.

    q.execute("srun restricted sandboxtest restricted", r"^fork denied$", r"^kill denied$",
              r"^pipe round trip allowed$", r"^SANDBOX CASE PASSED restricted$")
    q.check_audit(18)
    q.execute("srun readonly srun nofork sandboxtest stacked",
              r"^stacked readonly and nofork enforced$", r"^SANDBOX CASE PASSED stacked$")
    q.check_audit(20)

    q.execute("srun readonly sandboxtest inherited >> sbox-data",
              r"^inherited and duplicated file descriptors denied$",
              r"^SANDBOX CASE PASSED inherited$")
    q.check_audit(22)
    q.execute("sandbox 32768 sbox-data srun readonly sandboxtest exception",
              r"^legacy open exception allows reading only$", r"^SANDBOX CASE PASSED exception$")
    q.check_audit(25)
    q.execute("sandbox 32768 sbox-ref cat sbox-ref",
              r"^cat: cannot open sbox-ref$", forbidden=(r"^original$",))
    q.check_audit(26)
    q.execute("srun readonly sandbox 32768 sbox-data cat sbox-data",
              r"^cat: cannot open sbox-data$", forbidden=(r"^original$",))
    q.check_audit(27)
    q.execute(f"sandbox {1 << 50} - srun readonly echo UNEXPECTED",
              r"^srun: cannot install policy$", forbidden=(r"^UNEXPECTED$",))
    q.check_audit(28)

    q.execute("sandboxtest verify", r"^file content and metadata unchanged$",
              r"^SANDBOX CASE PASSED verify$")
    q.execute("cat sbox-data", r"^original$")
    q.check_audit(28)


def legacy(q):
    startup = q.expect(b"\n$ ", 60)
    if "init: starting sh" not in startup or "security: sandbox audit enabled" in startup:
        raise RuntimeError(startup)
    q.execute("ls srun", r"^ls: cannot open srun$")
    q.execute("echo legacy > sbox-legacy")
    q.execute("sandbox 32768 sbox-legacy cat sbox-legacy", r"^legacy$")
    q.execute("sandbox 32768 - cat sbox-legacy", r"^cat: cannot open sbox-legacy$",
              forbidden=(r"^legacy$",))
    q.execute("echo writable > sbox-legacy")
    q.execute("cat sbox-legacy", r"^writable$")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cpus", type=int, default=4)
    parser.add_argument("--sched", default="mlfq")
    parser.add_argument("--superpages", type=int, default=1)
    parser.add_argument("--log-dir", type=Path, required=True)
    args = parser.parse_args()
    args.log_dir.mkdir(parents=True, exist_ok=True)
    for security, checks in ((1, enhanced), (0, legacy)):
        with (args.log_dir / f"security-{security}-serial.log").open("wb") as serial:
            q = boot(args, security, serial)
            try:
                checks(q)
            finally:
                q.close()
    print("ALL SANDBOX TESTS PASSED", flush=True)


if __name__ == "__main__":
    main()
