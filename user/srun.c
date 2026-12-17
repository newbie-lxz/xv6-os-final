#include "kernel/types.h"
#include "kernel/sandbox.h"
#include "user/user.h"

int
main(int argc, char **argv)
{
  int policy = 0;
  if(argc >= 3){
    if(strcmp(argv[1], "nofork") == 0)
      policy = SANDBOX_NOFORK;
    else if(strcmp(argv[1], "readonly") == 0)
      policy = SANDBOX_READONLY;
    else if(strcmp(argv[1], "restricted") == 0)
      policy = SANDBOX_RESTRICTED;
  }
  if(policy == 0){
    fprintf(2, "usage: srun {nofork|readonly|restricted} command [args...]\n");
    exit(1);
  }
  if(setsandbox(policy) < 0){
    fprintf(2, "srun: cannot install policy\n");
    exit(1);
  }
  exec(argv[2], argv + 2);
  fprintf(2, "srun: cannot run %s\n", argv[2]);
  exit(1);
}
