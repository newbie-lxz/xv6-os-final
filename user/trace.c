#include "kernel/types.h"
#include "user/user.h"

int
main(int argc, char **argv)
{
  uint64 mask;
  if(argc < 3 || parsemask(argv[1], &mask) < 0){
    fprintf(2, "usage: trace mask command [args...]\n");
    exit(1);
  }
  if(trace(mask) == 0)
    exec(argv[2], argv+2);
  fprintf(2, "trace: cannot run %s\n", argv[2]);
  exit(1);
}
