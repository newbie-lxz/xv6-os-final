#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "schedinfo.h"
#include "fs.h"
#include "sleeplock.h"
#include "file.h"
#include "fcntl.h"
#if SECURITY
#include "boot_integrity.h"
#include "audit.h"
#endif
#if INTEGRITY_SELFTEST
void integrity_selftest(void);
#endif
#ifdef SCHED_CLASSES
#include "schedclass.h"
#endif

struct cpu cpus[NCPU];

struct proc proc[NPROC];

struct proc *initproc;

int nextpid = 1;
struct spinlock pid_lock;

extern void forkret(void);
static void freeproc(struct proc *p);
static void make_runnable(struct proc *p);
static uint online_harts;

#ifndef SCHED_CLASSES

// Process state is protected by p->lock. The queue lock protects links
// and FIFO order. A scheduler releases it before taking a proc lock.
static struct {
  struct spinlock lock;
  struct proc *head[MLFQ_LEVELS];
  struct proc *tail[MLFQ_LEVELS];
  uint epoch;
} ready;
static const int quantum[MLFQ_LEVELS] = { 2, 4, 8 };
#endif

extern char trampoline[]; // trampoline.S

// helps ensure that wakeups of wait()ing
// parents are not lost. helps obey the
// memory model when using p->parent.
// must be acquired before any p->lock.
struct spinlock wait_lock;

// Allocate a page for each process's kernel stack.
// Map it high in memory, followed by an invalid
// guard page.
void
proc_mapstacks(pagetable_t kpgtbl)
{
  struct proc *p;
  
  for(p = proc; p < &proc[NPROC]; p++) {
    char *pa = kalloc();
    if(pa == 0)
      panic("kalloc");
    uint64 va = KSTACK((int) (p - proc));
    kvmmap(kpgtbl, va, (uint64)pa, PGSIZE, PTE_R | PTE_W);
  }
}

// initialize the proc table.
void
procinit(void)
{
  struct proc *p;
  
  initlock(&pid_lock, "nextpid");
  initlock(&wait_lock, "wait_lock");
#ifdef SCHED_CLASSES
  schedclass_init();
#else
  initlock(&ready.lock, "runqueue");
#endif
  for(p = proc; p < &proc[NPROC]; p++) {
      initlock(&p->lock, "proc");
      p->state = UNUSED;
      p->kstack = KSTACK((int) (p - proc));
  }
}

// Must be called with interrupts disabled,
// to prevent race with process being moved
// to a different CPU.
int
cpuid()
{
  int id = r_tp();
  return id;
}

// Return this CPU's cpu struct.
// Interrupts must be disabled.
struct cpu*
mycpu(void)
{
  int id = cpuid();
  struct cpu *c = &cpus[id];
  return c;
}

// Return the current struct proc *, or zero if none.
struct proc*
myproc(void)
{
  push_off();
  struct cpu *c = mycpu();
  struct proc *p = c->proc;
  pop_off();
  return p;
}

int
allocpid()
{
  int pid;
  
  acquire(&pid_lock);
  pid = nextpid;
  nextpid = nextpid + 1;
  release(&pid_lock);

  return pid;
}

