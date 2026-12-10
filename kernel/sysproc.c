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
  if(n > 0 && addr + n > USYSCALL)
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
