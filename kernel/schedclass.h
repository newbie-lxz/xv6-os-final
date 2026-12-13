#ifndef XV6_SCHEDCLASS_H
#define XV6_SCHEDCLASS_H

// In SCHED=classes, setpriority and schedinfo use the existing three levels.
#define SCHED_FAIR     0
#define SCHED_RT_LOW   1
#define SCHED_RT_HIGH  2
#define RT_QUANTUM     2  // timer ticks

#ifdef SCHED_CLASSES
struct proc;
void schedclass_init(void);
void schedclass_enqueue(struct proc *);
struct proc *schedclass_pick(int);
void schedclass_finish(struct proc *, int, uint64);
int schedclass_tick(struct proc *);
#endif
#endif