// Look in the process table for an UNUSED proc.
// If found, initialize state required to run in the kernel,
// and return with p->lock held.
// If there are no free procs, or a memory allocation fails, return 0.
static struct proc*
allocproc(void)
{
  struct proc *p;

  for(p = proc; p < &proc[NPROC]; p++) {
    acquire(&p->lock);
    if(p->state == UNUSED) {
      goto found;
    } else {
      release(&p->lock);
    }
  }
  return 0;

found:
  p->pid = allocpid();
  p->state = USED;
  p->priority = 0;
  p->slice_used = 0;
  p->pincpu = -1;
  memset(p->vmas, 0, sizeof(p->vmas));
  p->mmap_hint = USYSCALL;
#ifdef SCHED_CLASSES
  p->vruntime = 0;
#else
  p->ready_epoch = __atomic_load_n(&ready.epoch, __ATOMIC_RELAXED);
#endif
  p->sched_boosts = 0;
  memset(p->sched_ticks, 0, sizeof(p->sched_ticks));
#if SECURITY
  p->uid = p->gid = 0;
  p->audit_pending = AUDIT_NONE;
  p->sandbox_readonly = 0;
#endif
  p->trace_mask = 0;
  p->sandbox_mask = 0;
  p->sandbox_path[0] = 0;
  p->alarm_interval = p->alarm_elapsed = p->alarm_active = 0;

  // Allocate a trapframe page.
  if((p->trapframe = (struct trapframe *)kalloc()) == 0){
    freeproc(p);
    release(&p->lock);
    return 0;
  }

  if((p->shared = kalloc()) == 0){
    freeproc(p);
    release(&p->lock);
    return 0;
  }
  memset(p->shared, 0, PGSIZE);
  p->shared->pid = p->pid;

  // An empty user page table.
  p->pagetable = proc_pagetable(p);
  if(p->pagetable == 0){
    freeproc(p);
    release(&p->lock);
    return 0;
  }

  // Set up new context to start executing at forkret,
  // which returns to user space.
  memset(&p->context, 0, sizeof(p->context));
  p->context.ra = (uint64)forkret;
  p->context.sp = p->kstack + PGSIZE;

  return p;
}

// free a proc structure and the data hanging from it,
// including user pages.
// p->lock must be held.
static void
freeproc(struct proc *p)
{
  if(p->trapframe)
    kfree((void*)p->trapframe);
  p->trapframe = 0;
  if(p->pagetable)
    proc_freepagetable(p->pagetable, p->sz);
  p->pagetable = 0;
  if(p->shared)
    kfree(p->shared);
  p->shared = 0;
  p->sz = 0;
  p->pid = 0;
  p->parent = 0;
  p->name[0] = 0;
  p->chan = 0;
  p->killed = 0;
  p->xstate = 0;
#if SECURITY
  p->uid = p->gid = 0;
  p->audit_pending = AUDIT_NONE;
  p->sandbox_readonly = 0;
#endif
  p->state = UNUSED;
}

// Create a user page table for a given process, with no user memory,
// but with trampoline and trapframe pages.
pagetable_t
proc_pagetable(struct proc *p)
{
  pagetable_t pagetable;

  // An empty page table.
  pagetable = uvmcreate();
  if(pagetable == 0)
    return 0;

  // map the trampoline code (for system call return)
  // at the highest user virtual address.
  // only the supervisor uses it, on the way
  // to/from user space, so not PTE_U.
  if(mappages(pagetable, TRAMPOLINE, PGSIZE,
              (uint64)trampoline, PTE_R | PTE_X) < 0){
    uvmfree(pagetable, 0);
    return 0;
  }

  // map the trapframe page just below the trampoline page, for
  // trampoline.S.
  if(mappages(pagetable, TRAPFRAME, PGSIZE,
              (uint64)(p->trapframe), PTE_R | PTE_W) < 0){
    uvmunmap(pagetable, TRAMPOLINE, 1, 0);
    uvmfree(pagetable, 0);
    return 0;
  }

  if(mappages(pagetable, USYSCALL, PGSIZE, (uint64)p->shared, PTE_R | PTE_U) < 0){
    uvmunmap(pagetable, TRAMPOLINE, 1, 0);
    uvmunmap(pagetable, TRAPFRAME, 1, 0);
    uvmfree(pagetable, 0);
    return 0;
  }

  return pagetable;
}

// Free a process's page table, and free the
// physical memory it refers to.
void
proc_freepagetable(pagetable_t pagetable, uint64 sz)
{
  uvmunmap(pagetable, TRAMPOLINE, 1, 0);
  uvmunmap(pagetable, TRAPFRAME, 1, 0);
  uvmunmap(pagetable, USYSCALL, 1, 0);
  uvmfree(pagetable, sz);
}

// Set up first user process.
void
userinit(void)
{
  struct proc *p;

  p = allocproc();
  initproc = p;
  
  p->cwd = namei("/");

  make_runnable(p);

  release(&p->lock);
}

