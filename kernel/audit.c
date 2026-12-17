#include "types.h"
#include "param.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "audit.h"
#include "integrity.h"
#include "syscall.h"

static struct {
  struct spinlock lock;
  uint64 total;
  uint64 counts[AUDIT_REASON_COUNT];
  struct audit_event events[AUDIT_CAPACITY];
} audit;

void
audit_init(void)
{
  initlock(&audit.lock, "audit");
  printf("security: sandbox audit enabled, capacity %d\n", AUDIT_CAPACITY);
}

// Only the current process writes its pending reason. No audit lock here:
// permission checks can run under an inode lock or inside a transaction.
void
audit_mark(enum audit_reason reason)
{
  struct proc *p = myproc();
  if(p->audit_pending == AUDIT_NONE)
    p->audit_pending = reason;
}

// Called once at syscall return, after releasing resource locks.
void
audit_publish(int syscall, int result)
{
  struct proc *p = myproc();
  enum audit_reason reason = p->audit_pending;
  p->audit_pending = AUDIT_NONE;
  // Never nest the time lock and audit lock. Sequence, not tick, defines
  // publication order when different CPUs record events concurrently.
  read_acquire(&tickslock);
  uint now = ticks;
  read_release(&tickslock);

  struct audit_event event = {
    .tick = now, .pid = p->pid, .uid = p->uid,
    .syscall = syscall, .result = result, .reason = reason, .reserved = 0,
  };
  safestrcpy(event.name, p->name, sizeof(event.name));
  acquire(&audit.lock);
  event.seq = ++audit.total;
  event.cpu = cpuid();
  audit.events[(event.seq - 1) % AUDIT_CAPACITY] = event;
  audit.counts[reason]++;
  release(&audit.lock);
}

// Copy one published event into kernel memory. Reject stale and future
// sequence numbers, including when an overwrite races the reader.
int
audit_snapshot(uint64 seq, struct audit_event *out)
{
  if(seq == 0)
    return -1;
  acquire(&audit.lock);
  struct audit_event *event = &audit.events[(seq - 1) % AUDIT_CAPACITY];
  int found = event->seq == seq;
  if(found)
    *out = *event;
  release(&audit.lock);
  return found ? 0 : -1;
}

uint64
sys_auditstat(void)
{
  struct proc *p = myproc();
  if(p->uid != 0)
    return AUDIT_DENIED;
  uint64 dst;
  argaddr(0, &dst);

  struct audit_stats stats = {0};
  acquire(&audit.lock);
  stats.total = audit.total;
  stats.kept = stats.total < AUDIT_CAPACITY ? stats.total : AUDIT_CAPACITY;
  stats.overwritten = stats.total - stats.kept;
  stats.sandbox_total = audit.counts[AUDIT_SANDBOX];
  stats.exec_total = audit.counts[AUDIT_EXEC_INTEGRITY];
  stats.file_total = audit.counts[AUDIT_FILE_ACCESS];
  stats.process_total = audit.counts[AUDIT_PROCESS_ACCESS];
  for(uint64 i = 0; i < stats.kept; i++){
    switch(audit.events[(stats.overwritten + i) % AUDIT_CAPACITY].reason){
    case AUDIT_SANDBOX: stats.sandbox_kept++; break;
    case AUDIT_EXEC_INTEGRITY: stats.exec_kept++; break;
    case AUDIT_FILE_ACCESS: stats.file_kept++; break;
    case AUDIT_PROCESS_ACCESS: stats.process_kept++; break;
    }
  }
  release(&audit.lock);
  return copyout(p->pagetable, dst, (char *)&stats, sizeof(stats));
}

// Ctrl-P diagnostics: show counts only. Writers can advance the window
// during this scan, so distinguish an expired snapshot from a bad record.
void
audit_summary(void)
{
  acquire(&audit.lock);
  uint64 total = audit.total;
  release(&audit.lock);
  uint kept = total < AUDIT_CAPACITY ? total : AUDIT_CAPACITY;
  uint cpus = 0, exec_denied = 0;
  const char *state = 0;
  for(uint i = 0; i < kept; i++){
    struct audit_event event;
    if(audit_snapshot(total - kept + 1 + i, &event) < 0){
      state = "STALE";
      break;
    }
    if(event.pid <= 0 || event.cpu < 0 || event.cpu >= NCPU ||
       event.syscall <= 0 || event.reason <= AUDIT_NONE || event.reason >= AUDIT_REASON_COUNT ||
       (event.reason == AUDIT_EXEC_INTEGRITY && event.syscall != SYS_exec) ||
       (event.reason == AUDIT_PROCESS_ACCESS && event.syscall != SYS_kill) ||
       (event.result != -1 && !(event.reason == AUDIT_FILE_ACCESS &&
         event.syscall == SYS_verify &&
         (event.result == INTEGRITY_ACCESS_DENIED || event.result == INTEGRITY_MISSING)))){
      state = "INVALID";
      break;
    }
    if(event.reason == AUDIT_EXEC_INTEGRITY)
      exec_denied++;
    cpus |= 1U << event.cpu;
  }
  if(exec_denied && !state)
    printf("audit exec: integrity-denied=%d (retained)\n", exec_denied);
  printf("audit: total=%lu kept=%d overwritten=%lu cpus=0x%x state=%s\n",
         total, kept, total - kept, cpus, state ? state : "OK");
}
