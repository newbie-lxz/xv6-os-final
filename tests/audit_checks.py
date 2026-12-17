"""Check audit queries, overwrite accounting and the original console summary."""

import argparse
from pathlib import Path
import re
import subprocess

from integration import Qemu, disk_image, make_guest_command

RECORD = re.compile(
    r"^seq=(\d+) tick=(\d+) pid=(\d+) uid=(\d+) name=(\S+) "
    r"syscall=(\w+)\((\d+)\) reason=(\S+)$",
    re.MULTILINE,
)


def stats(q, total, kept, sandbox_total, exec_total, sandbox_kept, exec_kept,
          file_total=0, process_total=0, file_kept=0, process_kept=0):
    if (sandbox_total + exec_total + file_total + process_total != total or
            sandbox_kept + exec_kept + file_kept + process_kept != kept):
        raise ValueError("inconsistent expected totals")
    q.execute("secstat", fr"^audit totals: total={total} kept={kept} overwritten={total-kept}$",
              fr"^cumulative denials: sandbox={sandbox_total} exec-integrity={exec_total}$",
              fr"^retained denials: sandbox={sandbox_kept} exec-integrity={exec_kept}$",
              fr"^access totals: file={file_total} process={process_total}$",
              fr"^access retained: file={file_kept} process={process_kept}$")


def probe(q, command, mode):
    output = q.execute(command, r"^audit probe pid=\d+$", fr"^AUDIT CASE PASSED {mode}$",
                       forbidden=(r"^auditcheck: FAIL",))
    return int(re.search(r"^audit probe pid=(\d+)$", output, re.MULTILINE)[1])


def read_events(q, first, last):
    output = q.execute("auditlog", fr"^seq={first} ", fr"^seq={last} ",
                       forbidden=(r"^auditlog:",), timeout=60)
    events = RECORD.findall(output)
    seqs = [int(event[0]) for event in events]
    if seqs != list(range(first, last + 1)):
        raise RuntimeError(f"unexpected audit window: {seqs}")
    return events


def event_identity(event, pid, uid, name, syscall, number, reason):
    expected = (str(pid), str(uid), name, syscall, str(number), reason)
    if event[2:] != expected:
        raise RuntimeError(f"event {event} did not match {expected}")


def enhanced(q):
    boot = q.expect(b"\n$ ", 60)
    if "boot integrity: passed " not in boot or "init: starting sh" not in boot:
        raise RuntimeError(boot)
    q.execute("auditlog", r"^auditlog: no events$")
    stats(q, 0, 0, 0, 0, 0, 0)
    q.execute("auditcheck empty", r"^AUDIT CASE PASSED empty$")
    q.check_audit(0)

    sandbox_pid = probe(q, "runas 1001 100 sandbox 32768 - auditcheck open", "open")
    q.execute("ln auditcheck audit-probe", forbidden=(r"^ln:",))
    q.execute("echo modified > cat")
    exec_pid = probe(q, "runas 1002 100 audit-probe exec", "exec")
    events = read_events(q, 1, 2)
    event_identity(events[0], sandbox_pid, 1001, "auditcheck", "open", 15, "sandbox")
    event_identity(events[1], exec_pid, 1002, "audit-probe", "exec", 7, "exec-integrity")

    q.execute("runas 1001 100 auditlog", r"^auditlog: administrator required \(UID 0\)$",
              forbidden=(r"^seq=",))
    q.execute("runas 1001 100 secstat", r"^secstat: administrator required \(UID 0\)$",
              forbidden=(r"^audit totals:",))
    q.execute("runas 1001 100 auditcheck unprivileged", r"^AUDIT CASE PASSED unprivileged$")
    q.execute("auditcheck pointers", r"^AUDIT CASE PASSED pointers$")
    query_mask = (1 << 51) | (1 << 52)
    q.execute(f"sandbox {query_mask} - auditcheck masked", r"^AUDIT CASE PASSED masked$")
    stats(q, 2, 2, 1, 1, 1, 1)

    q.execute("auditcheck flood", r"^AUDIT CASE PASSED flood$", timeout=60)
    last_pid = probe(q, "runas 1003 200 audit-probe exec", "exec")
    q.execute("auditcheck wrapped", r"^AUDIT CASE PASSED wrapped$")
    stats(q, 131, 128, 129, 2, 127, 1)
    events = read_events(q, 4, 131)
    for event in events[:-1]:
        pid = int(event[2])
        if pid <= 0:
            raise RuntimeError(event)
        event_identity(event, pid, 0, "auditcheck", "open", 15, "sandbox")
    event_identity(events[-1], last_pid, 1003, "audit-probe", "exec", 7, "exec-integrity")
    q.check_audit(131)
    stats(q, 131, 128, 129, 2, 127, 1)

    # Append one file denial, two UID denials and a masked kill to the full ring.
    q.execute("chmod 600 README", forbidden=(r"chmod:",))
    file_pid = probe(q, "runas 1001 100 auditcheck file", "file")
    stats(q, 132, 128, 129, 2, 126, 1, 1, 0, 1, 0)
    q.execute("killauthtest", r"^ALL KILL AUTH TESTS PASSED$", forbidden=("FAIL",))
    stats(q, 135, 128, 130, 2, 124, 1, 1, 2, 1, 2)
    events = read_events(q, 8, 135)
    event_identity(events[-4], file_pid, 1001, "auditcheck", "open", 15, "file-access")
    for event in events[-3:-1]:
        event_identity(event, int(event[2]), 1001, "killauthtest", "kill", 6, "process-access")
    event_identity(events[-1], int(events[-1][2]), 0, "killauthtest", "kill", 6, "sandbox")
    q.check_audit(135)
    print("PASS mixed total=135 sandbox=130 exec=2 file=1 process=2")
    print("PASS mixed kept=128 sandbox=124 exec=1 file=1 process=2")
    # All prior events expire, but four-way cumulative statistics must survive.
    q.execute("auditcheck flood", r"^AUDIT CASE PASSED flood$", timeout=60)
    stats(q, 263, 128, 258, 2, 128, 0, 1, 2, 0, 0)
    q.check_audit(263)
    print("PASS after wrap total=263 kept=128 overwritten=135")


def legacy(q):
    boot = q.expect(b"\n$ ", 60)
    if "init: starting sh" not in boot or "security: sandbox audit enabled" in boot:
        raise RuntimeError(boot)
    q.execute("ls auditlog secstat", r"^ls: cannot open auditlog$", r"^ls: cannot open secstat$")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cpus", type=int, default=4)
    parser.add_argument("--sched", default="mlfq")
    parser.add_argument("--superpages", type=int, default=1)
    parser.add_argument("--log-dir", type=Path, required=True)
    args = parser.parse_args()
    args.log_dir.mkdir(parents=True, exist_ok=True)
    for security, checks in ((1, enhanced), (0, legacy)):
        image = disk_image(security)
        subprocess.run(make_guest_command(args.cpus, args.superpages, args.sched, security, "audit")
                       + ["kernel/kernel", image], check=True)
        with (args.log_dir / f"security-{security}-serial.log").open("wb") as serial:
            q = Qemu(args.cpus, args.superpages, serial, args.sched, security, "audit", image)
            try:
                checks(q)
            finally:
                q.close()
    print("ALL AUDIT TESTS PASSED", flush=True)


if __name__ == "__main__":
    main()
