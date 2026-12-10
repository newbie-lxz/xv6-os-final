#include "kernel/types.h"
#include "user/user.h"

static void __attribute__((noinline, noreturn))
sieve(int input)
{
  int prime, n, next[2], status;
  int got = read(input, &prime, sizeof(prime));
  if(got == 0){
    close(input);
    exit(0);
  }
  if(got != sizeof(prime))
    exit(1);
  printf("prime %d\n", prime);

  if(pipe(next) < 0)
    exit(1);
  int child = fork();
  if(child < 0)
    exit(1);
  if(child == 0){
    close(input);
    close(next[1]);
    sieve(next[0]);
  }
  close(next[0]);
  while((got = read(input, &n, sizeof(n))) == sizeof(n)){
    if(n % prime && write(next[1], &n, sizeof(n)) != sizeof(n))
      exit(1);
  }
  close(input);
  close(next[1]);
  exit(wait(&status) != child || status != 0 || got != 0);
}

int
main(void)
{
  int p[2], status;
  if(pipe(p) < 0)
    exit(1);
  int child = fork();
  if(child < 0)
    exit(1);
  if(child == 0){
    close(p[1]);
    sieve(p[0]);
  }
  close(p[0]);
  for(int i = 2; i <= 40; i++)
    if(write(p[1], &i, sizeof(i)) != sizeof(i))
      exit(1);
  close(p[1]);
  exit(wait(&status) != child || status != 0);
}
