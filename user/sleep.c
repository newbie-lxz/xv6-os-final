#include "kernel/types.h"
#include "user/user.h"

int
main(int argc, char **argv)
{
  int ticks = 0;

  if(argc != 2 || argv[1][0] == 0)
    goto usage;
  for(char *c = argv[1]; *c; c++){
    if(*c < '0' || *c > '9' || ticks > (2147483647 - (*c - '0')) / 10)
      goto usage;
    ticks = ticks * 10 + (*c - '0');
  }
  exit(pause(ticks) < 0);

usage:
  fprintf(2, "usage: sleep ticks\n");
  exit(1);
}
