#include "kernel/types.h"
#include "user/user.h"

int
main(int argc, char **argv)
{
  uint64 mask;
  if(argc < 4 || parsemask(argv[1], &mask) < 0){
    fprintf(2, "usage: sandbox mask path|- command [args...]\n");
    exit(1);
  }
  if(interpose(mask, argv[2]) == 0)
    exec(argv[3], argv+3);
  fprintf(2, "sandbox: cannot run %s\n", argv[3]);
  exit(1);
}
