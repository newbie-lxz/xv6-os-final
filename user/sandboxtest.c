#include "kernel/types.h"
#include "kernel/fcntl.h"
#include "kernel/sandbox.h"
#include "kernel/stat.h"
#include "user/user.h"

static void
check(int ok, const char *message)
{
  if(!ok){
    fprintf(2, "sandboxtest: FAIL %s\n", message);
    exit(1);
  }
}

static void
pipecheck(void)
{
  int fd[2];
  char byte;
  check(pipe(fd) == 0, "pipe");
  check(write(fd[1], "x", 1) == 1 && read(fd[0], &byte, 1) == 1 && byte == 'x',
        "pipe round trip");
  check(close(fd[0]) == 0 && close(fd[1]) == 0, "close pipe");
  printf("pipe round trip allowed\n");
}

static void
nofork(void)
{
  int pid = fork();
  if(pid == 0)
    exit(1);
  check(pid == -1, "fork must be denied");
  printf("fork denied\n");
}

static void
readonly(void)
{
  check(open("sbox-data", O_WRONLY) == -1, "write-only open");
  check(open("sbox-data", O_RDWR) == -1, "read-write open");
  check(open("sbox-data", O_WRONLY | O_TRUNC) == -1, "truncate");
  check(open("sbox-data", O_RDONLY | O_CREATE) == -1, "create flag on existing file");
  check(open("sbox-create", O_WRONLY | O_CREATE) == -1, "create file");
  check(open("sbox-ref", O_RDWR) == -1, "write through symbolic link");
  check(unlink("sbox-data") == -1, "unlink");
  check(mkdir("sbox-dir") == -1, "mkdir");
  check(mknod("sbox-dev", 1, 0) == -1, "mknod");
  check(link("sbox-data", "sbox-hard") == -1, "link");
  check(symlink("sbox-data", "sbox-sym") == -1, "symlink");
  check(chmod("sbox-data", 0) == -1, "chmod");
  check(chown("sbox-data", 1001, 100) == -1, "chown");
  printf("readonly mutations denied\n");

  int console = open("console", O_WRONLY);
  static const char message[] = "console write allowed\n";
  check(console >= 0 && write(console, message, sizeof(message)-1) == sizeof(message)-1 &&
        close(console) == 0, "open and write console");
  pipecheck();

  int pid = fork(), status;
  check(pid >= 0, "readonly allows fork");
  if(pid == 0){
    check(interpose(0, "sbox-data") == 0, "interpose zero mask");
    char *args[] = {"sandboxtest", "child", 0};
    exec(args[0], args);
    check(0, "exec child");
  }
  check(wait(&status) == pid && status == 0, "inherited readonly after fork and exec");
}

static void
check_unchanged(void)
{
  const char *absent[] = {"sbox-create", "sbox-dir", "sbox-dev", "sbox-hard", "sbox-sym"};
  struct stat st;
  char contents[16];
  int fd = open("sbox-data", O_RDONLY);
  check(fd >= 0 && fstat(fd, &st) == 0 && st.uid == 0 && st.gid == 0 && st.mode == 0644 &&
        st.size == 9 && st.nlink == 1, "original file metadata");
  check(read(fd, contents, sizeof(contents)) == 9 && memcmp(contents, "original\n", 9) == 0 &&
        close(fd) == 0, "original file content");
  for(int i = 0; i < sizeof(absent)/sizeof(absent[0]); i++)
    check(pathstat(absent[i], &st) == -1, "denied operation left an entry");
  printf("file content and metadata unchanged\n");
}

int
main(int argc, char **argv)
{
  check(argc == 2, "test case required");
  char *test = argv[1];
  if(strcmp(test, "nofork") == 0){
    nofork();
    int fd = open("sbox-nofork", O_WRONLY | O_CREATE | O_TRUNC);
    check(fd >= 0 && write(fd, "ok\n", 3) == 3 && close(fd) == 0, "nofork permits writes");
  } else if(strcmp(test, "readonly") == 0){
    readonly();
  } else if(strcmp(test, "child") == 0){
    check(open("sbox-data", O_WRONLY) == -1, "readonly must survive fork and exec");
    printf("child write-open denied after fork and exec\n");
  } else if(strcmp(test, "restricted") == 0){
    check(setsandbox(0) == -1 && interpose(0, "-") == 0, "cannot clear restrictions");
    check(setsandbox(SANDBOX_READONLY) == 0, "can reapply readonly to restricted");
    nofork();
    check(kill(getpid()) == -1, "kill must be denied");
    printf("kill denied\n");
    check(open("sbox-data", O_WRONLY) == -1, "restricted write-only open");
    pipecheck();
  } else if(strcmp(test, "stacked") == 0){
    nofork();
    check(open("sbox-data", O_WRONLY) == -1, "stacked write-only open");
    printf("stacked readonly and nofork enforced\n");
  } else if(strcmp(test, "inherited") == 0){
    int fd = dup(1);
    check(fd >= 0, "dup inherited fd");
    check(write(1, "bad", 3) == -1 && write(fd, "bad", 3) == -1 && close(fd) == 0,
          "inherited fd and its alias must reject writes");
    fprintf(2, "inherited and duplicated file descriptors denied\n");
  } else if(strcmp(test, "exception") == 0){
    int fd = open("sbox-data", O_RDONLY);
    check(fd >= 0 && close(fd) == 0, "legacy path exception permits read");
    check(open("sbox-data", O_WRONLY) == -1, "exception must not permit writes");
    check(open("sbox-data", O_WRONLY | O_TRUNC) == -1, "exception must not permit truncate");
    check(open("README", O_RDONLY) == -1, "legacy mask still applies");
    printf("legacy open exception allows reading only\n");
  } else {
    check(strcmp(test, "verify") == 0, "unknown test case");
    check_unchanged();
  }
  fprintf(2, "SANDBOX CASE PASSED %s\n", test);
  exit(0);
}
