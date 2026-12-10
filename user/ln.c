#include "kernel/types.h"
#include "user/user.h"

int
main(int argc, char **argv)
{
  int symbolic = argc == 4 && strcmp(argv[1], "-s") == 0;
  if(argc != 3 && !symbolic){
    fprintf(2, "usage: ln [-s] old new\n");
    exit(1);
  }
  char *old = argv[1+symbolic], *new = argv[2+symbolic];
  if((symbolic ? symlink(old, new) : link(old, new)) < 0){
    fprintf(2, "ln: %s -> %s failed\n", new, old);
    exit(1);
  }
  exit(0);
}
