#include "kernel/types.h"
#include "kernel/param.h"
#include "kernel/fcntl.h"
#include "kernel/syscall.h"
#include "user/user.h"

// One pinned worker per hart. Each produces exactly 32 denied opens.
int
main(void)
{
  int n = 0;
  while(n < NCPU && cpupin(n) == 0)
    n++;
  if(n == 0 || cpupin(-1) < 0)
    exit(1);

  int gate[2];
  if(pipe(gate) < 0)
    exit(1);
  int started = 0;
  for(int i = 0; i < n; i++){
    int pid = fork();
    if(pid < 0)
      break;
    if(pid == 0){
      char token;
      close(gate[1]);
      if(cpupin(i) < 0 || read(gate[0], &token, 1) != 1)
        exit(1);
      close(gate[0]);
      int fd = open("README", O_RDONLY);
      if(fd < 0 || close(fd) < 0 || interpose(1UL << SYS_open, "-") < 0)
        exit(1);
      for(int j = 0; j < 32; j++)
        if(open("README", O_RDONLY) != -1)
          exit(1);
      exit(0);
    }
    started++;
  }
  close(gate[0]);
  char tokens[NCPU] = {0};
  int failed = started != n || write(gate[1], tokens, n) != n;
  close(gate[1]);
  for(int i = 0; i < started; i++){
    int status;
    if(wait(&status) < 0 || status != 0)
      failed = 1;
  }
  if(failed)
    exit(1);
  printf("audittest: %d workers, %d denied opens\n", n, n*32);
  exit(0);
}