// Shrink user memory by n bytes.
// Return 0 on success, -1 on failure.
int
growproc(int n)
{
  uint64 sz;
  struct proc *p = myproc();

  sz = p->sz;
  if(n > 0){
    if((sz = uvmalloc(p->pagetable, sz, sz + n, PTE_W)) == 0) {
      return -1;
    }
  } else if(n < 0){
    sz = uvmdealloc(p->pagetable, sz, sz + n);
  }
  p->sz = sz;
  return 0;
}

// uvmcopy covers only [0, sz). VMA pages live above the heap.
// Share resident pages, using the existing COW handler for private writes.
// Leave absent pages lazy and defer filedup until every mapping succeeds.
static int
vma_fork(struct proc *p, struct proc *np)
{
  for(int i = 0; i < NVMA; i++){
    struct vma *v = &p->vmas[i];
    if(!v->used)
      continue;
    for(uint64 a = v->addr; a < v->addr + v->len; a += PGSIZE){
      pte_t *pte = walk(p->pagetable, a, 0);
      if(!pte || !(*pte & PTE_V))
        continue;
      uint64 pa = PTE2PA(*pte);
      uint flags = PTE_FLAGS(*pte);
      if(v->flags == MAP_PRIVATE && (flags & PTE_W)){
        flags = (flags & ~PTE_W) | PTE_COW;
        *pte = PA2PTE(pa) | flags;
      }
      if(mappages(np->pagetable, a, PGSIZE, pa, flags) < 0){
        // No file references have been duplicated yet. Parent COW pages
        // with one reference regain write access on the next write.
        for(int j = 0; j <= i; j++){
          struct vma *old = &p->vmas[j];
          if(old->used)
            uvmunmap(np->pagetable, old->addr, old->len / PGSIZE, 1);
        }
        sfence_vma();
        return -1;
      }
      kref(pa);
    }
  }
  sfence_vma();
  return 0;
}

// Create a new process, copying the parent.
// Sets up child kernel stack to return as if from fork() system call.
int
kfork(void)
{
  int i, pid;
  struct proc *np;
  struct proc *p = myproc();

  // Allocate process.
  if((np = allocproc()) == 0){
    return -1;
  }

  // Copy user memory from parent to child.
  if(uvmcopy(p->pagetable, np->pagetable, p->sz) < 0){
    freeproc(np);
    release(&np->lock);
    return -1;
  }
  np->sz = p->sz;
  if(vma_fork(p, np) < 0){
    freeproc(np);
    release(&np->lock);
    return -1;
  }
  for(i = 0; i < NVMA; i++){
    if(p->vmas[i].used){
      np->vmas[i] = p->vmas[i];
      filedup(np->vmas[i].file);
    }
  }
  np->mmap_hint = p->mmap_hint;
#if SECURITY
  np->uid = p->uid;
  np->gid = p->gid;
  np->sandbox_readonly = p->sandbox_readonly;
#endif
  np->trace_mask = p->trace_mask;
  np->sandbox_mask = p->sandbox_mask;
  safestrcpy(np->sandbox_path, p->sandbox_path, sizeof(np->sandbox_path));
  np->sandbox_dev = p->sandbox_dev;
  np->sandbox_inum = p->sandbox_inum;
  // A fork from an alarm handler must still be able to return from it.
  np->alarm_interval = p->alarm_interval;
  np->alarm_elapsed = p->alarm_elapsed;
  np->alarm_active = p->alarm_active;
  np->alarm_handler = p->alarm_handler;
  if(p->alarm_active)
    np->alarm_saved = p->alarm_saved;

  // copy saved user registers.
  *(np->trapframe) = *(p->trapframe);

  // Cause fork to return 0 in the child.
  np->trapframe->a0 = 0;

  // increment reference counts on open file descriptors.
  for(i = 0; i < NOFILE; i++)
    if(p->ofile[i])
      np->ofile[i] = filedup(p->ofile[i]);
  np->cwd = idup(p->cwd);

  safestrcpy(np->name, p->name, sizeof(p->name));

  pid = np->pid;

  release(&np->lock);

  acquire(&wait_lock);
  np->parent = p;
  release(&wait_lock);

  acquire(&np->lock);
  make_runnable(np);
  release(&np->lock);

  return pid;
}

