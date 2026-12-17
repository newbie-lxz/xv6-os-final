"""Run five security suites, or all sixteen checks plus performance with --full."""
import argparse
import json
import os
from pathlib import Path
import tempfile

from common import BUILD_ARGS, ROOT, copy_sources, new_logs, run_case
from benchmark import measure


QUICK = ("grade-audit", "grade-access", "grade-exec-integrity", "grade-killauth", "grade-sandbox")
FULL = (
    ("grade-sha256", ("grade-sha256",)),
    ("grade-manifest", ("grade-manifest",)),
    ("grade-integrity", ("grade-integrity",)),
    ("grade-boot-integrity", ("grade-boot-integrity",)),
    ("grade-exec-integrity", ("grade-exec-integrity",)),
    ("grade-identity", ("grade-identity",)),
    ("grade-access", ("grade-access",)),
    ("grade-security", ("grade-security",)),
    ("smoke-security-1", ("grade", "SECURITY=1", "TEST_GROUPS=smoke")),
    ("usertests-security-1", ("grade", "SECURITY=1", "TEST_GROUPS=usertests")),
    ("grade-sandbox", ("grade-sandbox",)),
    ("grade-killauth", ("grade-killauth",)),
    ("grade-audit", ("grade-audit",)),
    ("smoke-security-0", ("grade", "SECURITY=0", "TEST_GROUPS=smoke")),
    ("metadata+bigfile", ("grade-metadata",)),
    ("usertests-security-0", ("grade", "SECURITY=0", "TEST_GROUPS=usertests")),
)


def save(logs, results):
    (logs / "results.json").write_text(json.dumps(results, indent=2) + "\n")
    lines = ["Security regression | 4 CPUs (bigfile: 1) | MLFQ | superpages on",
             "Test                     Result         Exit    Seconds"]
    for row in results:
        code = "-" if row["exit_code"] is None else str(row["exit_code"])
        elapsed = "-" if row["seconds"] is None else f"{row['seconds']:.2f}"
        lines.append(f"{row['name']:<25}{row['status']:<14}{code:>5}{elapsed:>11}")
    lines.append("  ".join(f"{s}={sum(r['status'] == s for r in results)}"
                           for s in ("PASS", "FAIL", "INTERRUPTED", "NOT RUN")))
    summary = "\n".join(lines) + "\n"
    (logs / "summary.log").write_text(summary)
    return summary


def regression(logs, env, full):
    cases = FULL if full else [(name, (name,)) for name in QUICK]
    results = [dict(name=name, argv=[*BUILD_ARGS, *args], status="NOT RUN",
                    seconds=None, exit_code=None, log=None, serial=None) for name, args in cases]
    try:
        with tempfile.TemporaryDirectory(prefix="xv6-security-") as tmp:
            work = Path(tmp)
            copy_sources(ROOT, work, logs)
            for row in results:
                run_case(row, work, logs, dict(env, TMPDIR=tmp))
                save(logs, results)
                if row["status"] == "FAIL":
                    print("Failed; see", logs / row["log"], flush=True)
    finally:
        print(save(logs, results), flush=True)
    return all(r["status"] == "PASS" for r in results)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--full", action="store_true", help="include both full usertests and benchmark")
    args = parser.parse_args()
    logs = new_logs("security-")
    print("Logs", logs, flush=True)
    env = dict(os.environ, PYTHONDONTWRITEBYTECODE="1")
    for key in ("MAKEFLAGS", "GNUMAKEFLAGS", "MFLAGS", "MAKEFILES", "MAKEOVERRIDES",
                "FS_IMAGE", "DISK_IMAGE", "QEMU_TEST_IMAGE", "QEMU_TEST_WRITABLE", "MKFS",
                "SHA256_SELFTEST", "MANIFEST_SELFTEST", "INTEGRITY_SELFTEST", "PYTHONOPTIMIZE"):
        env.pop(key, None)
    if not regression(logs, env, args.full):
        return 1
    if args.full:
        bench = logs / "benchmark"
        bench.mkdir()
        measure(bench)
        before = json.loads((logs / "source.json").read_text())
        after = json.loads((bench / "source.json").read_text())
        if before["sha256"] != after["sha256"]:
            raise RuntimeError("Source files changed between regression and benchmark")
        print("Regression and benchmark source hashes match")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
