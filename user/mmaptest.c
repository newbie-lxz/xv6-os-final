//
// tests for mmap/munmap: file-backed mapping, lazy allocation,
// MAP_SHARED write-back, MAP_PRIVATE copy-on-write across fork.
//

#include "kernel/types.h"
#include "kernel/stat.h"
#include "kernel/fcntl.h"
#if SECURITY
#include "kernel/sandbox.h"
#endif
#include "user/user.h"

#define FILE1 "mmap_shared.txt"
#define FILE2 "mmap_private.txt"
#define PGSZ  4096
#define NPAGE 2
#define LEN   (PGSZ*NPAGE)

void
fail(char *what)
{
  printf("mmaptest: %s failed\n", what);
  exit(1);
}

// recreate a file with two pages of known content ('A' + index pattern)
// buf is static: the user stack is only one page, an 8KB local array
// would overflow into the guard page.
static char buf[LEN];

void
makefile(char *name, char *pattern)
{
  int fd = open(name, O_CREATE|O_RDWR|O_TRUNC);
  if(fd < 0)
    fail("open create");
  for(int i = 0; i < LEN; i++)
    buf[i] = pattern[i % 32];
  if(write(fd, buf, LEN) != LEN)
    fail("write");
  close(fd);
}

char
readat(char *name, int off)
{
  int fd = open(name, O_RDONLY);
  if(fd < 0)
    fail("open readat");
  char c = 0;
  for(int i = 0; i <= off; i++)
    if(read(fd, &c, 1) != 1)
      fail("read readat");
  close(fd);
  return c;
}