// Pass p's abandoned children to init.
// Caller must hold wait_lock.
void
reparent(struct proc *p)
{
  struct proc *pp;

  for(pp = proc; pp < &proc[NPROC]; pp++){
    if(pp->parent == p){
      pp->parent = initproc;
      wakeup(initproc);
    }
  }
}

// Tear down every mmap region of p: write back dirty pages of shared
// mappings, unmap the pages, and drop the file references. Called from
// exit and exec.
void
vma_clear(struct proc *p)
{
  for(int i = 0; i < NVMA; i++){
    struct vma *v = &p->vmas[i];
    if(!v->used)
      continue;
    if(v->flags & MAP_SHARED)
      vmwriteback(p->pagetable, v->addr, v->len, v->offset, v->file->ip);
    uvmunmap(p->pagetable, v->addr, v->len / PGSIZE, 1);
    fileclose(v->file);
    v->used = 0;
  }
  p->mmap_hint = USYSCALL;
}

// Exit the current process.  Does not return.
// An exited process remains in the zombie state
// until its parent calls wait().
void
kexit(int status)
{
  struct proc *p = myproc();

  if(p == initproc)
    panic("init exiting");

#ifdef LAB_NET
  net_exit(p->pid);
#endif

  vma_clear(p);

  // Close all open files.
  for(int fd = 0; fd < NOFILE; fd++){
    if(p->ofile[fd]){
      struct file *f = p->ofile[fd];
      fileclose(f);
      p->ofile[fd] = 0;
    }
  }

  begin_op();
  iput(p->cwd);
  end_op();
  p->cwd = 0;

  acquire(&wait_lock);

  // Give any children to init.
  reparent(p);

  // Parent might be sleeping in wait().
  wakeup(p->parent);
  
  acquire(&p->lock);

  p->xstate = status;
  p->state = ZOMBIE;

  release(&wait_lock);

  // Jump into the scheduler, never to return.
  sched();
  panic("zombie exit");
}

// Wait for a child process to exit and return its pid.
// Return -1 if this process has no children.
int
kwait(uint64 addr)
{
  struct proc *pp;
  int havekids, pid;
  struct proc *p = myproc();

  acquire(&wait_lock);

  for(;;){
    // Scan through table looking for exited children.
    havekids = 0;
    for(pp = proc; pp < &proc[NPROC]; pp++){
      if(pp->parent == p){
        // make sure the child isn't still in exit() or swtch().
        acquire(&pp->lock);

        havekids = 1;
        if(pp->state == ZOMBIE){
          // Found one.
          pid = pp->pid;
          if(addr != 0 && copyout(p->pagetable, addr, (char *)&pp->xstate,
                                  sizeof(pp->xstate)) < 0) {
            release(&pp->lock);
            release(&wait_lock);
            return -1;
          }
          freeproc(pp);
          release(&pp->lock);
          release(&wait_lock);
          return pid;
        }
        release(&pp->lock);
      }
    }

    // No point waiting if we don't have any children.
    if(!havekids || killed(p)){
      release(&wait_lock);
      return -1;
    }
    
    // Wait for a child to exit.
    sleep(p, &wait_lock);  //DOC: wait-sleep
  }
}

#ifdef SCHED_CLASSES
// A running process is requeued only after its CPU time has been charged.
static void
make_runnable(struct proc *p)
{
  int running = p->state == RUNNING;
  p->state = RUNNABLE;
  if(!running)
    schedclass_enqueue(p);
}

// The common clock calls this hook in both modes. Only MLFQ boosts.
void
schedboost(void)
{
}
#else
static void
apply_boost(struct proc *p, uint epoch)
{
  if(p->ready_epoch != epoch){
    p->ready_epoch = epoch;
    p->priority = 0;
    p->slice_used = 0;
    p->sched_boosts++;
  }
}

