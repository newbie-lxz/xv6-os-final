#include "kernel/types.h"
#include "kernel/identity.h"
#include "user/user.h"

int
main(void)
{
  struct identity id;
  if(getidentity(&id) <  0){
    fprintf(2, "whoami: getidentity failed\n");
    exit(1);
  }
  printf("uid=%u gid=%u\n", id.uid, id.gid);
  exit(0);
}
