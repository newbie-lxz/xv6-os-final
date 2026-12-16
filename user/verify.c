#include "kernel/types.h"
#include "kernel/integrity.h"
#include "user/user.h"

int
main(int argc, char **argv)
{
  if(argc != 2){
    fprintf(2, "usage: verify path\n");
    exit(1);
  }
  int result = verify(argv[1]);
  printf("verify: %s %s\n", argv[1], integrity_status(result));
  exit(result == INTEGRITY_OK ? 0 : 1);
}
