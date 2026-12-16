#include "kernel/types.h"
#include "kernel/param.h"
#include "kernel/fcntl.h"
#include "kernel/stat.h"
#include "kernel/syscall.h"
#include "kernel/sysinfo.h"
#include "user/user.h"

static void
check(int ok, const char *what)
{
  if(!ok){
    fprintf(2, "ostest: FAIL %s\n", what);
    exit(1);
  }
}

int
main(void)
{
  int p[2], status;
  char byte;
  uint start = uptime();
  check(pause(2) == 0 && (uint)uptime() - start >= 2, "timer interrupt");

  // The child blocks on an empty pipe until the parent sends a byte.
  check(pipe(p) == 0, "pipe");
  int child = fork();
  check(child >= 0, "fork");
  if(child == 0){
    close(p[1]);
    check(read(p[0], &byte, 1) == 1 && byte == 'q', "pipe read");
    check(read(p[0], &byte, 1) == 0, "pipe EOF");
    close(p[0]);
    exit(23);
  }
  close(p[0]);
  pause(1);
  check(write(p[1], "q", 1) == 1, "pipe wakeup");
  close(p[1]);
  check(wait(&status) == child && status == 23, "wait status");

  child = fork();
  check(child >= 0, "fork for kill");
  if(child == 0){
    pause(10000);
    exit(2);
  }
  check(kill(child) == 0 && wait(&status) == child && status == -1, "kill");

  check(mkdir("ostest.dir") == 0, "mkdir");
  int fd = open("ostest.dir/data", O_CREATE | O_RDWR);
  struct stat st;
  check(fd >= 0 && write(fd, "test", 4) == 4, "create/write");
  check(fstat(fd, &st) == 0 && st.type == T_FILE && st.size == 4, "file metadata");
  close(fd);
  check(chdir("ostest.dir") == 0 && stat(".", &st) == 0 && st.type == T_DIR, "directory metadata");
  check(unlink("data") == 0 && chdir("..") == 0 && unlink("ostest.dir") == 0, "cleanup");

  struct sysinfo info;
  check(sysinfo(&info) == 0 && info.freemem > 0 && info.nproc >= 3, "sysinfo");
  check(sysinfo((void*)~0UL) < 0, "sysinfo rejects invalid address");

  // Check ordinary eager/lazy allocation against the zero-fill contract.
  for(int lazy = 0; lazy <= 1; lazy++){
    volatile char *page = lazy ? sbrklazy(8192) : sbrk(8192);
    check(page != SBRK_ERROR, "sbrk");
    for(int i = 0; i < 8192; i++)
      check(page[i] == 0, "zero-filled page");
    check(sbrk(-8192) != SBRK_ERROR, "release page");
  }

  child = fork();
  check(child >= 0, "fork for sandbox");
  if(child == 0){
    check(interpose(1UL << SYS_open, "-") == 0, "interpose");
    int grandchild = fork();
    check(grandchild >= 0, "sandbox child");
    if(grandchild == 0){
      check(interpose(1UL << SYS_mkdir, "README") == 0, "sandbox update");
      check(mkdir("blocked") < 0, "sandbox second mask");
      check(open("README", O_RDONLY) < 0, "sandbox inheritance");
      exit(0);
    }
    check(wait(&status) == grandchild && status == 0, "sandbox result");
    exit(0);
  }
  check(wait(&status) == child && status == 0, "sandbox parent");
  printf("ostest: OK\n");
  exit(0);
}
