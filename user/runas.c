#include "kernel/types.h"
#include "kernel/param.h"
#include "user/user.h"

int
main(int argc, char **argv)
{
  if(argc < 4){
    fprintf(2, "usage: runas UID GID command [args...]\n");
    exit(1);
  }
  int uid = parseid(argv[1]), gid = parseid(argv[2]);
  if(uid <= 0 || gid <= 0){
    fprintf(2, "runas: invalid UID or GID\n");
    exit(1);
  }
  int pid = fork(), status;
  if(pid < 0){
    fprintf(2, "runas: fork failed\n");
    exit(1);
  }
  if(pid == 0){
    // Keep deliberate stdin/stdout/stderr redirection only.
    for(int fd = 3; fd < NOFILE; fd++)
      close(fd);
    if(dropidentity(uid, gid) < 0){
      fprintf(2, "runas: dropidentity failed\n");
      exit(1);
    }
    exec(argv[3], argv + 3);
    fprintf(2, "runas: exec %s failed\n", argv[3]);
    exit(1);
  }
  if(wait(&status) != pid)
    exit(1);
  exit(status);
}
