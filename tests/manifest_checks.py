"""Compare the linked kernel manifest with independent host references."""

from pathlib import Path
import subprocess
import sys
import tempfile


HEADING = "Trusted Manifest Self Test"


def trusted_entries():
    entries = []
    for line in Path("conf/trusted.list").read_text().splitlines():
        fields = line.partition("#")[0].split()
        if fields:
            entries.append(fields)

    return sorted(entries)


def check_kernel_manifest(boot):
    entries = trusted_entries()
    expected = [f"manifest: count={len(entries)}"]
    for name, phase in entries:
        elf = Path(f"user/_{name}")
        digest = subprocess.check_output(["sha256sum", "--", elf], text=True).split()[0]
        expected.append(
            f"manifest: /{name} size={elf.stat().st_size} boot={int(phase == 'boot')} sha256={digest}"
        )
    expected.extend(("[PASS] Exact lookup and unknown paths", "[PASS] Index bounds"))

    _, heading, rest = boot.partition(HEADING + "\n")
    actual = rest.splitlines()[:len(expected)]
    if not heading or actual != expected:
        raise RuntimeError(f"kernel manifest mismatch\nExpected: {expected}\nActual: {actual}\n{boot}")
    print(heading + "\n".join(actual), flush=True)
    print("[PASS] Linked records match ELF sizes, phases and sha256sum", flush=True)


def check_generator_errors():
    root = Path.cwd()
    with tempfile.TemporaryDirectory(prefix="xv6-manifest-") as directory:
        work = Path(directory)
        (work / "user").mkdir()
        (work / "user/_invalid").write_bytes(b"\x7fELF")
        config = work / "trusted.list"
        output = work / "_manifest_entries.inc"
        original = b"previous successful output\n"
        command = [
            sys.executable, "-B", root / "tools/genmanifest.py",
            "--config", config, "--fs-header", root / "kernel/fs.h", "--output", output,
            "--", "user/_missing", "user/_invalid",
        ]
        cases = (
            ("# no entries\n", "empty manifest"),
            ("missing\n", "expected a filename and phase"),
            ("a/b boot\n", "invalid root filename"),
            (".. exec\n", "invalid root filename"),
            (f"{'x' * 256} boot\n", "exceeds DIRSIZ"),
            ("missing invalid\n", "invalid phase"),
            ("missing exec\nmissing boot\n", "duplicate filename"),
            ("other boot\n", "absent from UPROGS"),
            ("missing boot\n", "user/_missing"),
            ("invalid exec\n", "expected a RISC-V ELF64 executable"),
        )
        for contents, diagnostic in cases:
            config.write_text(contents)
            output.write_bytes(original)
            result = subprocess.run(command, cwd=work, capture_output=True, text=True)
            if result.returncode == 0 or diagnostic not in result.stderr:
                raise RuntimeError(f"invalid input accepted or misdiagnosed: {contents!r}\n{result.stderr}")
            if output.read_bytes() != original or list(work.glob(output.name + ".*")):
                raise RuntimeError(f"failed generator modified or staged output: {contents!r}")

        output.unlink()
        result = subprocess.run(command, cwd=work, capture_output=True, text=True)
        if result.returncode == 0 or list(work.glob(output.name + "*")):
            raise RuntimeError("failed generator created an output on an empty build")

    print(f"[PASS] Rejected {len(cases)} invalid inputs and preserved output on failure", flush=True)
