#include "types.h"
#include "param.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "schedclass.h"

struct sched_class {
  void (*enqueue)(struct proc *);
  struct proc *(*pick_next)(int);
  int (*tick)(struct proc *);
};

// Enqueue/finish take p->lock before rq.lock. Pick drops rq.lock before
// the caller acquires p->lock. No queue lock is held across swtch().
static struct {
  struct spinlock lock;
  struct proc *rt;
  struct proc *fair;
  struct proc *running_fair[NCPU];
  uint64 min_vruntime;
} rq;

// Both sorted queues skip tasks pinned to a different hart.
static struct proc **
eligible(struct proc **link, int cpu)
{
  while(*link && (*link)->pincpu >= 0 && (*link)->pincpu != cpu)
    link = &(*link)->ready_next;
  return link;
}

static struct proc *
take(struct proc **link)
{
  struct proc *p = *link;
  if(p){
    *link = p->ready_next;
    p->ready_next = 0;
  }
  return p;
}

static void
rt_enqueue(struct proc *p)
{
  struct proc **link = &rq.rt;
  // Insert after all equal priorities for FIFO round robin.
  while(*link && (*link)->priority >= p->priority)
    link = &(*link)->ready_next;
  p->ready_next = *link;
  *link = p;
}

static struct proc *
rt_pick(int cpu)
{
  return take(eligible(&rq.rt, cpu));
}

static int
rt_tick(struct proc *p)
{
  if(++p->slice_used >= RT_QUANTUM){
    p->slice_used = 0;
    return 1;
  }
  acquire(&rq.lock);
  struct proc *next = *eligible(&rq.rt, cpuid());
  int preempt = next && next->priority > p->priority;
  release(&rq.lock);
  return preempt;
}

// Equal-weight CFS. A sorted list suffices for xv6's small NPROC. New
// tasks and sleepers start no earlier than the current fairness floor.
static void
fair_enqueue(struct proc *p)
{
  if(p->vruntime < rq.min_vruntime)
    p->vruntime = rq.min_vruntime;
  struct proc **link = &rq.fair;
  while(*link && (*link)->vruntime <= p->vruntime)
    link = &(*link)->ready_next;
  p->ready_next = *link;
  *link = p;
}

static struct proc *
fair_pick(int cpu)
{
  struct proc *p = take(eligible(&rq.fair, cpu));
  rq.running_fair[cpu] = p;
  return p;
}

static int
fair_tick(struct proc *p)
{
  // Re-evaluate RT first, then the least-served Fair task on every tick.
  return 1;
}

// Kernel-only tasks, one per CPU. They never enter the process table or
// the ready lists, and c->proc stays null while waiting for an interrupt.
static struct proc idle[NCPU];
static char idle_stack[NCPU][PGSIZE] __attribute__((aligned(16)));

static void
idle_loop(void)
{
  struct cpu *c = mycpu();
  struct proc *p = &idle[cpuid()];
  for(;;){
    asm volatile("wfi");
    swtch(&p->context, &c->context);
  }
}

static struct proc *
idle_pick(int cpu)
{
  return &idle[cpu];
}

static const struct sched_class rt_sched_class = {rt_enqueue, rt_pick, rt_tick};
static const struct sched_class fair_sched_class = {fair_enqueue, fair_pick, fair_tick};
static const struct sched_class idle_sched_class = {.pick_next = idle_pick};

static const struct sched_class *
policy(struct proc *p)
{
  return p->priority == SCHED_FAIR ? &fair_sched_class : &rt_sched_class;
}

void
schedclass_init(void)
{
  initlock(&rq.lock, "schedclass");
  for(int i = 0; i < NCPU; i++){
    idle[i].context.ra = (uint64)idle_loop;
    idle[i].context.sp = (uint64)&idle_stack[i][PGSIZE];
  }
}

void
schedclass_enqueue(struct proc *p)
{
  acquire(&rq.lock);
  policy(p)->enqueue(p);
  release(&rq.lock);
}

struct proc *
schedclass_pick(int cpu)
{
  static const struct sched_class *const order[] = {
    &rt_sched_class, &fair_sched_class, &idle_sched_class
  };
  struct proc *p = 0;
  acquire(&rq.lock);
  for(int i = 0; !p && i < NELEM(order); i++)
    p = order[i]->pick_next(cpu);
  release(&rq.lock);
  if(p == &idle[cpu]){
    swtch(&cpus[cpu].context, &p->context);
    return 0;
  }
  return p;
}

void
schedclass_finish(struct proc *p, int cpu, uint64 elapsed)
{
  acquire(&rq.lock);
  // Charge the class selected at dispatch, even if setpriority changed it.
  // Include short bursts before sleep, never the time spent asleep.
  if(rq.running_fair[cpu] == p){
    rq.running_fair[cpu] = 0;
    p->vruntime += elapsed;
    uint64 min = p->vruntime;
    if(rq.fair && rq.fair->vruntime < min)
      min = rq.fair->vruntime;
    for(int i = 0; i < NCPU; i++){
      struct proc *other = rq.running_fair[i];
      if(other && other->vruntime < min)
        min = other->vruntime;
    }
    if(min > rq.min_vruntime)
      rq.min_vruntime = min;
  }
  if(p->state == RUNNABLE)
    policy(p)->enqueue(p);
  release(&rq.lock);
}

int
schedclass_tick(struct proc *p)
{
  return policy(p)->tick(p);
}
