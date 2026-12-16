#include "kernel/types.h"
#include "user/user.h"

int
main(int argc, char **argv)
{
  if(argc == 2 && !strcmp(argv[1], "--solo")){
    // A missing participant must time out without poisoning the next run.
    if(cpupin(0) < 0 || rwlktest() != -1)
      exit(1);
    printf("rwlktest: incomplete group rejected\n");
    exit(0);
  }
  int ncpu = 4;
  if(cpupin(ncpu - 1) < 0){
    fprintf(2, "rwlktest requires four CPUs\n");
    exit(1);
  }
  cpupin(-1);

  // Release workers only after all forks succeeded. EOF cancels the run.
  int gate[2], started = 0;
  if(pipe(gate) < 0)
    exit(1);
  for (int i = 0; i < ncpu; i++) {
    int pid = fork();
    if(pid < 0)
      break;
    if(pid == 0){
      close(gate[1]);
      char token;
      if(read(gate[0], &token, 1) != 1)
        exit(1);
      close(gate[0]);
      if(cpupin(i) < 0)
        exit(1);
      int r = rwlktest();
      exit(r);
    }
    started++;
  }
  close(gate[0]);
  if(started != ncpu || write(gate[1], "1234", ncpu) != ncpu)
    fprintf(2, "rwlktest: failed to start workers\n");
  close(gate[1]);

  int passed = 0;
  for (int i = 0; i < started; i++) {
    int status;
    if(wait(&status) >= 0 && status == 0)
      passed++;
  }

  printf("rwlktest: %d/%d CPUs succeeded\n", passed, ncpu);
  exit(passed != ncpu);
}