static void
make_runnable(struct proc *p)
{
  p->state = RUNNABLE;
  acquire(&ready.lock);
  apply_boost(p, ready.epoch);
  int q = p->priority;
  p->ready_next = 0;
  if(ready.tail[q])
    ready.tail[q]->ready_next = p;
  else
    ready.head[q] = p;
  ready.tail[q] = p;
  release(&ready.lock);
}

void
schedboost(void)
{
  acquire(&ready.lock);
  __atomic_add_fetch(&ready.epoch, 1, __ATOMIC_RELAXED);
  for(int q = 1; q < MLFQ_LEVELS; q++){
    if(!ready.head[q])
      continue;
    if(ready.tail[0])
      ready.tail[0]->ready_next = ready.head[q];
    else
      ready.head[0] = ready.head[q];
    ready.tail[0] = ready.tail[q];
    ready.head[q] = ready.tail[q] = 0;
  }
  release(&ready.lock);
}

static struct proc *
dequeue(int cpu)
{
  acquire(&ready.lock);
  for(int q = 0; q < MLFQ_LEVELS; q++){
    struct proc *prev = 0;
    for(struct proc *p = ready.head[q]; p; prev = p, p = p->ready_next){
      if(p->pincpu >= 0 && p->pincpu != cpu)
        continue;
      if(prev)
        prev->ready_next = p->ready_next;
      else
        ready.head[q] = p->ready_next;
      if(ready.tail[q] == p)
        ready.tail[q] = prev;
      release(&ready.lock);
      return p;
    }
  }
  release(&ready.lock);
  return 0;
}
#endif

// All harts share the run queues. A dequeued process is owned by the
// local scheduler and cannot be dispatched by another hart.
void
scheduler(void)
{
  int cpu = cpuid();
  struct cpu *c = mycpu();
  __atomic_fetch_or(&online_harts, 1U << cpu, __ATOMIC_RELEASE);

  c->proc = 0;
  for(;;){
    intr_on();
    intr_off();

#ifdef SCHED_CLASSES
    struct proc *p = schedclass_pick(cpu);
    if(!p) // The CPU's idle task just returned.
      continue;
    acquire(&p->lock);
    uint64 start = r_time();
#else
    struct proc *p = dequeue(cpu);
    if(!p){
      asm volatile("wfi");
      continue;
    }
    acquire(&p->lock);
    apply_boost(p, __atomic_load_n(&ready.epoch, __ATOMIC_RELAXED));
#endif
    p->state = RUNNING;
    c->proc = p;
    swtch(&c->context, &p->context);
    c->proc = 0;
#ifdef SCHED_CLASSES
    schedclass_finish(p, cpu, r_time() - start);
#endif
    release(&p->lock);
  }
}

void
schedtick(void)
{
  struct proc *p = myproc();
  acquire(&p->lock);
#ifdef SCHED_CLASSES
  p->sched_ticks[p->priority]++;
  int preempt = schedclass_tick(p);
#else
  // MLFQ preserves accumulated time across sleeps and priority preemption.
  apply_boost(p, __atomic_load_n(&ready.epoch, __ATOMIC_RELAXED));
  int q = p->priority;
  p->sched_ticks[q]++;
  int preempt = ++p->slice_used >= quantum[q];
  if(preempt){
    if(q + 1 < MLFQ_LEVELS)
      p->priority++;
    p->slice_used = 0;
  } else if(q > 0) {
    acquire(&ready.lock);
    for(int i = 0; i < q && !preempt; i++)
      for(struct proc *pending = ready.head[i]; pending; pending = pending->ready_next)
        if(pending->pincpu < 0 || pending->pincpu == cpuid()){
          preempt = 1;
          break;
        }
    release(&ready.lock);
  }
#endif
  if(preempt){
    make_runnable(p);
    sched();
  }
  release(&p->lock);
}

