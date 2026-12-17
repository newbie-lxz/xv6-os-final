#include "kernel/types.h"
#include "user/user.h"

int
main(int argc, char **argv)
{
  if(argc != 3 || strlen(argv[1]) != 3){
    fprintf(2, "usage: chmod MODE PATH (three octal digits)\n");
    exit(1);
  }
  int mode = 0;
  for(int i = 0; i < 3; i++){
    int digit = argv[1][i] - '0';
    if(digit < 0 || digit > 7){
      fprintf(2, "chmod: invalid mode\n");
      exit(1);
    }
    mode = mode * 8 + digit;
  }
  if(chmod(argv[2], mode) < 0){
    fprintf(2, "chmod: cannot change mode of %s\n", argv[2]);
    exit(1);
  }
  exit(0);
}
