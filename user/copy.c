#include "kernel/types.h"
#include "user/user.h"

int
main(void)
{
  char buf[512];
  int n;

  while((n = read(0, buf, sizeof(buf))) > 0){
    for(int offset = 0; offset < n; ){
      int written = write(1, buf + offset, n - offset);
      if(written <= 0)
        exit(1);
      offset += written;
    }
  }
  exit(n < 0);
}
