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
  printf("mlfqtest: OK\n");
  exit(0);
}
