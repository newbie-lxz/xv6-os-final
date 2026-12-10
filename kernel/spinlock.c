// Mutual exclusion spin locks.

#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "riscv.h"
#include "proc.h"
#include "defs.h"

void
initlock(struct spinlock *lk, char *name)
{
  lk->name = name;
  lk->locked = 0;
  lk->failed = 0;
  lk->cpu = 0;
}

// Acquire the lock.
// Loops (spins) until the lock is acquired.
void
acquire(struct spinlock *lk)
{
  push_off(); // disable interrupts to avoid deadlock.
  if(holding(lk))
    panic("acquire");

  // On RISC-V, sync_lock_test_and_set turns into an atomic swap:
  //   a5 = 1
  //   s1 = &lk->locked
  //   amoswap.w.aq a5, a5, (s1)
  while(__sync_lock_test_and_set(&lk->locked, 1) != 0){
    __atomic_fetch_add(&lk->failed, 1, __ATOMIC_RELAXED);
    // Wait with reads to avoid invalidating the owner's cache line.
    while(__atomic_load_n(&lk->locked, __ATOMIC_RELAXED))
      ;
  }

  // Tell the C compiler and the processor to not move loads or stores
  // past this point, to ensure that the critical section's memory
  // references happen strictly after the lock is acquired.
  // On RISC-V, this emits a fence instruction.
  __sync_synchronize();

  // Record info about lock acquisition for holding() and debugging.
  lk->cpu = mycpu();
}

// Release the lock.
void
release(struct spinlock *lk)
{
  if(!holding(lk))
    panic("release");

  lk->cpu = 0;

  // Tell the C compiler and the CPU to not move loads or stores
  // past this point, to ensure that all the stores in the critical
  // section are visible to other CPUs before the lock is released,
  // and that loads in the critical section occur strictly before
  // the lock is released.
  // On RISC-V, this emits a fence instruction.
  __sync_synchronize();

  // Release the lock, equivalent to lk->locked = 0.
  // This code doesn't use a C assignment, since the C standard
  // implies that an assignment might be implemented with
  // multiple store instructions.
  // On RISC-V, sync_lock_release turns into an atomic swap:
  //   s1 = &lk->locked
  //   amoswap.w zero, zero, (s1)
  __sync_lock_release(&lk->locked);

  pop_off();
}

// Check whether this cpu is holding the lock.
// Interrupts must be off.
int
holding(struct spinlock *lk)
{
  int r;
  r = (lk->locked && lk->cpu == mycpu());
  return r;
}

// push_off/pop_off are like intr_off()/intr_on() except that they are matched:
// it takes two pop_off()s to undo two push_off()s.  Also, if interrupts
// are initially off, then push_off, pop_off leaves them off.

void
push_off(void)
{
  int old = intr_get();

  // disable interrupts to prevent an involuntary context
  // switch while using mycpu().
  intr_off();

  if(mycpu()->noff == 0)
    mycpu()->intena = old;
  mycpu()->noff += 1;
}

void
pop_off(void)
{
  struct cpu *c = mycpu();
  if(intr_get())
    panic("pop_off - interruptible");
  if(c->noff < 1)
    panic("pop_off");
  c->noff -= 1;
  if(c->noff == 0 && c->intena)
    intr_on();
}

#define RW_ACTIVE (1UL << 32)
#define RW_WAITING (1UL << 33)
#define RW_READERS (RW_ACTIVE - 1)
#define RW_WRITERS (~RW_READERS)

void
initrwlock(struct rwspinlock *lk)
{
  lk->state = 0;
}

void
read_acquire(struct rwspinlock *lk)
{
  push_off();
  for(;;){
    while(__atomic_load_n(&lk->state, __ATOMIC_RELAXED) & RW_WRITERS)
      ;
    uint64 old = __atomic_fetch_add(&lk->state, 1, __ATOMIC_ACQUIRE);
    if((old & RW_WRITERS) == 0)
      return;
    __atomic_fetch_sub(&lk->state, 1, __ATOMIC_RELEASE);
  }
}

void
read_release(struct rwspinlock *lk)
{
  __atomic_fetch_sub(&lk->state, 1, __ATOMIC_RELEASE);
  pop_off();
}

void
write_acquire(struct rwspinlock *lk)
{
  push_off();
  __atomic_fetch_add(&lk->state, RW_WAITING, __ATOMIC_RELAXED);
  for(;;){
    uint64 old = __atomic_load_n(&lk->state, __ATOMIC_RELAXED);
    if((old & (RW_READERS | RW_ACTIVE)) == 0 &&
       __atomic_compare_exchange_n(&lk->state, &old, (old - RW_WAITING) | RW_ACTIVE,
                                   0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
      return;
  }
}

void
write_release(struct rwspinlock *lk)
{
  __atomic_fetch_and(&lk->state, ~RW_ACTIVE, __ATOMIC_RELEASE);
  pop_off();
}
