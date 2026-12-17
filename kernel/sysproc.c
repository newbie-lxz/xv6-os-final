#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "proc.h"
#include "vm.h"
#include "sleeplock.h"
#include "fs.h"
#include "file.h"
#include "sysinfo.h"
#if SECURITY
#include "sandbox.h"
#include "fcntl.h"
#include "syscall.h"
#endif

uint64
sys_exit(void)
{
  int n;
  argint(0, &n);
  kexit(n);
  return 0;  // not reached
}

uint64
sys_getpid(void)
{
  return myproc()->pid;
}

uint64
sys_fork(void)
{
  return kfork();
}

uint64
sys_wait(void)
{
  uint64 p;
  argaddr(0, &p);
  return kwait(p);
}

uint64
sys_sbrk(void)
{
  uint64 addr;
  int t;
  int n;

  argint(0, &n);
  argint(1, &t);
  addr = myproc()->sz;
  if(n > 0 && addr + n > myproc()->mmap_hint)
    return -1;
  // Preserve xv6's no-op behavior when a shrink would underflow.
  if(n < 0 && (uint64)-(long)n > addr)
    return addr;

  if(t == SBRK_EAGER || n < 0) {
    if(growproc(n) < 0) {
      return -1;
    }
  } else {
    // Lazily allocate memory for this process: increase its memory
    // size but don't allocate memory. If the processes uses the
    // memory, vmfault() will allocate it.
    if(addr + n < addr)
      return -1;
    myproc()->sz += n;
  }
  return addr;
}

uint64
sys_pause(void)
{
  int n;
  uint ticks0;

  argint(0, &n);
  if(n < 0)
    n = 0;
  acquire(&tickswaitlock);
  read_acquire(&tickslock);
  ticks0 = ticks;
  read_release(&tickslock);
  for(;;){
    read_acquire(&tickslock);
    uint elapsed = ticks - ticks0;
    read_release(&tickslock);
    if(elapsed >= n)
      break;
    if(killed(myproc())){
      release(&tickswaitlock);
      return -1;
    }
    sleep(&ticks, &tickswaitlock);
  }
  release(&tickswaitlock);
  return 0;
}

uint64
sys_kill(void)
{
  int pid;

  argint(0, &pid);
  return kkill(pid);
}

// return how many clock tick interrupts have occurred
// since start.
uint64
sys_uptime(void)
{
  uint xticks;

  read_acquire(&tickslock);
  xticks = ticks;
  read_release(&tickslock);
  return xticks;
}

uint64
sys_trace(void)
{
  argaddr(0, &myproc()->trace_mask);
  return 0;
}

uint64
sys_interpose(void)
{
  uint64 mask;
  char path[MAXPATH];
  struct proc *p = myproc();

  argaddr(0, &mask);
  if(argstr(1, path, sizeof(path)) < 0)
    return -1;

  // Restriction bits accumulate. A sandboxed process cannot add exceptions.
  if(p->sandbox_mask == 0 && mask && strncmp(path, "-", MAXPATH) != 0){
    safestrcpy(p->sandbox_path, path, sizeof(p->sandbox_path));
    p->sandbox_dev = p->cwd->dev;
    p->sandbox_inum = p->cwd->inum;
  }
  p->sandbox_mask |= mask;
  return 0;
}

#if SECURITY
uint64
sys_setsandbox(void)
{
  int policy;
  struct proc *p = myproc();
  argint(0, &policy);
  if(policy != SANDBOX_NOFORK && policy != SANDBOX_READONLY && policy != SANDBOX_RESTRICTED)
    return -1;

  // Do not report a read-only transition while a writable shared
  // mapping can still update its file without a write syscall.
  if(policy != SANDBOX_NOFORK){
    for(int i = 0; i < NVMA; i++){
      struct vma *v = &p->vmas[i];
      if(v->used && v->flags == MAP_SHARED && (v->prot & PROT_WRITE))
        return -1;
    }
  }
  if(policy != SANDBOX_READONLY)
    p->sandbox_mask |= 1UL << SYS_fork;
  if(policy != SANDBOX_NOFORK){
    p->sandbox_readonly = 1;
    p->sandbox_mask |= (1UL << SYS_unlink) | (1UL << SYS_mkdir) | (1UL << SYS_mknod) |
                       (1UL << SYS_link) | (1UL << SYS_symlink) |
                       (1UL << SYS_chmod) | (1UL << SYS_chown);
  }
  if(policy == SANDBOX_RESTRICTED)
    p->sandbox_mask |= 1UL << SYS_kill;
  return 0;
}
#endif

uint64
sys_sysinfo(void)
{
  struct sysinfo info = { .freemem = kfreemem(), .nproc = proccount() };
  uint64 dst;
  argaddr(0, &dst);
  return copyout(myproc()->pagetable, dst, (char*)&info, sizeof(info));
}

uint64
sys_sigalarm(void)
{
  int interval;
  uint64 handler;
  struct proc *p = myproc();

  argint(0, &interval);
  argaddr(1, &handler);
  if(interval < 0 || (interval && handler >= p->sz))
    return -1;
  p->alarm_interval = interval;
  p->alarm_handler = handler;
  p->alarm_elapsed = 0;
  return 0;
}

uint64
sys_sigreturn(void)
{
  struct proc *p = myproc();
  if(!p->alarm_active)
    return -1;
  *p->trapframe = p->alarm_saved;
  p->alarm_active = 0;
  // syscall() stores this value back into a0 after restoring the frame.
  return p->trapframe->a0;
}

uint64
sys_backtrace(void)
{
  extern char etext[];
  struct proc *p = myproc();
  uint64 fp;
  asm volatile("mv %0, s0" : "=r" (fp));

  printf("backtrace:\n");
  while(fp >= p->kstack + 16 && fp <= p->kstack + PGSIZE && (fp & 15) == 0){
    uint64 ra = *(uint64*)(fp - 8), parent = *(uint64*)(fp - 16);
    if(ra < KERNBASE || ra >= (uint64)etext)
      break;
    printf("%p\n", (void*)ra);
    if(parent <= fp)
      break;
    fp = parent;
  }
  return 0;
}

uint64
sys_statistics(void)
{
  return kalloccontention();
}

#if SECURITY
#include "identity.h"

uint64
sys_getidentity(void)
{
  uint64 dst;
  struct proc *p = myproc();
  struct identity identity = { .uid = p->uid, .gid = p->gid };
  argaddr(0, &dst);
  return copyout(p->pagetable, dst, (char *)&identity, sizeof(identity));
}

uint64
sys_dropidentity(void)
{
  int uid, gid;
  struct proc *p = myproc();
  argint(0, &uid);
  argint(1, &gid);
  // Identity is read across processes by kkill under the target's p->lock,
  // so the identity transition must also hold p->lock to keep the two
  // consistent. The process is RUNNING and does not already hold its lock.
  acquire(&p->lock);
  if(p->uid != 0 || uid < 1 || uid > 65534 || gid < 1 || gid > 65534){
    release(&p->lock);
    return -1;
  }
  p->uid = uid;
  p->gid = gid;
  release(&p->lock);
  return 0;
}
#endif
