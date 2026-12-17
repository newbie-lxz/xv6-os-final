#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "syscall.h"
#include "defs.h"
#if SECURITY
#include "audit.h"
#endif
#include "sleeplock.h"
#include "fs.h"
#include "file.h"

// Fetch the uint64 at addr from the current process.
int
fetchaddr(uint64 addr, uint64 *ip)
{
  struct proc *p = myproc();
  if(addr >= p->sz || addr+sizeof(uint64) > p->sz) // both tests needed, in case of overflow
    return -1;
  if(copyin(p->pagetable, (char *)ip, addr, sizeof(*ip)) != 0)
    return -1;
  return 0;
}

// Fetch the nul-terminated string at addr from the current process.
// Returns length of string, not including nul, or -1 for error.
int
fetchstr(uint64 addr, char *buf, int max)
{
  struct proc *p = myproc();
  if(copyinstr(p->pagetable, buf, addr, max) < 0)
    return -1;
  return strlen(buf);
}

static uint64
argraw(int n)
{
  struct proc *p = myproc();
  switch (n) {
  case 0:
    return p->trapframe->a0;
  case 1:
    return p->trapframe->a1;
  case 2:
    return p->trapframe->a2;
  case 3:
    return p->trapframe->a3;
  case 4:
    return p->trapframe->a4;
  case 5:
    return p->trapframe->a5;
  }
  panic("argraw");
  return -1;
}

// Fetch the nth 32-bit system call argument.
void
argint(int n, int *ip)
{
  *ip = argraw(n);
}

// Retrieve an argument as a pointer.
// Doesn't check for legality, since
// copyin/copyout will do that.
void
argaddr(int n, uint64 *ip)
{
  *ip = argraw(n);
}

// Fetch the nth word-sized system call argument as a null-terminated string.
// Copies into buf, at most max.
// Returns string length if OK (including nul), -1 if error.
int
argstr(int n, char *buf, int max)
{
  uint64 addr;
  argaddr(n, &addr);
  return fetchstr(addr, buf, max);
}

// Prototypes for the functions that handle system calls.
extern uint64 sys_fork(void);
extern uint64 sys_exit(void);
extern uint64 sys_wait(void);
extern uint64 sys_pipe(void);
extern uint64 sys_read(void);
extern uint64 sys_kill(void);
extern uint64 sys_exec(void);
extern uint64 sys_fstat(void);
extern uint64 sys_chdir(void);
extern uint64 sys_dup(void);
extern uint64 sys_getpid(void);
extern uint64 sys_sbrk(void);
extern uint64 sys_pause(void);
extern uint64 sys_uptime(void);
extern uint64 sys_open(void);
extern uint64 sys_write(void);
extern uint64 sys_mknod(void);
extern uint64 sys_unlink(void);
extern uint64 sys_link(void);
extern uint64 sys_mkdir(void);
extern uint64 sys_close(void);

extern uint64 sys_trace(void);
extern uint64 sys_interpose(void);
extern uint64 sys_sigalarm(void);
extern uint64 sys_sigreturn(void);
extern uint64 sys_symlink(void);
#ifdef LAB_NET
extern uint64 sys_bind(void);
extern uint64 sys_unbind(void);
extern uint64 sys_send(void);
extern uint64 sys_recv(void);
#endif
extern uint64 sys_pgpte(void);
extern uint64 sys_kpgtbl(void);
extern uint64 sys_rwlktest(void);
extern uint64 sys_cpupin(void);
extern uint64 sys_sysinfo(void);
extern uint64 sys_pgaccess(void);
extern uint64 sys_vmprint(void);
extern uint64 sys_backtrace(void);
extern uint64 sys_statistics(void);
extern uint64 sys_schedinfo(void);
extern uint64 sys_setpriority(void);
extern uint64 sys_mmap(void);
extern uint64 sys_munmap(void);
#if SECURITY
extern uint64 sys_verify(void);
extern uint64 sys_getidentity(void);
extern uint64 sys_dropidentity(void);
extern uint64 sys_chmod(void);
extern uint64 sys_chown(void);
extern uint64 sys_pathstat(void);
extern uint64 sys_setsandbox(void);
static uint64 sys_auditread(void);
extern uint64 sys_auditstat(void);
#endif

// An array mapping syscall numbers from syscall.h
// to the function that handles the system call.
static uint64 (*syscalls[])(void) = {
[SYS_fork]    sys_fork,
[SYS_exit]    sys_exit,
[SYS_wait]    sys_wait,
[SYS_pipe]    sys_pipe,
[SYS_read]    sys_read,
[SYS_kill]    sys_kill,
[SYS_exec]    sys_exec,
[SYS_fstat]   sys_fstat,
[SYS_chdir]   sys_chdir,
[SYS_dup]     sys_dup,
[SYS_getpid]  sys_getpid,
[SYS_sbrk]    sys_sbrk,
[SYS_pause]   sys_pause,
[SYS_uptime]  sys_uptime,
[SYS_open]    sys_open,
[SYS_write]   sys_write,
[SYS_mknod]   sys_mknod,
[SYS_unlink]  sys_unlink,
[SYS_link]    sys_link,
[SYS_mkdir]   sys_mkdir,
[SYS_close]   sys_close,
[SYS_trace] sys_trace,
[SYS_interpose] sys_interpose,
[SYS_sigalarm] sys_sigalarm,
[SYS_sigreturn] sys_sigreturn,
[SYS_symlink] sys_symlink,
#ifdef LAB_NET
[SYS_bind] sys_bind,
[SYS_unbind] sys_unbind,
[SYS_send] sys_send,
[SYS_recv] sys_recv,
#endif
[SYS_pgpte] sys_pgpte,
[SYS_kpgtbl] sys_kpgtbl,
[SYS_rwlktest] sys_rwlktest,
[SYS_cpupin] sys_cpupin,
[SYS_sysinfo] sys_sysinfo,
[SYS_pgaccess] sys_pgaccess,
[SYS_vmprint] sys_vmprint,
[SYS_backtrace] sys_backtrace,
[SYS_statistics] sys_statistics,
[SYS_schedinfo] sys_schedinfo,
[SYS_setpriority] sys_setpriority,
[SYS_mmap] sys_mmap,
[SYS_munmap] sys_munmap,
#if SECURITY
[SYS_verify] sys_verify,
[SYS_getidentity] sys_getidentity,
[SYS_dropidentity] sys_dropidentity,
[SYS_chmod] sys_chmod,
[SYS_chown] sys_chown,
[SYS_pathstat] sys_pathstat,
[SYS_setsandbox] sys_setsandbox,
[SYS_auditread] sys_auditread,
[SYS_auditstat] sys_auditstat,
#endif
};

