#include "kernel/types.h"
#include "user/user.h"

int
main(void)
{
  int ncpu = 4;
  if(cpupin(ncpu - 1) < 0){
    fprintf(2, "rwlktest requires four CPUs\n");
    exit(1);
  }
  cpupin(-1);

  for (int i = 0; i < ncpu; i++) {
    if (fork() == 0) {
      if(cpupin(i) < 0)
        exit(1);
      int r = rwlktest();
      exit(r);
    }
  }

  int passed = 0;
  for (int i = 0; i < ncpu; i++) {
    int status;
    wait(&status);
    if (status == 0)
      passed++;
  }

  printf("rwlktest: %d/%d CPUs succeeded\n", passed, ncpu);
  exit(passed != ncpu);
}
