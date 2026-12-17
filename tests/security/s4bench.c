// Added to the temporary S4 build only.
#include "kernel/types.h"
#include "kernel/fcntl.h"
#include "kernel/syscall.h"
#include "user/user.h"
#if SECURITY
#include "kernel/audit.h"
#endif

static void
check(int ok)
{
  if(!ok){
    printf("S4 failed\n");
    exit(1);
  }
}

static void
join(int pid)
{
  int status = -1;
  check(pid > 0 && wait(&status) == pid && status == 0);
}

int
main(void)
{
  int fd = open("empty", O_CREATE | O_WRONLY | O_TRUNC);
  check(fd >= 0 && close(fd) == 0);
  char *args[] = {"cat", "empty", 0};
  printf("exec start\n");
  for(int i = 0; i < 40; i++){
    int pid = fork();
    if(pid == 0){
      exec("/cat", args);
      exit(1);
    }
    join(pid);
  }
  printf("exec done\n");

  int child = fork();
  if(child == 0){
#if SECURITY
    check(dropidentity(1000, 1000) == 0);
#endif
    char buf[64];
    printf("read start\n");
    for(int i = 0; i < 5000; i++){
      fd = open("/README", O_RDONLY);
      check(fd >= 0 && read(fd, buf, sizeof buf) == sizeof buf && close(fd) == 0);
    }
    printf("read done\n");
    exit(0);
  }
  join(child);

  check(interpose(1UL << SYS_open, "-") == 0);
  printf("deny start\n");
  for(int i = 0; i < 30000; i++)
    check(open("/README", O_RDONLY) == -1);
  printf("deny done\n");
#if SECURITY
  struct audit_stats stats;
  check(auditstat(&stats) == 0 && stats.total == 30000 &&
        stats.sandbox_total == 30000 && stats.kept == AUDIT_CAPACITY &&
        stats.overwritten == 30000 - AUDIT_CAPACITY);
  printf("audit verified\n");
#endif
  printf("S4 passed\n");
  exit(0);
}
