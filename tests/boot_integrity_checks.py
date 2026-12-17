"""Boot the normal security kernel against isolated startup integrity fixtures."""

import argparse
import re
import subprocess
import tempfile
from pathlib import Path

from integration import Qemu, disk_image, make_guest_command
from integrity_checks import patch_image, sha256_file
from manifest_checks import trusted_entries


PREFIX = "boot integrity: "
PANIC = b"panic: boot integrity check failed"
GROUP = "boot-integrity"


def run_case(args, name, image, checks, *, halt=False):
    print(f"=== {name} ===", flush=True)
    with (args.log_dir / f"{name}.log").open("wb") as logfile:
        qemu = Qemu(args.cpus, args.superpages, logfile, args.sched, 1, GROUP, image)
        try:
            if halt:
                output = qemu.expect_halt(PANIC, 60)
            else:
                output = qemu.expect(b"\n$ ", 60)
        finally:
            qemu.close()

    lines = output.splitlines()
    observed = [line for line in lines if line.startswith(PREFIX)]
    expected = [PREFIX + check for check in checks]
    if "xv6 kernel is booting" not in output or observed != expected:
        raise RuntimeError(f"{name}: expected {expected}\n{output}")
    if halt:
        if (output.count("panic:") != 1 or PANIC.decode() not in lines
                or lines.index(observed[-1]) >= lines.index(PANIC.decode())
                or re.search(r"^(?:init:|\$ )", output, re.MULTILINE)):
            raise RuntimeError(f"{name}: invalid shutdown sequence\n{output}")
        print("\n".join(observed + [PANIC.decode()]), flush=True)
        print("[PASS] Halted before init and shell", flush=True)
    else:
        if ("init: starting sh" not in lines
                or lines.index(observed[-1]) >= lines.index("init: starting sh")):
            raise RuntimeError(f"{name}: invalid startup sequence\n{output}")
        for hart in range(1, args.cpus):
            if f"hart {hart} starting" not in lines:
                raise RuntimeError(f"{name}: hart {hart} did not start\n{output}")
        print("\n".join(observed + ["init: starting sh"]), flush=True)
        print("[PASS] Entered shell", flush=True)


def run_image_tests(args, boot, original, kernel_checksums):
    passed = [f"/{name} ok" for name in boot] + [f"passed {len(boot)}"]
    run_case(args, "normal", original, passed)
    fixtures = (
        ("init-changed", "init", False),
        ("sh-changed", "sh", False),
        ("sh-missing", "sh", True),
        ("cat-changed", "cat", False),
    )
    for label, name, missing in fixtures:
        checks = passed
        halt = name in boot
        if halt:
            reason = "missing-file" if missing else "digest-mismatch"
            checks = [f"/{path} ok" for path in boot[:boot.index(name)]]
            checks.append(f"/{name} failed ({reason})")
        with tempfile.TemporaryDirectory(prefix="xv6-boot-integrity-") as directory:
            image = Path(directory) / "fixture.img"
            print(f"Fixture {label}", flush=True)
            patch_image(original, image, name, missing=missing)
            fixture_digest = sha256_file(image)
            run_case(args, label, image, checks, halt=halt)
            if sha256_file(image) != fixture_digest:
                raise RuntimeError(f"{label}: QEMU changed the fixture")
        for path, digest in kernel_checksums.items():
            if sha256_file(path) != digest:
                raise RuntimeError(f"{label}: {path} changed during testing")
    run_case(args, "restored", original, passed)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cpus", type=int, choices=range(1, 9), default=4)
    parser.add_argument("--superpages", type=int, choices=(0, 1), default=1)
    parser.add_argument("--sched", choices=("mlfq", "classes"), default="mlfq")
    parser.add_argument("--log-dir", type=Path, required=True)
    parser.add_argument("--config-failure", choices=("missing-init", "exec-sh"),
                        help="verify a prepared invalid trusted.list in an isolated source tree")
    args = parser.parse_args()
    args.log_dir.mkdir(parents=True, exist_ok=True)

    phases = dict(trusted_entries())
    kernel = Path("kernel/kernel")
    manifest = Path("kernel/_manifest_entries.inc")
    original = disk_image(1)
    subprocess.run(make_guest_command(args.cpus, args.superpages, args.sched, 1, GROUP)
                   + [kernel, original], check=True)
    checksums = {path: sha256_file(path) for path in (kernel, manifest, original)}
    for path, digest in checksums.items():
        print(f"SHA256 before {path} {digest}", flush=True)

    if args.config_failure == "missing-init" and "init" not in phases and phases.get("sh") == "boot":
        run_case(args, "config-missing-init", original, ["/init failed (config-missing-record)"], halt=True)
    elif args.config_failure == "exec-sh" and phases.get("init") == "boot" and phases.get("sh") == "exec":
        run_case(args, "config-exec-sh", original, ["/sh failed (config-not-boot)"], halt=True)
    elif args.config_failure or any(phases.get(name) != "boot" for name in ("init", "sh")):
        raise RuntimeError("trusted.list does not match the expected boot configuration")
    else:
        boot = [name for name, phase in phases.items() if phase == "boot"]
        run_image_tests(args, boot, original, {path: checksums[path] for path in (kernel, manifest)})

    for path, digest in checksums.items():
        after = sha256_file(path)
        print(f"SHA256 after  {path} {after}", flush=True)
        if after != digest:
            raise RuntimeError(f"{path} changed during the boot integrity test")
    print("ALL BOOT INTEGRITY TESTS PASSED", flush=True)


if __name__ == "__main__":
    main()