// Switch to scheduler.  Must hold only p->lock
// and have changed proc->state. Saves and restores
// intena because intena is a property of this
// kernel thread, not this CPU. It should
// be proc->intena and proc->noff, but that would
// break in the few places where a lock is held but
// there's no process.
void
sched(void)
{
  int intena;
  struct proc *p = myproc();

  if(!holding(&p->lock))
    panic("sched p->lock");
  if(mycpu()->noff != 1)
    panic("sched locks");
  if(p->state == RUNNING)
    panic("sched RUNNING");
  if(intr_get())
    panic("sched interruptible");

  intena = mycpu()->intena;
  swtch(&p->context, &mycpu()->context);
  mycpu()->intena = intena;
}

// Give up the CPU for one scheduling round.
void
yield(void)
{
  struct proc *p = myproc();
  acquire(&p->lock);
  make_runnable(p);
  sched();
  release(&p->lock);
}

// A fork child's very first scheduling by scheduler()
// will swtch to forkret.
void
forkret(void)
{
  extern char userret[];
  static int first = 1;
  struct proc *p = myproc();

  // Still holding p->lock from scheduler.
  release(&p->lock);

  if (first) {
    // File system initialization must be run in the context of a
    // regular process (e.g., because it calls sleep), and thus cannot
    // be run from main().
    fsinit(ROOTDEV);
#if SECURITY
    if(boot_integrity_check() != 0)
      panic("boot integrity check failed");
#endif
#if INTEGRITY_SELFTEST
    integrity_selftest();
#endif

    first = 0;
    // ensure other cores see first=0.
    __sync_synchronize();

    // We can invoke kexec() now that file system is initialized.
    // Put the return value (argc) of kexec into a0.
    p->trapframe->a0 = kexec("/init", (char *[]){ "/init", 0 });
    if (p->trapframe->a0 == -1) {
      panic("exec");
    }
  }

  // return to user space, mimicing usertrap()'s return.
  prepare_return();
  uint64 satp = MAKE_SATP(p->pagetable);
  uint64 trampoline_userret = TRAMPOLINE + (userret - trampoline);
  ((void (*)(uint64))trampoline_userret)(satp);
}

// Sleep on channel chan, releasing condition lock lk.
// Re-acquires lk when awakened.
void
sleep(void *chan, struct spinlock *lk)
{
  struct proc *p = myproc();
  
  // Must acquire p->lock in order to
  // change p->state and then call sched.
  // Once we hold p->lock, we can be
  // guaranteed that we won't miss any wakeup
  // (wakeup locks p->lock),
  // so it's okay to release lk.

  acquire(&p->lock);  //DOC: sleeplock1
  release(lk);

  // Go to sleep.
  p->chan = chan;
  p->state = SLEEPING;

  sched();

  // Tidy up.
  p->chan = 0;

  // Reacquire original lock.
  release(&p->lock);
  acquire(lk);
}

// Wake up all processes sleeping on channel chan.
// Caller should hold the condition lock.
void
wakeup(void *chan)
{
  struct proc *p;

  for(p = proc; p < &proc[NPROC]; p++) {
    if(p != myproc()){
      acquire(&p->lock);
      if(p->state == SLEEPING && p->chan == chan) {
        make_runnable(p);
      }
      release(&p->lock);
    }
  }
}

// Kill the process with the given pid.
// The victim won't exit until it tries to return
// to user space (see usertrap() in trap.c).
int
kkill(int pid)
{
  struct proc *p;
#if SECURITY
  // Unused process slots have pid 0, which is never a valid target.
  if(pid <= 0)
    return -1;
  struct proc *caller = myproc();
#endif

  for(p = proc; p < &proc[NPROC]; p++){
    acquire(&p->lock);
    if(p->pid == pid){
#if SECURITY
      // UID authorization, decided while holding the target's lock.
      // UID 0 may kill any process; otherwise only a same-UID target is
      // permitted (a non-zero caller can never match a UID-0 target, so
      // ordinary users are denied against admin processes as well).
      // sys_dropidentity updates uid/gid under p->lock, which makes this
      // read of p->uid consistent with a concurrent identity change. The
      // caller's uid is stable: it is myproc(), which cannot concurrently
      // run dropidentity on itself while executing this syscall.
      if(caller->uid != 0 && caller->uid != p->uid){
        release(&p->lock);
        audit_mark(AUDIT_PROCESS_ACCESS);
        return -1;
      }
#endif
      p->killed = 1;
      if(p->state == SLEEPING){
        // Wake process from sleep().
        make_runnable(p);
      }
      release(&p->lock);
      return 0;
    }
    release(&p->lock);
  }
  return -1;
}

