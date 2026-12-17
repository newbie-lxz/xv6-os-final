#include "kernel/types.h"
#include "user/user.h"

int
main(int argc, char **argv)
{
  if(argc != 4){
    fprintf(2, "usage: chown UID GID PATH\n");
    exit(1);
  }
  int uid = parseid(argv[1]), gid = parseid(argv[2]);
  if(uid < 0 || gid < 0){
    fprintf(2, "chown: invalid UID or GID\n");
    exit(1);
  }
  if(chown(argv[3], uid, gid) < 0){
    fprintf(2, "chown: cannot change owner of %s\n", argv[3]);
    exit(1);
  }
  exit(0);
}
