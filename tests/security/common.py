"""Shared helpers for isolated security builds and test logs."""
import hashlib
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import time


ROOT = Path(__file__).resolve().parents[2]
BUILD_ARGS = ("make", "CPUS=4", "SCHED=mlfq", "KERNEL_SUPERPAGES=1", "GRADE=integration")


def copy_sources(root, work, logs):
    files = subprocess.check_output(
        ["git", "ls-files", "-z", "--cached", "--others", "--exclude-standard", "--",
         "Makefile", "README", "conf", "kernel", "mkfs", "tests", "tools", "user"], cwd=root)
    commit = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=root, text=True).strip()
    manifest = {}
    for path in sorted(set(files.split(b"\0")) - {b""}):
        relative = Path(os.fsdecode(path))
        source = root / relative
        if source.name.endswith((".img", ".img.bk", ".img.tmp", ".qcow2")):
            continue
        if not source.exists() and not source.is_symlink():
            continue  # A tracked file deleted in the working tree is absent from the copy.
        if not source.resolve().is_relative_to(root) or not source.is_file():
            raise ValueError(f"invalid source file: {relative}")
        destination = work / relative
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, destination)
        manifest[relative.as_posix()] = hashlib.sha256(destination.read_bytes()).hexdigest()
    (logs / "source.json").write_text(json.dumps({"head": commit, "sha256": manifest}, indent=2) + "\n")


def run_case(result, work, logs, env):
    output = logs / f"{result['name']}.log"
    serial = logs / "serial" / result["name"]
    serial.mkdir(parents=True)
    test_results = work / "test-results"
    test_results.symlink_to(serial, target_is_directory=True)
    result["log"] = output.relative_to(logs).as_posix()
    result["serial"] = serial.relative_to(logs).as_posix()
    command = shlex.join(result["argv"])
    print(f"Running {result['name']}", flush=True)
    start = time.monotonic()
    try:
        with output.open("w") as log:
            print(f"$ {command}", file=log, flush=True)
            try:
                completed = subprocess.run(result["argv"], cwd=work, env=env,
                                           stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT)
                result["exit_code"] = completed.returncode
                result["status"] = "PASS" if completed.returncode == 0 else "FAIL"
            except OSError as error:
                result["status"] = "FAIL"
                print(f"Could not start command: {error}", file=log)
            except KeyboardInterrupt:
                result["status"] = "INTERRUPTED"
                raise
            finally:
                result["seconds"] = round(time.monotonic() - start, 3)
                print(f"\n{result['status']} exit={result['exit_code']} elapsed={result['seconds']:.3f}s",
                      file=log)
    finally:
        test_results.unlink()


def new_logs(prefix):
    folder = ROOT / "test-results"
    folder.mkdir(exist_ok=True)
    return Path(tempfile.mkdtemp(prefix=prefix, dir=folder))
