#include "kernel/types.h"
#include "kernel/fcntl.h"
#include "kernel/stat.h"
#include "user/user.h"

static void
check(int ok, const char *message)
{
  if(!ok){
    fprintf(2, "accesstest: FAIL %s\n", message);
    exit(1);
  }
}

static void
probe(int uid, int gid, int readok, int writeok)
{
  int pid = fork(), status;
  check(pid >= 0, "fork");
  if(pid == 0){
    if(uid)
      check(dropidentity(uid, gid) == 0, "drop identity");
    int fd = open("sample", O_RDONLY);
    check((fd >= 0) == readok, "read permission");
    if(fd >= 0){
      char buf[6];
      check(read(fd, buf, 6) == 6 && !memcmp(buf, "hello\n", 6), "read data");
      close(fd);
    }
    fd = open("sample", O_WRONLY | O_CREATE);
    check((fd >= 0) == writeok, "write existing file");
    if(fd >= 0){
      check(write(fd, "h", 1) == 1, "write data");
      close(fd);
    }
    fd = open("sample", O_RDWR);
    check((fd >= 0) == (readok && writeok), "combined rights");
    if(fd >= 0)
      close(fd);
    if(!writeok){
      check(open("hard", O_WRONLY | O_TRUNC) < 0 &&
            open("soft", O_WRONLY | O_TRUNC) < 0, "alias truncation");
    }
    if(!readok)
      check(open("hard", O_RDONLY) < 0 && open("soft", O_RDONLY) < 0, "alias read");
    printf("uid=%d gid=%d read=%s write=%s\n", uid, gid,
           readok ? "allow" : "deny", writeok ? "allow" : "deny");
    exit(0);
  }
  check(wait(&status) == pid && status == 0, "matrix child");
}

int
main(void)
{
  struct stat st;
  int fd = open("sample", O_CREATE | O_WRONLY);
  check(fd >= 0 && write(fd, "hello\n", 6) == 6 && close(fd) == 0, "create");
  check(chown("sample", 1001, 100) == 0 && chmod("sample", 0640) == 0 &&
        link("sample", "hard") == 0 && symlink("sample", "soft") == 0, "setup");
  printf("sample mode=0640 owner=1001:100\n");
  probe(1001, 100, 1, 1);
  probe(1002, 100, 1, 0);
  probe(1003, 200, 0, 0);
  probe(0, 0, 1, 1);
  check(chmod("sample", 0600) == 0, "chmod 600");
  printf("sample mode=0600\n");
  probe(1002, 100, 0, 0);
  check(chmod("sample", 0000) == 0, "chmod 000");
  printf("sample mode=0000\n");
  probe(1001, 100, 0, 0);
  probe(0, 0, 1, 1);
  check(chmod("sample", 0004) == 0, "chmod 004");
  printf("sample mode=0004 (class precedence)\n");
  probe(1001, 100, 0, 0);
  probe(1002, 100, 0, 0);
  probe(1003, 200, 1, 0);
  check(chmod("sample", 0640) == 0 && mkdir("private") == 0 &&
        link("sample", "private/data") == 0 && chmod("private", 0700) == 0 &&
        mkdir("work") == 0 && chown("work", 1002, 100) == 0, "directories");
  fd = open("private/data", O_RDONLY);
  check(fd >= 0, "descriptor");
  int pid = fork(), status;
  check(pid >= 0, "fork directory test");
  if(pid == 0){
    char c;
    check(dropidentity(1002, 100) == 0, "directory identity");
    check(read(fd, &c, 1) == 1 && c == 'h', "inherited descriptor");
    check(open("private/data", O_RDONLY) < 0 && chdir("private") < 0 &&
          pathstat("private/data", &st) < 0, "directory search");
    check(unlink("sample") < 0 && mkdir("forbidden") < 0 &&
          open("new", O_CREATE | O_WRONLY) < 0, "root directory");
    check(link("sample", "work/link") < 0 && mknod("work/dev", 1, 0) < 0,
          "foreign link and device");
    check(open("work/bad", O_CREATE | O_TRUNC | O_RDONLY) < 0 &&
          pathstat("work/bad", &st) < 0, "invalid truncate");
    int own = open("work/new", O_CREATE | O_WRONLY);
    check(own >= 0 && close(own) == 0 && link("work/new", "work/link") == 0 &&
          unlink("work/link") == 0 && unlink("work/new") == 0, "directory write");
    exit(0);
  }
  check(wait(&status) == pid && status == 0 && close(fd) == 0, "directory child");
  char data[6];
  fd = open("sample", O_RDONLY);
  check(fd >= 0 && read(fd, data, 6) == 6 && !memcmp(data, "hello\n", 6) &&
        fstat(fd, &st) == 0 && st.size == 6 && st.nlink == 3 && st.mode == 0640 &&
        st.uid == 1001 && st.gid == 100, "unchanged after denial");
  close(fd);
  printf("PASS directory, links, fd and denied operations preserve data\n");
  printf("ACCESS MATRIX PASSED\n");
  exit(0);
}