void
setkilled(struct proc *p)
{
  acquire(&p->lock);
  p->killed = 1;
  release(&p->lock);
}

int
killed(struct proc *p)
{
  int k;
  
  acquire(&p->lock);
  k = p->killed;
  release(&p->lock);
  return k;
}

// Copy to either a user address, or kernel address,
// depending on usr_dst.
// Returns 0 on success, -1 on error.
int
either_copyout(int user_dst, uint64 dst, void *src, uint64 len)
{
  struct proc *p = myproc();
  if(user_dst){
    return copyout(p->pagetable, dst, src, len);
  } else {
    memmove((char *)dst, src, len);
    return 0;
  }
}

// Copy from either a user address, or kernel address,
// depending on usr_src.
// Returns 0 on success, -1 on error.
int
either_copyin(void *dst, int user_src, uint64 src, uint64 len)
{
  struct proc *p = myproc();
  if(user_src){
    return copyin(p->pagetable, dst, src, len);
  } else {
    memmove(dst, (char*)src, len);
    return 0;
  }
}

// Print a process listing to console.  For debugging.
// Runs when user types ^P on console.
// No lock to avoid wedging a stuck machine further.
void
procdump(void)
{
  static char *states[] = {
  [UNUSED]    "unused",
  [USED]      "used",
  [SLEEPING]  "sleep ",
  [RUNNABLE]  "runble",
  [RUNNING]   "run   ",
  [ZOMBIE]    "zombie"
  };
  struct proc *p;
  char *state;

  printf("\n");
  for(p = proc; p < &proc[NPROC]; p++){
    if(p->state == UNUSED)
      continue;
    if(p->state >= 0 && p->state < NELEM(states) && states[p->state])
      state = states[p->state];
    else
      state = "???";
    printf("%d %s %s", p->pid, state, p->name);
    printf("\n");
  }
}

int
proccount(void)
{
  int n = 0;
  for(struct proc *p = proc; p < &proc[NPROC]; p++){
    acquire(&p->lock);
    n += p->state != UNUSED;
    release(&p->lock);
  }
  return n;
}

uint64
sys_cpupin(void)
{
  int cpu;
  argint(0, &cpu);
  uint online = __atomic_load_n(&online_harts, __ATOMIC_ACQUIRE);
  if(cpu < -1 || cpu >= NCPU || (cpu >= 0 && !(online & (1U << cpu))))
    return -1;

  struct proc *p = myproc();
  acquire(&p->lock);
  p->pincpu = cpu;
  if(cpu >= 0 && cpu != cpuid()){
    make_runnable(p);
    sched();
  }
  release(&p->lock);
  return 0;
}

uint64
sys_setpriority(void)
{
  int level;
  argint(0, &level);
  if(level < 0 || level >= MLFQ_LEVELS)
    return -1;
  struct proc *p = myproc();
  acquire(&p->lock);
#ifndef SCHED_CLASSES
  apply_boost(p, __atomic_load_n(&ready.epoch, __ATOMIC_RELAXED));
#endif
  p->priority = level;
  p->slice_used = 0;
  make_runnable(p);
  sched();
  release(&p->lock);
  return 0;
}

uint64
sys_schedinfo(void)
{
  uint64 dst;
  argaddr(0, &dst);
  struct proc *p = myproc();
  struct schedinfo info;
  acquire(&p->lock);
  info.level = p->priority;
  info.cpu = cpuid();
  info.boosts = p->sched_boosts;
  memmove(info.ticks, p->sched_ticks, sizeof(info.ticks));
  release(&p->lock);
  return copyout(p->pagetable, dst, (char*)&info, sizeof(info));
}
