"""Exercise UID-based kill authorization and SECURITY=0 compatibility in QEMU."""

import argparse
from pathlib import Path
import subprocess

from integration import Qemu, disk_image, make_guest_command


def boot(args, security, serial):
    image = disk_image(security)
    print(f"=== SECURITY={security} {image} ===", flush=True)
    subprocess.run(make_guest_command(args.cpus, args.superpages, args.sched,
                                      security, "kill-auth")
                   + ["kernel/kernel", image], check=True)
    return Qemu(args.cpus, args.superpages, serial, args.sched, security,
                "kill-auth", image)


def enhanced(q):
    startup = q.expect(b"\n$ ", 60)
    if "boot integrity: passed " not in startup or "init: starting sh" not in startup:
        raise RuntimeError(startup)
    q.execute("killauthtest", r"^ALL KILL AUTH TESTS PASSED$",
              forbidden=(r"FAIL",), timeout=90)
    q.execute("secstat", "^access totals: file=0 process=2$",
              "^cumulative denials: sandbox=1 exec-integrity=0$")
    q.check_audit(3)


def legacy(q):
    startup = q.expect(b"\n$ ", 60)
    if "init: starting sh" not in startup or "security: sandbox audit enabled" in startup:
        raise RuntimeError(startup)
    q.execute("killauthtest", r"^ALL KILL COMPAT TESTS PASSED$",
              forbidden=(r"FAIL",), timeout=60)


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
    print("ALL KILL AUTH TESTS PASSED", flush=True)


if __name__ == "__main__":
    main()
