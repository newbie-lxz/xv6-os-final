#include "kernel/types.h"
#include "kernel/fcntl.h"
#include "user/user.h"

static int
scan(int fd)
{
  char buf[512], digits[64];
  int n, len = 0, valid = 1, rem = 0;
  char *delimiters = " -\r\t\n./,";

  do {
    n = read(fd, buf, sizeof(buf));
    for(int i = 0; i <= n; i++){
      if(i == n && n != 0)
        break;
      char c = i == n ? '\n' : buf[i];
      if(c && strchr(delimiters, c)){
        if(valid && len && (rem % 5 == 0 || rem % 6 == 0)){
          digits[len] = 0;
          char *number = digits;
          while(number[0] == '0' && number[1])
            number++;
          printf("%s\n", number);
        }
        len = rem = 0;
        valid = 1;
      } else if(c >= '0' && c <= '9' && len < sizeof(digits) - 1){
        digits[len++] = c;
        rem = (rem * 10 + c - '0') % 30;
      } else {
        valid = 0;
      }
    }
  } while(n > 0);
  return n < 0;
}

int
main(int argc, char **argv)
{
  int failed = 0;
  if(argc == 1)
    exit(scan(0));
  for(int i = 1; i < argc; i++){
    int fd = open(argv[i], O_RDONLY);
    if(fd < 0){
      fprintf(2, "sixfive: cannot open %s\n", argv[i]);
      failed = 1;
    } else {
      failed |= scan(fd);
      close(fd);
    }
  }
  exit(failed);
}