int
main(void)
{
  // ---- test 1: basic mapping, lazy load, content check ----
  makefile(FILE1, "abcdefghijklmnopqrstuvwxyzABCDEF");
  int fd = open(FILE1, O_RDWR);
  if(fd < 0)
    fail("open");

  char *p = mmap(0, LEN, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0);
  if(p == (char*)-1)
    fail("mmap shared");
  printf("test1 mmap ok: mapped at %p (no page allocated yet)\n", p);

  // first touch: page fault loads the page from the file
  for(int i = 0; i < LEN; i += 97){
    char want = "abcdefghijklmnopqrstuvwxyzABCDEF"[i % 32];
    if(p[i] != want)
      fail("content check");
  }
  printf("test1 content ok: file data read on demand\n");

  // ---- test 2: MAP_SHARED dirty page write-back on munmap ----
  p[0] = 'Z';
  p[PGSZ + 3] = 'Y';
  if(munmap(p, LEN) < 0)
    fail("munmap shared");
  close(fd);
  if(readat(FILE1, 0) != 'Z' || readat(FILE1, PGSZ + 3) != 'Y')
    fail("shared writeback");
  printf("test2 shared ok: dirty pages written back to file\n");

  // ---- test 3: MAP_PRIVATE modification never reaches the file ----
  makefile(FILE2, "0123456789abcdefghijklmnopqrsABC");
  fd = open(FILE2, O_RDWR);
  p = mmap(0, LEN, PROT_READ|PROT_WRITE, MAP_PRIVATE, fd, 0);
  if(p == (char*)-1)
    fail("mmap private");
  p[0] = 'Q';
  p[10] = 'R';
  if(munmap(p, LEN) < 0)
    fail("munmap private");
  close(fd);
  {
    char b0 = readat(FILE2, 0), b10 = readat(FILE2, 10);
    if(b0 != '0' || b10 != 'a'){
      printf("test3DBG: file byte0=%c(0x%x) byte10=%c(0x%x)\n", b0, b0, b10, b10);
      fail("private isolation");
    }
  }
  printf("test3 private ok: modifications kept out of the file\n");

  // ---- test 4: fork + MAP_PRIVATE -> copy-on-write ----
  fd = open(FILE2, O_RDWR);
  p = mmap(0, LEN, PROT_READ|PROT_WRITE, MAP_PRIVATE, fd, 0);
  if(p == (char*)-1)
    fail("mmap private fork");
  char save0 = p[0];
  int pid = fork();
  if(pid < 0)
    fail("fork");
  if(pid == 0){
    p[0] = 'K';   // triggers COW in the child
    exit(0);
  }
  int status;
  if(wait(&status) != pid || status != 0)
    fail("wait");
  if(p[0] != save0)
    fail("cow isolation");
  if(munmap(p, LEN) < 0)
    fail("munmap cow");
  close(fd);
  if(readat(FILE2, 0) != '0')
    fail("cow file clean");
  printf("test4 cow ok: child write did not affect parent or file\n");

  // ---- test 5: partial unmap (first page only) ----
  fd = open(FILE2, O_RDWR);
  p = mmap(0, 2*LEN, PROT_READ|PROT_WRITE, MAP_PRIVATE, fd, 0);
  if(p == (char*)-1)
    fail("mmap partial");
  if(munmap(p, PGSZ) < 0)          // unmap first page
    fail("munmap first page");
  volatile char c = p[PGSZ];       // second page still mapped
  (void)c;
  if(munmap(p + PGSZ, 2*LEN - PGSZ) < 0)
    fail("munmap rest");
  close(fd);
  printf("test5 partial ok: munmap from region start works\n");

  // A private modification must be visible to the child at fork time.
  // Check its exit status: a killed child must not count as a COW success.
  fd = open(FILE2, O_RDONLY);
  if(fd < 0)
    fail("open readonly");
  if(mmap(0, PGSZ, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0) != (char*)-1)
    fail("readonly shared write");
  p = mmap(0, PGSZ, PROT_READ|PROT_WRITE, MAP_PRIVATE, fd, 0);
  close(fd);
  if(p == (char*)-1)
    fail("readonly private map");
  p[0] = 'P';
  pid = fork();
  if(pid < 0)
    fail("private fork");
  if(pid == 0){
    if(p[0] != 'P')
      exit(1);
    p[0] = 'C';
    exit(p[0] != 'C');
  }
  if(wait(&status) != pid || status != 0 || p[0] != 'P' ||
     munmap(p, PGSZ) < 0 || readat(FILE2, 0) != '0')
    fail("private snapshot");
  printf("test6 permissions and private fork snapshot ok\n");

  fd = open(FILE1, O_RDWR);
  p = mmap(0, PGSZ, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0);
  close(fd);
  if(p == (char*)-1 || p[0] != 'Z')
    fail("shared resident page");
  pid = fork();
  if(pid < 0)
    fail("shared fork");
  if(pid == 0){
    p[0] = 'F';
    exit(0);  // exit must flush the dirty page even after close(fd).
  }
  if(wait(&status) != pid || status != 0 || p[0] != 'F' ||
     readat(FILE1, 0) != 'F' || munmap(p, PGSZ) < 0)
    fail("shared fork and exit");
  printf("test7 shared fork and exit writeback ok\n");

#if SECURITY
  // A read-only sandbox may not keep or create a writable file mapping.
  pid = fork();
  if(pid < 0)
    fail("sandbox fork");
  if(pid == 0){
    fd = open(FILE1, O_RDWR);
    if(fd < 0)
      exit(1);
    p = mmap(0, PGSZ, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0);
    if(p == (char*)-1 || setsandbox(SANDBOX_READONLY) == 0)
      exit(2);
    if(munmap(p, PGSZ) < 0 || setsandbox(SANDBOX_READONLY) < 0)
      exit(3);
    if(mmap(0, PGSZ, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0) != (char*)-1)
      exit(4);
    close(fd);
    exit(0);
  }
  if(wait(&status) != pid || status != 0)
    fail("readonly sandbox");
  printf("test8 read-only sandbox and shared mappings ok\n");
#endif

  printf("mmaptest: all tests passed\n");
  exit(0);
}