static const char *const names[] = {
  [SYS_fork] = "fork",
  [SYS_exit] = "exit",
  [SYS_wait] = "wait",
  [SYS_pipe] = "pipe",
  [SYS_read] = "read",
  [SYS_kill] = "kill",
  [SYS_exec] = "exec",
  [SYS_fstat] = "fstat",
  [SYS_chdir] = "chdir",
  [SYS_dup] = "dup",
  [SYS_getpid] = "getpid",
  [SYS_sbrk] = "sbrk",
  [SYS_pause] = "pause",
  [SYS_uptime] = "uptime",
  [SYS_open] = "open",
  [SYS_write] = "write",
  [SYS_mknod] = "mknod",
  [SYS_unlink] = "unlink",
  [SYS_link] = "link",
  [SYS_mkdir] = "mkdir",
  [SYS_close] = "close",
  [SYS_trace] = "trace",
  [SYS_interpose] = "interpose",
  [SYS_sigalarm] = "sigalarm",
  [SYS_sigreturn] = "sigreturn",
  [SYS_symlink] = "symlink",
#ifdef LAB_NET
  [SYS_bind] = "bind",
  [SYS_unbind] = "unbind",
  [SYS_send] = "send",
  [SYS_recv] = "recv",
#endif
  [SYS_pgpte] = "pgpte",
  [SYS_kpgtbl] = "kpgtbl",
  [SYS_rwlktest] = "rwlktest",
  [SYS_cpupin] = "cpupin",
  [SYS_sysinfo] = "sysinfo",
  [SYS_pgaccess] = "pgaccess",
  [SYS_vmprint] = "vmprint",
  [SYS_backtrace] = "backtrace",
  [SYS_statistics] = "statistics",
  [SYS_schedinfo] = "schedinfo",
  [SYS_setpriority] = "setpriority",
  [SYS_mmap] = "mmap",
  [SYS_munmap] = "munmap",
#if SECURITY
  [SYS_verify] = "verify",
  [SYS_getidentity] = "getidentity",
  [SYS_dropidentity] = "dropidentity",
  [SYS_chmod] = "chmod",
  [SYS_chown] = "chown",
  [SYS_pathstat] = "pathstat",
  [SYS_setsandbox] = "setsandbox",
  [SYS_auditread] = "auditread",
  [SYS_auditstat] = "auditstat",
#endif
};

#if SECURITY
static uint64
sys_auditread(void)
{
  struct proc *p = myproc();
  if(p->uid != 0)
    return AUDIT_DENIED;
  uint64 seq, dst;
  argaddr(0, &seq);
  argaddr(1, &dst);

  struct audit_entry entry = {0};
  if(audit_snapshot(seq, &entry.event) < 0)
    return -1;
  int num = entry.event.syscall;
  const char *name = num > 0 && num < NELEM(names) && names[num] ? names[num] : "unknown";
  safestrcpy(entry.syscall_name, name, sizeof(entry.syscall_name));
  return copyout(p->pagetable, dst, (char *)&entry, sizeof(entry));
}
#endif

void
syscall(void)
{
  int num;
  struct proc *p = myproc();

  num = p->trapframe->a7;
  if(num > 0 && num < NELEM(syscalls) && syscalls[num]) {
    // Use num to lookup the system call function for num, call it,
    // and store its return value in p->trapframe->a0
    uint64 bit = 1UL << num;
    int permitted = !(p->sandbox_mask & bit);

    // The optional exception applies to open/exec path arguments only.
    if(!permitted && p->sandbox_path[0] && (num == SYS_open || num == SYS_exec)){
      char path[MAXPATH];
      if(argstr(0, path, sizeof(path)) >= 0 &&
         strncmp(path, p->sandbox_path, MAXPATH) == 0 &&
         (path[0] == '/' || (p->cwd->dev == p->sandbox_dev &&
                            p->cwd->inum == p->sandbox_inum)))
        permitted = 1;
    }
#if SECURITY
    p->audit_pending = AUDIT_NONE;
#endif
    p->trapframe->a0 = permitted ? syscalls[num]() : -1;
#if SECURITY
    // Blocked audit queries must not generate more audit events.
    if(!permitted && num != SYS_auditread && num != SYS_auditstat)
      audit_mark(AUDIT_SANDBOX);
    if(p->audit_pending != AUDIT_NONE)
      audit_publish(num, (int)p->trapframe->a0);
#endif
    if(p->trace_mask & bit)
      printf("%d: syscall %s -> %ld\n", p->pid, names[num], (long)p->trapframe->a0);
  } else {
    printf("%d %s: unknown sys call %d\n",
            p->pid, p->name, num);
    p->trapframe->a0 = -1;
  }
}
