#include "kernel/types.h"
#include "kernel/sysinfo.h"
#include "user/user.h"

int
main(void)
{
  struct sysinfo info;
  if(sysinfo(&info) < 0)
    exit(1);
  printf("freemem %lu bytes\nnproc %lu\n", info.freemem, info.nproc);
  exit(0);
}
