#include "kernel/types.h"
#include "kernel/param.h"
#include "kernel/schedinfo.h"
#include "user/user.h"

static int
worker(int cpu, int report)
{
  struct schedinfo before, after;
  if(cpupin(cpu) < 0 || setpriority(0) < 0 || schedinfo(&before) < 0)
    return 1;
  uint start = uptime();
  do {
    if(schedinfo(&after) < 0 || after.cpu != cpu)
      return 1;
  } while((uint)uptime() - start < 2 * MLFQ_BOOST_TICKS + 4);

  for(int i = 0; i < MLFQ_LEVELS; i++)
    after.ticks[i] -= before.ticks[i];
  after.boosts -= before.boosts;
  if(write(report, &after, sizeof(after)) != sizeof(after))
    return 1;
  for(int i = 0; i < MLFQ_LEVELS; i++)
    if(after.ticks[i] == 0)
      return 1;
  return after.boosts == 0;
}

static void
check(int ok, const char *what)
{
  if(!ok){
    fprintf(2, "mlfqtest: FAIL %s\n", what);
    exit(1);
  }
}

// Pin both processes to hart 0, where uptime and the scheduler use the same
// clock. Wake a blocked Q0 reader from Q2 or Q0 without voluntarily yielding.
static void
compete(int level)
{
  int go[2], report[2], status;
  check(pipe(go) == 0 && pipe(report) == 0, "pipes");
  int pid = fork();
  check(pid >= 0, "fork");
  if(pid == 0){
    close(go[1]);
    close(report[0]);
    uint start;
    check(cpupin(0) == 0 && setpriority(0) == 0, "reader setup");
    check(write(report[1], "r", 1) == 1, "ready");
    check(read(go[0], &start, sizeof(start)) == sizeof(start), "wake");
    uint delay = (uint)uptime() - start;
    // Stay runnable through both Q0 and Q1 time slices in the peer test.
    if(level == 0)
      while((uint)uptime() - start < 12)
        ;
    check(write(report[1], &delay, sizeof(delay)) == sizeof(delay), "report");
    exit(0);
  }
  close(go[0]);
  close(report[1]);
  char ready;
  check(read(report[0], &ready, 1) == 1, "reader ready");
  // Keep this short measurement clear of the periodic priority boost.
  uint phase = (uint)uptime() % MLFQ_BOOST_TICKS;
  if(phase + 16 >= MLFQ_BOOST_TICKS)
    pause(MLFQ_BOOST_TICKS - phase);
  pause(1);
  check(setpriority(level) == 0, "writer setup");
  struct schedinfo before, after;
  check(schedinfo(&before) == 0, "before");
  uint start = uptime(), delay;
  check(write(go[1], &start, sizeof(start)) == sizeof(start), "release");
  while((uint)uptime() - start < (level == 0 ? 12 : 4))
    ;
  check(schedinfo(&after) == 0, "after");
  check(read(report[0], &delay, sizeof(delay)) == sizeof(delay), "result");
  close(go[1]);
  close(report[0]);
  check(wait(&status) == pid && status == 0, "reader exit");
  if(level == 0){
    uint q0 = after.ticks[0] - before.ticks[0];
    uint q1 = after.ticks[1] - before.ticks[1];
    printf("Q0 peer delay %d, writer Q0/Q1 ticks %d/%d\n", delay, q0, q1);
    check(delay == 2 && q0 == 2 && q1 == 4, "same-level rotation");
  } else {
    printf("Q0 wakeup from Q2 after %d tick(s)\n", delay);
    check(delay <= 1, "priority preemption");
  }
}

int
main(void)
{
  int ncpu = 0, failed = 0;
  if(setpriority(-1) >= 0 || setpriority(MLFQ_LEVELS) >= 0)
    exit(1);
  for(int i = 0; i < NCPU && cpupin(i) == 0; i++)
    ncpu++;
  cpupin(-1);

  int report[2];
  if(pipe(report) < 0)
    exit(1);
  int started = 0;
  for(int i = 0; i < ncpu; i++){
    int child = fork();
    if(child < 0){
      failed = 1;
      break;
    }
    if(child == 0){
      close(report[0]);
      exit(worker(i, report[1]));
    }
    started++;
  }
  close(report[1]);
  for(int i = 0; i < started; i++){
    struct schedinfo stats;
    if(read(report[0], &stats, sizeof(stats)) != sizeof(stats)){
      failed = 1;
      break;
    }
    printf("CPU %d: queue ticks %d/%d/%d, boosts %d\n", stats.cpu,
           stats.ticks[0], stats.ticks[1], stats.ticks[2], stats.boosts);
  }
  close(report[0]);
  for(int i = 0; i < started; i++){
    int status;
    failed |= wait(&status) < 0 || status != 0;
  }
  if(failed || ncpu == 0)
    exit(1);
  check(cpupin(0) == 0, "pin");
  compete(2);
  compete(0);
  printf("mlfqtest: OK\n");
  exit(0);
}
