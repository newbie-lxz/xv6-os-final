#include "kernel/types.h"
#include "kernel/param.h"
#include "kernel/schedinfo.h"
#include "kernel/schedclass.h"
#include "user/user.h"

static void
check(int ok, const char *what)
{
  if(!ok){
    printf("schedclasstest: FAIL %s\n", what);
    exit(1);
  }
}

static uint
ticks(int level)
{
  struct schedinfo info;
  check(schedinfo(&info) == 0 && info.level == level && info.cpu == 0,
        "level or CPU");
  return info.ticks[level];
}

static void
reap(void)
{
  int status;
  check(wait(&status) > 0 && status == 0, "worker");
}

// Block a higher-priority task, then wake it from a busy lower-priority
// task on the same CPU. The waker neither sleeps nor yields for four ticks.
static void
preempt(int low, int high)
{
  int go[2], report[2];
  check(pipe(go) == 0 && pipe(report) == 0, "pipe");
  int pid = fork();
  check(pid >= 0, "fork");
  if(pid == 0){
    close(go[1]);
    close(report[0]);
    check(cpupin(0) == 0 && setpriority(high) == 0, "RT setup");
    char byte;
    check(write(report[1], "r", 1) == 1 && read(go[0], &byte, 1) == 1, "gate");
    uint first = uptime();
    uint before = ticks(high);
    while((uint)uptime() - first < 3)
      ;
    check(ticks(high) - before == 3, "RT lost CPU");
    check(write(report[1], &first, sizeof(first)) == sizeof(first), "report");
    exit(0);
  }
  close(go[0]);
  close(report[1]);
  char byte;
  check(read(report[0], &byte, 1) == 1, "RT ready");
  pause(1);
  check(setpriority(low) == 0, "low setup");
  uint start = uptime(), first;
  uint before = ticks(low);
  check(write(go[1], "g", 1) == 1, "wake");
  while((uint)uptime() - start < 4)
    ;
  uint used = ticks(low) - before;
  check(read(report[0], &first, sizeof(first)) == sizeof(first), "RT start");
  check(first - start <= 1 && used <= 1, "priority preemption");
  check(setpriority(SCHED_FAIR) == 0, "reset");
  close(go[1]);
  close(report[0]);
  reap();
  printf("RT %d preempted level %d within %d tick(s)\n", high, low, first - start);
}

struct sample {
  uint delay;
  uint used;
};

// Start two pinned workers together. Measure actual charged CPU time over
// the same wall-clock interval, and when the second worker first ran.
static void
share(int level)
{
  int go[2], report[2];
  check(pipe(go) == 0 && pipe(report) == 0, "pipe");
  for(int i = 0; i < 2; i++){
    int pid = fork();
    check(pid >= 0, "fork");
    if(pid == 0){
      close(go[1]);
      close(report[0]);
      check(cpupin(0) == 0 && setpriority(level) == 0, "worker setup");
      uint start;
      check(write(report[1], "r", 1) == 1, "ready");
      check(read(go[0], &start, sizeof(start)) == sizeof(start), "gate");
      struct sample s;
      s.delay = (uint)uptime() - start;
      uint before = ticks(level);
      while((uint)uptime() - start < 12)
        ;
      s.used = ticks(level) - before;
      check(write(report[1], &s, sizeof(s)) == sizeof(s), "sample");
      exit(0);
    }
  }
  close(go[0]);
  close(report[1]);
  for(int i = 0; i < 2; i++){
    char byte;
    check(read(report[0], &byte, 1) == 1, "worker ready");
  }
  check(setpriority(SCHED_RT_HIGH) == 0, "barrier");
  pause(1);
  uint start = uptime(), gates[] = {start, start};
  check(write(go[1], gates, sizeof(gates)) == sizeof(gates), "release");
  struct sample s[2];
  for(int i = 0; i < 2; i++)
    check(read(report[0], &s[i], sizeof(s[i])) == sizeof(s[i]), "worker report");
  check(setpriority(SCHED_FAIR) == 0, "reset");
  close(go[1]);
  close(report[0]);
  reap();
  reap();
  uint delay = s[0].delay + s[1].delay;
  printf("%s CPU ticks %d/%d, second start +%d\n",
         level == SCHED_FAIR ? "Fair" : "RT RR", s[0].used, s[1].used, delay);
  if(level == SCHED_RT_LOW)
    check(delay == RT_QUANTUM && s[0].used == 6 && s[1].used == 6, "RT rotation");
  else
    check(s[0].used >= 5 && s[1].used >= 5 && s[0].used + s[1].used == 12,
          "Fair share");
}

int
main(void)
{
  check(setpriority(-1) < 0 && setpriority(SCHED_RT_HIGH + 1) < 0, "range");
  int n = 0;
  for(; n < NCPU && cpupin(n) == 0; n++){
    struct schedinfo info;
    pause(2);
    check(schedinfo(&info) == 0 && info.cpu == n && info.level == SCHED_FAIR,
          "pinned wakeup");
  }
  check(n > 0 && cpupin(0) == 0, "pin CPU 0");
  printf("sleep/wake on %d CPU(s): OK\n", n);
  preempt(SCHED_FAIR, SCHED_RT_LOW);
  preempt(SCHED_RT_LOW, SCHED_RT_HIGH);
  share(SCHED_RT_LOW);
  share(SCHED_FAIR);
  printf("schedclasstest: OK\n");
  exit(0);
}
