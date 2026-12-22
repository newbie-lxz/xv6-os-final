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
main(int argc, char **argv)
{
  int verbose = argc == 2 && strcmp(argv[1], "-v") == 0;
  int p[2], status;
  char byte;
  uint start = uptime();
  check(pause(2) == 0 && (uint)uptime() - start >= 2, "timer interrupt");
  if(verbose)
    printf("timer: pause(2) elapsed %u ticks\n", (uint)uptime() - start);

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
  if(verbose)
    printf("pipe: sent q, child %d checked q and EOF, wait status %d\n", child, status);

  child = fork();
  check(child >= 0, "fork for kill");
  if(child == 0){
    pause(10000);
    exit(2);
  }
  check(kill(child) == 0 && wait(&status) == child && status == -1, "kill");
  if(verbose)
    printf("kill: child %d, wait status %d\n", child, status);

  check(mkdir("ostest.dir") == 0, "mkdir");
  int fd = open("ostest.dir/data", O_CREATE | O_RDWR);
  struct stat st;
  check(fd >= 0 && write(fd, "test", 4) == 4, "create/write");
  check(fstat(fd, &st) == 0 && st.type == T_FILE && st.size == 4, "file metadata");
  if(verbose)
    printf("file: ostest.dir/data inode %u, size %lu bytes\n", st.ino, st.size);
  close(fd);
  check(chdir("ostest.dir") == 0 && stat(".", &st) == 0 && st.type == T_DIR, "directory metadata");
  if(verbose)
    printf("directory: ostest.dir inode %u, type T_DIR\n", st.ino);
  check(unlink("data") == 0 && chdir("..") == 0 && unlink("ostest.dir") == 0, "cleanup");
  if(verbose)
    printf("cleanup: removed data and ostest.dir\n");

  struct sysinfo info;
  check(sysinfo(&info) == 0 && info.freemem > 0 && info.nproc >= 3, "sysinfo");
  if(verbose)
    printf("sysinfo: %lu free bytes, %lu processes\n", info.freemem, info.nproc);
  check(sysinfo((void*)~0UL) < 0, "sysinfo rejects invalid address");
  if(verbose)
    printf("sysinfo: rejected invalid address\n");

  // Check ordinary eager/lazy allocation against the zero-fill contract.
  for(int lazy = 0; lazy <= 1; lazy++){
    volatile char *page = lazy ? sbrklazy(8192) : sbrk(8192);
    check(page != SBRK_ERROR, "sbrk");
    for(int i = 0; i < 8192; i++)
      check(page[i] == 0, "zero-filled page");
    check(sbrk(-8192) != SBRK_ERROR, "release page");
    if(verbose)
      printf("%s: checked 8192 zero-filled bytes and released them\n", lazy ? "sbrklazy" : "sbrk");
  }

  child = fork();
  check(child >= 0, "fork for sandbox");
  if(child == 0){
    check(interpose(1UL << SYS_open, "-") == 0, "interpose");
    int grandchild = fork();
    check(grandchild >= 0, "sandbox child");
    if(grandchild == 0){
      check(interpose(0, "README") == 0, "sandbox update");
      check(open("README", O_RDONLY) < 0, "sandbox inheritance");
      exit(0);
    }
    check(wait(&status) == grandchild && status == 0, "sandbox result");
    exit(0);
  }
  check(wait(&status) == child && status == 0, "sandbox parent");
  if(verbose)
    printf("sandbox: inherited open restriction blocked README after fork\n");
  printf("ostest: OK\n");
  exit(0);
}
