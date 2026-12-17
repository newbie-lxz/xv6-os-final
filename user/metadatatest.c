#include "kernel/types.h"
#include "kernel/fcntl.h"
#include "kernel/stat.h"
#include "user/user.h"

static void
check(int ok, const char *message)
{
  if(!ok){
    fprintf(2, "metadatatest: FAIL %s\n", message);
    exit(1);
  }
}

static int
hasmeta(const char *path, int type, int uid, int gid, int mode)
{
  struct stat st;
  return pathstat(path, &st) == 0 && st.type == type &&
         st.uid == uid && st.gid == gid && st.mode == mode;
}

int
main(void)
{
  struct stat st, old;
  int fd, status;

  check(pathstat("", &st) == -1 && pathstat("no-such-path", &st) == -1 &&
        pathstat("README", (struct stat *)-1) == -1, "invalid pathstat arguments");
  check(hasmeta("/", T_DIR, 0, 0, 0755) && hasmeta("README", T_FILE, 0, 0, 0644) &&
        hasmeta("cat", T_FILE, 0, 0, 0755), "image defaults");
  // Root is 0755. Give the test user a private creation directory.
  check(mkdir("meta-dir") == 0 && chown("meta-dir", 1001, 100) == 0, "workspace");
  int pid = fork();
  check(pid >= 0, "fork");
  if(pid == 0){
    check(dropidentity(1001, 100) == 0, "dropidentity");
    check(mkdir("meta-dir/child") == 0 && hasmeta("meta-dir/child", T_DIR, 1001, 100, 0755),
          "new directory defaults");
    fd = open("meta-dir/proof", O_CREATE | O_WRONLY);
    check(fd >= 0 && write(fd, "hello\n", 6) == 6 &&
          fstat(fd, &st) == 0 && st.uid == 1001 && st.gid == 100 && st.mode == 0644,
          "new file and fstat defaults");
    check(close(fd) == 0 && hasmeta("meta-dir/proof", T_FILE, 1001, 100, 0644), "new file pathstat");
    check(chmod("meta-dir/proof", 0) == 0 && chown("meta-dir/proof", 1001, 200) == -1 &&
          chmod("README", 0) == -1 && hasmeta("meta-dir/proof", T_FILE, 1001, 100, 0),
          "owner chmod and authorization");
    exit(0);
  }
  check(wait(&status) == pid && status == 0, "child status");
  check(link("meta-dir/proof", "proof") == 0 && unlink("meta-dir/proof") == 0,
        "publish proof for reboot checks");
  check(chmod("proof", -1) == -1 && chmod("proof", 01000) == -1 &&
        chmod("proof", 0x10000) == -1 && chown("proof", -1, 0) == -1 &&
        chown("proof", 0, -1) == -1 && chown("proof", 65535, 0) == -1 &&
        chown("proof", 0, 65536) == -1 && chown("proof", 65536, 0) == -1 &&
        chmod("no-such-path", 0) == -1 && chown("no-such-path", 0, 0) == -1 &&
        hasmeta("proof", T_FILE, 1001, 100, 0), "invalid setters preserve metadata");
  fd = open("proof", O_CREATE | O_RDONLY);
  check(fd >= 0 && fstat(fd, &st) == 0 && st.uid == 1001 && st.gid == 100 &&
        st.mode == 0 && st.size == 6 && close(fd) == 0, "opening existing file preserves metadata");

  check(link("proof", "proof-hard") == 0 && symlink("proof", "proof-link") == 0 &&
        pathstat("proof", &old) == 0 && pathstat("proof-hard", &st) == 0 &&
        old.ino == st.ino && st.nlink == 2, "hard link inode");
  check(chmod("proof-hard", 0600) == 0 && chown("proof-hard", 65534, 0) == 0 &&
        hasmeta("proof", T_FILE, 65534, 0, 0600), "metadata shared by hard links");
  check(chmod("proof-link", 0123) == 0 && chown("proof-link", 1003, 200) == 0 &&
        hasmeta("proof-link", T_SYMLINK, 1003, 200, 0123) &&
        hasmeta("proof", T_FILE, 65534, 0, 0600), "metadata addresses the symlink itself");
  check(chown("proof", 1001, 100) == 0 && chmod("proof", 0000) == 0, "restore proof setup");

  fd = open("reuse", O_CREATE | O_WRONLY);
  check(fd >= 0 && close(fd) == 0 && chmod("reuse", 0001) == 0 &&
        chown("reuse", 1003, 200) == 0 && pathstat("reuse", &old) == 0 &&
        unlink("reuse") == 0, "prepare inode reuse");
  fd = open("reuse", O_CREATE | O_WRONLY);
  check(fd >= 0 && fstat(fd, &st) == 0 && close(fd) == 0 && old.ino == st.ino &&
        st.uid == 0 && st.gid == 0 && st.mode == 0644 && st.size == 0, "inode reuse resets metadata");
  printf("METADATA SYSCALLS PASSED\n");
  exit(0);
}
