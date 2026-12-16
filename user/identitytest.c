#include "kernel/types.h"
#include "kernel/identity.h"
#include "user/user.h"

static void
check(int ok, const char *message)
{
  if(!ok){
    fprintf(2, "identitytest: FAIL %s\n", message);
    exit(1);
  }
}

static int
isid(uint uid, uint gid)
{
  struct identity id = { 99999, 99999 };
  return getidentity(&id) == 0 && id.uid == uid && id.gid == gid;
}

static void
child(int uid, int gid)
{
  check(isid(0, 0), "initial child");
  check(dropidentity(uid, gid) == 0 && isid(uid, gid), "drop");
  check(dropidentity(1, 1) == -1 && isid(uid, gid), "repeat drop");
  check(dropidentity(0, 0) == -1 && isid(uid, gid), "raise");
  int pid = fork(), status;
  check(pid >= 0, "nested fork");
  if(pid == 0){
    check(isid(uid, gid), "nested inheritance");
    char *who = uid == 1001 ? "1001" : uid == 1002 ? "1002" : "1003";
    char *group = gid == 100 ? "100" : "200";
    char *args[] = { "identitytest", "exec", who, group, 0 };
    exec("identitytest", args);
    exit(1);
  }
  check(wait(&status) == pid && status == 0, "exec child");
  check(isid(uid, gid), "after nested fork");
  exit(0);
}

int
main(int argc, char **argv)
{
  if(argc == 4 && strcmp(argv[1], "exec") == 0){
    struct identity id;
    check(getidentity(&id) == 0 && id.uid == atoi(argv[2]) &&
          id.gid == atoi(argv[3]), "exec identity");
    exit(0);
  }
  if(argc == 2 && strcmp(argv[1], "status") == 0)
    exit(37);
  check(isid(0, 0), "root");
  // Verify runas propagates the child's exit status and rejects an empty ID.
  for(int mode = 0; mode < 2; mode++){
    int pid = fork(), status;
    check(pid >= 0, "runas test fork");
    if(pid == 0){
      char *args[] = { "runas", mode ? "" : "1001", "100", "identitytest", "status", 0 };
      exec("runas", args);
      exit(99);
    }
    check(wait(&status) == pid && status == (mode ? 1 : 37), "runas status or empty ID");
  }
  check(getidentity((struct identity *)-1) == -1 && isid(0, 0), "bad pointer");
  int bad[][2] = {{0,1},{1,0},{-1,1},{1,-1},{65535,1},{1,65535},
                  {65536,1},{1,65536},{2147483647,1},{1,2147483647}};
  for(uint i = 0; i < sizeof(bad)/sizeof(bad[0]); i++)
    check(dropidentity(bad[i][0], bad[i][1]) == -1 && isid(0, 0), "invalid arguments");
  int ids[][2] = {{1001,100},{1002,100},{1003,200}};
  for(int round = 0; round < 12; round++){
    int pid = fork(), status;
    check(pid >= 0, "fork");
    if(pid == 0)
      child(ids[round%3][0], ids[round%3][1]);
    check(wait(&status) == pid && status == 0, "child status");
    check(isid(0, 0), "parent or slot reuse");
  }
  printf("ALL IDENTITY TESTS PASSED\n");
  exit(0);
}
